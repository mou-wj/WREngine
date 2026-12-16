#include "TestBase.h"
#include "VirtualTexture/VirtualTexture.h"
#include "RenderGraphBuilder.h"
#include "ShaderParameter.h"
#include "GlobalShader.h"
#include <iostream>
#include <stdexcept>

using namespace RenderCore;
using namespace RHI;

namespace Test
{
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

    class VirtualTextureGPUTest : public TestBase
    {
    public:
        void Setup() override
        {
            GRHIApi = CreateTestRHIApi();
            GRHIApi->Init();
            GTransientResourceAllocator.InitRHI();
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
            std::cout << "VT_GPU_TABLE_OK" << std::endl;
        }

        void Teardown() override
        {
            GTransientResourceAllocator.ReleaseRHI();
            GRHIApi->Shutdown();
            delete GRHIApi;
            GRHIApi = nullptr;
        }
    };
    REGISTER_RENDER_TEST("VirtualTextureGPUTest", VirtualTextureGPUTest);
}
