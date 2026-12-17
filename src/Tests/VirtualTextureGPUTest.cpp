#include "TestBase.h"
#include "VirtualTexture/VirtualTexture.h"
#include "RenderGraphBuilder.h"
#include "ShaderParameter.h"
#include "GlobalShader.h"
#include "VirtualTexture/VirtualTextureShader.h"
#include "RHIPipelineStateCache.h"
#include <iostream>
#include <random>
#include <stdexcept>

using namespace RenderCore;
using namespace RHI;

namespace Test
{
    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureSampleResult)
        SHADER_PARAMETER(uint32_t, Value)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureSampleResult)

    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureTestParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(VirtualTextureParameters, VT)
        SHADER_PARAMETER_STRUCT_REFERENCE(VirtualTextureFeedbackParameters, Feedback)
        SHADER_PARAMETER(Core::UInt2, VTID)
        SHADER_PARAMETER_RDG_RWSTRUCTURED_BUFFER(VirtualTextureSampleResult, VTOutput)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureTestParameters)

    class VirtualTextureTestCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(VirtualTextureTestCS)
        static bool ShouldCompilePermutation(const ShaderPermutationParameters&) { return true; }
        static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment&) {}
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return VirtualTextureTestParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(VirtualTextureTestCS, "VirtualTextureTestCS", "/virtualtexture/VirtualTextureTestCS.sf",
        "MainCS", ERHIShaderFrequency::Compute);

    BEGIN_SHADER_PARAMETER_STRUCT(VTReadbackParameters)
        RDG_BUFFER_ACCESS(Source, ERHIResourceAccess::TransferSrc)
    END_SHADER_PARAMETER_STRUCT(VTReadbackParameters)

    static void CheckVT(bool ok, const char* message)
    {
        if (!ok)
        {
            throw std::runtime_error(message);
        }
    }

    static std::vector<uint32_t> ReadVT(RenderGraphBuilder& graph, RenderGraphBufferRef source, RenderBuffer* resource, size_t words)
    {
        auto* read = graph.AllocateParameter<VTReadbackParameters>();
        read->Source = source;
        void* mapped = nullptr;
        const bool gl = GShaderPlatform == ERHIShaderPlatform::OpenGL;
        auto map = [&](RHICommandListBase& cmd) { mapped = GRHIApi->MapReadBuffer(cmd, resource->GetRHI(), {}); };
        graph.AddPass("VT.Readback", VTReadbackParameters::GetMetaData(), read, EPassFlag::Graphic, [&](RHICommandListBase& cmd)
        {
            if (!gl)
            {
                map(cmd);
            }
        });
        graph.Execute();
        auto fence = resource->GetTracker().GetLastAccessFence();
        CheckVT(fence.Value > 0, "missing readback fence");
        auto* queue = GRHIApi->GetQueue(fence.QueueType);
        queue->WaitValue(fence.Value);
        if (gl)
        {
            auto* ctx = queue->AcquireCommandContext();
            RHICommandListBase cmd(ctx);
            cmd.SetImmediate(true);
            cmd.Begin();
            map(cmd);
            cmd.End();
            queue->WaitValue(queue->ExecuteContext(ctx));
        }
        CheckVT(mapped != nullptr, "map");
        auto* data = static_cast<uint32_t*>(mapped);
        std::vector<uint32_t> values(data, data + words);
        GRHIApi->Unmap(mapped);
        return values;
    }

    class VTGPUProducer final : public IVirtualTextureProducer
    {
    public:
        std::shared_ptr<RenderTexture> Source;

        VirtualTextureRequestResult RequestPage(const VirtualTexturePageRequest&) override
        {
            return {VirtualTextureRequestStatus::Ready, {}, [source = Source](RenderGraphBuilder& graph)
            {
                return graph.RegisterExternalTexture("VT.Generated", source.get());
            }};
        }
        VirtualTextureRequestResult PollRequest(uint64_t) override { return {}; }
        void CancelRequest(uint64_t) override {}
    };

    class VTDelayedProducer final : public IVirtualTextureProducer
    {
    public:
        uint32_t Cancelled = 0;
        uint32_t Started = 0;
        bool bFail = false;

        VirtualTextureRequestResult RequestPage(const VirtualTexturePageRequest&) override
        {
            ++Started;
            return {bFail ? VirtualTextureRequestStatus::Failed : VirtualTextureRequestStatus::Pending};
        }

        VirtualTextureRequestResult PollRequest(uint64_t) override { return {VirtualTextureRequestStatus::Pending}; }
        void CancelRequest(uint64_t) override { ++Cancelled; }
    };

    class VirtualTextureGPUTest : public TestBase
    {
    public:
        void Setup() override
        {
            GRHIApi = CreateTestRHIApi();
            GRHIApi->Init();
            GTransientResourceAllocator.InitRHI();
            auto& globals = ShaderType::GetRegisterMap()[ShaderType::EShaderTypeFlag::Global];
            auto registered = globals;
            std::erase_if(globals, [](const auto& entry) { return entry.first != "VirtualTextureTestCS"; });
            GShaderMap.Initialize();
            globals = registered;
        }

        void Run() override
        {
            VirtualTextureDesc desc;
            desc.PhysicalTextureWidth = 41;
            desc.PhysicalTextureHeight = 20;
            desc.TileSize = 8;
            desc.BorderSize = 1;
            desc.MaxVirtualPages = 64;
            desc.MaxAllocations = 8;
            VirtualTexture a, b;
            CheckVT(a.Initialize(desc) && b.Initialize(desc) && a.GetStats().PhysicalPageCount == 8, "physical pool");
            auto h = a.Allocate({17, 9, 2});
            CheckVT(h.IsValid() && !b.IsValid(h) && a.GetPhysicalTexture() != b.GetPhysicalTexture(), "independence");
            auto read = [&](bool info)
            {
                RenderGraphBuilder graph;
                auto binding = a.Submit(graph);
                auto values = info ? ReadVT(graph, binding.TextureInfo, a.GetTextureInfoResource(), 64)
                                   : ReadVT(graph, binding.PageTable, a.GetPageTableResource(), 128);
                a.EndFrame();
                CheckVT(a.Validate(), "page consistency");
                return values;
            };
            auto table = read(false);
            CheckVT(table[0] == UINT32_MAX && table[126] == UINT32_MAX, "invalid pages");
            auto info = read(true);
            CheckVT(info[0] == 17 && info[1] == 9 && info[2] == 2 && info[5] == h.Generation && info[7] == 7, "GPU info");
            VirtualTexturePageID coarse{h, 1};
            VirtualTexturePageData page{10, 10, 40, desc.PixelFormat, std::vector<uint8_t>(400, 77)};
            CheckVT(a.UploadPage(coarse, page), "queue physical page");
            table = read(false);
            CheckVT(table[12] == 0 && table[13] == 1 && a.GetPhysicalPageInfo(0)->Page == coarse, "GPU map");
            CheckVT(!a.IsPageResident({h}) && a.ResolvePage(h, 0, 0.8f, 0.4f).MipLevel == 1, "parent fallback");
            CheckVT(a.Free(h) && !a.Free(h), "unmap");
            CheckVT(read(false)[12] == UINT32_MAX && read(true)[6] == 0, "GPU invalidate");
            CheckVT(a.GetStats().FreePhysicalPageCount == 8, "retired");
            VirtualTextureAllocationDesc imageDesc{17, 9, 2};
            imageDesc.ResidencyMode = VirtualTextureResidencyMode::Resident;
            h = a.Allocate(imageDesc);
            CheckVT(h.IsValid() && !a.Allocate(imageDesc).IsValid(), "reserve all or none");
            VirtualTexturePageData image{17, 9, 68, desc.PixelFormat, std::vector<uint8_t>(612, 255)};
            for (uint32_t y = 0; y < 9; ++y)
            {
                for (uint32_t x = 0; x < 17; ++x)
                {
                    image.Data[68 * y + 4 * x] = uint8_t(x * 12);
                }
            }
            auto invalid = image;
            invalid.RowPitch = 3;
            CheckVT(!a.UploadTexture(h, {invalid}) && !a.GetStats().PendingUploadCount, "reject short pitch");
            CheckVT(a.UploadTexture(h, {image}), "split and upload");
            table = read(false);
            CheckVT(a.GetStats().ResidentPageCount == 7 && a.GetStats().FrameUploadBytes == 2800, "all levels");
            std::vector<uint8_t> pixels(41 * 20 * 4);
            auto red = [&](uint32_t index, uint32_t x)
            {
                auto slot = a.GetPhysicalPageInfo(index);
                return pixels[((slot->PixelY + 1) * 41 + slot->PixelX + x) * 4];
            };
            a.GetPhysicalTexture()->ReadData(pixels.data(), 0, 0);
            CheckVT(red(table[0], 9) == 96 && red(table[2], 0) == 84 && red(table[4], 2) == 192, "GPU border");
            CheckVT(red(table[12], 1) == 7, "GPU mip");
            RenderGraphBuilder copyGraph;
            auto other = b.Allocate({8, 8, 1});
            VirtualTexturePageCopy copy{{other}, copyGraph.RegisterExternalTexture("VT.Source", a.GetPhysicalTexture())};
            copy.X = a.GetPhysicalPageInfo(table[2])->PixelX;
            copy.Y = a.GetPhysicalPageInfo(table[2])->PixelY;
            auto copied = b.Submit(copyGraph, {&copy, 1});
            ReadVT(copyGraph, copied.PageTable, b.GetPageTableResource(), 128);
            b.EndFrame();
            b.GetPhysicalTexture()->ReadData(pixels.data(), 0, 0);
            CheckVT(b.IsPageResident({other}) && pixels[41 * 4] == 84, "GPU copy");
            image.Data[8 * 4] = 31;
            CheckVT(a.UploadRegion(h, 0, {8, 0, 1, 1}, image) && a.GetStats().PendingUploadCount == 2, "border invalidation");
            read(false);
            a.GetPhysicalTexture()->ReadData(pixels.data(), 0, 0);
            CheckVT(red(table[0], 9) == 31 && red(table[2], 1) == 31, "both copies updated");
            desc.PhysicalTextureWidth = 20;
            desc.PhysicalTextureHeight = 10;
            desc.MaxRequestsPerFrame = 1;
            desc.MaxUploadsPerFrame = 1;
            desc.EvictionProtectionFrames = 0;
            desc.RequestTimeoutFrames = 2;
            desc.MaxRetries = 1;
            CheckVT(a.Initialize(desc), "stream pool");
            imageDesc.ResidencyMode = VirtualTextureResidencyMode::Streaming;
            h = a.Allocate(imageDesc);
            CheckVT(a.UploadTexture(h, {image}), "memory producer");
            read(false);
            CheckVT(a.IsPageResident({h, 1}) && !a.EvictPage({h, 1}), "pin");
            read(false);
            CheckVT(a.LockPage({h}), "lock");
            VirtualTexturePageID next{h, 0, 1, 0};
            CheckVT(a.RequestPage(next) && a.RequestPage(next, 45) && a.GetStats().PendingRequestCount == 1, "merge");
            read(false);
            CheckVT(!a.IsPageResident(next) && a.UnlockPage({h}), "lock blocks replacement");
            read(false);
            CheckVT(a.IsPageResident(next) && !a.IsPageResident({h}) && a.GetStats().FrameEvictionCount == 1, "LRU");
            CheckVT(a.RequestRegion(h, 0, {0, 0, 1, 1}), "reload");
            read(false);
            CheckVT(a.IsPageResident({h}) && a.InvalidateRegion(h, 0, {0, 0, 1, 1}), "invalidate");
            read(false);
            CheckVT(a.IsPageResident({h}) && a.UploadPage({h}, page), "rebuild");
            read(false);
            CheckVT(a.EvictPage({h}) && a.RequestPage({h}), "refresh edited page");
            table = read(false);
            a.GetPhysicalTexture()->ReadData(pixels.data(), 0, 0);
            auto* refreshed = a.GetPhysicalPageInfo(table[0]);
            CheckVT(refreshed && pixels[refreshed->PixelX * 4] == 77 && a.Free(h), "persist edits");

            Core::TaskPool pool(1);
            auto producer = std::make_shared<MemoryVirtualTextureProducer>(8, 1, VirtualTextureAddressMode::Clamp,
                std::vector<VirtualTexturePageData>{image}, &pool);
            imageDesc.MipCount = 1;
            imageDesc.bPinLowestMip = false;
            imageDesc.ProducerHandle = a.RegisterProducer(producer);
            h = a.Allocate(imageDesc);
            CheckVT(a.RequestPage({h}) && a.RequestPage({h, 0, 1}, 100), "priority");
            read(false);
            CheckVT(a.GetPageState({h, 0, 1}) == VirtualTexturePageState::Loading && a.GetStats().LoadingPageCount == 1, "async");
            pool.AddTask([] {}).Future.get();
            read(false);
            CheckVT(a.IsPageResident({h, 0, 1}) && a.Free(h), "async complete");
            pool.AddTask([] {}).Future.get();
            CheckVT(a.UnregisterProducer(imageDesc.ProducerHandle), "unregister");

            auto delayed = std::make_shared<VTDelayedProducer>();
            imageDesc.ProducerHandle = a.RegisterProducer(delayed);
            h = a.Allocate(imageDesc);
            CheckVT(a.RequestPage({h}), "delayed");
            read(false);
            CheckVT(a.Free(h) && delayed->Cancelled == 1, "cancel");
            auto replacement = a.Allocate(imageDesc);
            CheckVT(replacement.Index == h.Index && !a.UploadPage({h}, page), "stale");
            CheckVT(a.RequestPage({replacement}), "timeout");
            read(false);
            read(false);
            read(false);
            CheckVT(delayed->Cancelled == 2, "timeout cancellation");
            delayed->bFail = true;
            read(false);
            CheckVT(a.GetPageState({replacement}) == VirtualTexturePageState::Failed &&
                a.GetStats().FailedRequestCount == 1 && !a.IsPageResident({replacement}), "retry limit");
            desc.PhysicalTextureWidth = 40;
            desc.PhysicalTextureHeight = 20;
            desc.bEnableFeedback = true;
            desc.FeedbackCapacity = 8;
            desc.FeedbackDownsampleFactor = 1;
            desc.MaxRequestsPerFrame = desc.MaxUploadsPerFrame = 8;
            CheckVT(a.Initialize(desc), "feedback init");
            image.Data[8 * 4] = 96;
            VirtualTexturePageData parent{8, 4, 32, desc.PixelFormat, std::vector<uint8_t>(128, 32)};
            imageDesc.MipCount = 2;
            imageDesc.bPinLowestMip = true;
            imageDesc.ProducerHandle = a.RegisterProducer(std::make_shared<MemoryVirtualTextureProducer>(
                8, 1, VirtualTextureAddressMode::Clamp, std::vector<VirtualTexturePageData>{image, parent}));
            h = a.Allocate(imageDesc);
            auto shader = GShaderMap.GetShader<VirtualTextureTestCS>(0);
            CheckVT(shader && shader->GetRHIShader(), "sample shader");
            RHIComputePipelineStateDesc pipelineDesc;
            pipelineDesc.ComputeShader = static_cast<RHIComputeShader*>(shader->GetRHIShader());
            auto pipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(pipelineDesc);
            RHIBufferDesc outputDesc;
            outputDesc.Size = 8 * 4;
            outputDesc.Stride = 4;
            outputDesc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::UnorderedAccess | ERHIBufferUsageFlag::TransferSrc;
            RenderBuffer output(outputDesc);
            output.InitRHIResource();
            auto sample = [&](bool process = true)
            {
                RenderGraphBuilder graph;
                auto binding = a.Submit(graph);
                auto* params = graph.AllocateParameter<VirtualTextureTestParameters>();
                params->VT = a.GetBinding(graph, binding);
                CheckVT(a.BeginFeedback(graph, params->Feedback), "feedback begin");
                params->VTID = {h.Index, h.Generation};
                RenderGraphBufferUAVDesc view;
                view.Buffer = graph.RegisterExternalBuffer("VT.SampleResults", &output);
                view.Stride = 4;
                view.NumElements = 8;
                params->VTOutput = graph.CreateBufferUAV("VT.ResultUAV", view);
                graph.AddPass("VT.Sample", VirtualTextureTestParameters::GetMetaData(), params, EPassFlag::Compute,
                    [=](RHICommandListBase& list)
                    {
                        auto& cmd = static_cast<RHIComputeCommandList&>(list);
                        cmd.SetComputePipelineState(pipeline);
                        SetShaderParameters(cmd, shader, params);
                        cmd.Dispatch(1, 1, 1);
                    });
                CheckVT(a.EndFeedback(graph), "feedback end");
                auto values = ReadVT(graph, view.Buffer, &output, 8);
                a.EndFrame();
                if (process)
                {
                    a.ProcessCompletedFeedback();
                }
                std::cout << "VT_SAMPLE";
                for (auto value : values)
                {
                    std::cout << " " << value;
                }
                std::cout << " feedback " << a.GetStats().FeedbackCount << std::endl;
                return values;
            };
            auto values = sample();
            CheckVT(values[0] == 32 && values[4] == 0 && a.GetStats().FeedbackCount == 2 &&
                a.GetStats().PendingRequestCount == 1, "parent and feedback");
            values = sample();
            CheckVT(values[0] == 90 && values[1] == 96 && values[2] == 32 && values[3] == 61 &&
                values[4] == 0 && values[5] == 32 && a.IsPageResident({h, 0, 1}), "sample filters");
            CheckVT(a.RequestMip(h, 0), "request entire mip");
            values = sample();
            CheckVT(values[5] == 192 && a.Validate(), "last NPOT texel");
            desc.FeedbackCapacity = 1;
            CheckVT(a.Initialize(desc), "one feedback record");
            imageDesc.ProducerHandle = a.RegisterProducer(std::make_shared<MemoryVirtualTextureProducer>(
                8, 1, VirtualTextureAddressMode::Clamp, std::vector<VirtualTexturePageData>{image, parent}));
            h = a.Allocate(imageDesc);
            sample(false);
            auto old = h;
            CheckVT(a.Free(h), "free before feedback");
            h = a.Allocate(imageDesc);
            a.ProcessCompletedFeedback();
            CheckVT(old.Index == h.Index && old.Generation != h.Generation && !a.GetStats().PendingRequestCount &&
                a.GetStats().FeedbackOverflowCount == 1 && a.GetStats().FeedbackCount == 1, "overflow and stale feedback");
            auto gpu = std::make_shared<VTGPUProducer>();
            RHITextureDesc tex;
            tex.Width = tex.Height = 10;
            tex.Format = desc.PixelFormat;
            tex.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferSrc | ERHITextureCreateFlag::TransferDest;
            gpu->Source = std::make_shared<RenderTexture>(tex);
            gpu->Source->InitRHIResource();
            gpu->Source->UploadData(page.Data.data(), 0, 0);
            CheckVT(a.Free(h), "free before producer change");
            imageDesc.ProducerHandle = a.RegisterProducer(gpu);
            h = a.Allocate(imageDesc);
            read(false);
            a.GetPhysicalTexture()->ReadData(pixels.data(), 0, 0);
            CheckVT(a.IsPageResident({h, 1}) && pixels[0] == 77, "GPU producer");
            CheckVT(a.UnregisterProducer(imageDesc.ProducerHandle) && a.Free(h), "detach GPU source");
            desc.PhysicalTextureWidth = 30;
            desc.PhysicalTextureHeight = 10;
            desc.MaxUploadsPerFrame = 2;
            desc.MaxUploadBytesPerFrame = 800;
            desc.bEnableFeedback = false;
            CheckVT(a.Initialize(desc), "stress setup");
            std::mt19937 random(201);
            std::vector<VirtualTextureHandle> handles;
            imageDesc.ProducerHandle = {};
            imageDesc.bPinLowestMip = false;
            for (uint32_t frame = 0; frame < 64; ++frame)
            {
                if (!handles.empty() && random() % 3 == 0)
                {
                    auto it = handles.begin() + random() % handles.size();
                    CheckVT(a.Free(*it), "stress free");
                    handles.erase(it);
                }
                if (handles.empty() || (handles.size() < 5 && random() % 2))
                {
                    handles.push_back(a.Allocate(imageDesc));
                }
                for (auto handle : handles)
                {
                    CheckVT(a.UploadPage({handle, 0, uint32_t(random() % 3), uint32_t(random() % 2)}, page), "stress upload");
                }
                RenderGraphBuilder graph;
                auto binding = a.Submit(graph);
                CheckVT(binding.PageTable && !a.Free(handles.front()) && a.Validate(), "graph in flight");
                graph.Execute();
                a.EndFrame();
                CheckVT(a.Validate() && a.GetStats().FrameUploadBytes <= 800, "stress budget");
            }
            read(false);
            auto stats = a.GetStats();
            CheckVT(stats.TotalEvictions > 0 && stats.TotalUploadBytes == stats.TotalUploads * 400, "stress stats");
            a.Release();
            a.Release();
            desc.TileSize = 0;
            CheckVT(!a.Initialize(desc) && a.Validate(), "invalid setup");
            std::cout << "VT_STRESS_OK " << stats.TotalUploads << " " << stats.TotalEvictions << std::endl;
            std::cout << "VT_STREAM_OK" << std::endl;
            std::cout << "VT_GPU_TABLE_OK" << std::endl;
        }

        void Teardown() override
        {
            GShaderMap.Clear();
            RHIPipelineStateCache::ClearAll();
            GTransientResourceAllocator.ReleaseRHI();
            GRHIApi->Shutdown();
            delete GRHIApi;
            GRHIApi = nullptr;
        }
    };
    REGISTER_RENDER_TEST("VirtualTextureGPUTest", VirtualTextureGPUTest);
}
