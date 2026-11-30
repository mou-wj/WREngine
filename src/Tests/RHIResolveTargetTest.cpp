#include "TestBase.h"
#include "RenderGraphBuilder.h"
#include "RHIApi.h"
#include "ShaderCompiler.h"

#include <array>
#include <iostream>
#include <stdexcept>

namespace Test
{
    namespace
    {
        using namespace RHI;
        using namespace RenderCore;

        constexpr uint32_t TextureSize = 16;
        constexpr uint32_t ArraySlice = 1;
        const RHIRect FullArea{0, 0, TextureSize, TextureSize};
        constexpr uint32_t PartialMin = 4;
        constexpr uint32_t PartialSize = 8;
        using Pixel = std::array<uint8_t, 4>;

        BEGIN_SHADER_PARAMETER_STRUCT(ResolveTestAttachments)
            SHADER_PARAMETER_RENDER_TARGET_BINDING_SLOTS(Targets)
        END_SHADER_PARAMETER_STRUCT(ResolveTestAttachments)

        BEGIN_SHADER_PARAMETER_STRUCT(ResolveTestReadback)
            RDG_TEXTURE_ACCESS(First, ERHIResourceAccess::TransferSrc)
            RDG_TEXTURE_ACCESS(Second, ERHIResourceAccess::TransferSrc)
            RDG_TEXTURE_ACCESS(Triangle, ERHIResourceAccess::TransferSrc)
        END_SHADER_PARAMETER_STRUCT(ResolveTestReadback)

        void Verify(bool condition, const char* message)
        {
            if (!condition)
            {
                throw std::runtime_error(message);
            }
        }

        void AddResolvePass(RenderGraphBuilder& graph, const char* name, ResolveTestAttachments* params, RHIRect area,
            RHIGraphicsPipelineState* pipeline = nullptr)
        {
            graph.AddPass(name, ResolveTestAttachments::GetMetaData(), params, EPassFlag::Graphic,
                [params, area, pipeline](RHICommandListBase& list)
                {
                    auto& cmd = static_cast<RHIGraphicCommandList&>(list);
                    RHIRenderPassInfo info{params->Targets.GetBoundRenderTarget(), area};
                    cmd.BeginRenderPass(info);
                    if (pipeline)
                    {
                        cmd.SetGraphicPipelineState(pipeline);
                        cmd.SetViewport(0, 0, area.Width, area.Height, 0, 1);
                        cmd.SetScissor(0, 0, area.Width, area.Height);
                        cmd.Draw(3);
                    }
                    cmd.EndRenderPass();
                });
        }

        ShaderCompilationOutput CompileTriangleStage(ERHIShaderFrequency frequency, const char* entryPoint)
        {
            ShaderCompileInput input;
            input.Frequency = frequency;
            input.EntryPoint = entryPoint;
            input.Platform = GShaderPlatform;
            input.VirtualSourceFilePath = "ResolveTest.hlsl";
            input.Environment.VirtualIncludes[input.VirtualSourceFilePath] = R"(
                float4 VSMain(uint vertex : SV_VertexID) : SV_Position
                {
                    const float2 positions[] = {float2(-0.9, -0.8), float2(0.8, -0.8), float2(-0.4, 0.9)};
                    return float4(positions[vertex], 0.5, 1.0);
                }
                float4 PSMain() : SV_Target0 { return float4(1.0, 0.0, 0.0, 1.0); }
            )";
            return ShaderCompiler().Compile(input);
        }

        void RunResolveTest()
        {
            RenderGraphTextureDesc colorDesc;
            colorDesc.Type = ERHITextureType::Texture2DArray;
            colorDesc.Width = TextureSize;
            colorDesc.Height = TextureSize;
            colorDesc.ArraySize = 2;
            colorDesc.Format = ERHIFormat::R8G8B8A8_UNorm;
            colorDesc.Usage = ERHITextureCreateFlag::RenderTarget | ERHITextureCreateFlag::TransferSrc;
            colorDesc.DebugName = "ResolveTest.FirstOutput";
            RenderTexture firstOutput(colorDesc);
            colorDesc.DebugName = "ResolveTest.SecondOutput";
            RenderTexture secondOutput(colorDesc);
            firstOutput.InitRHIResource();
            secondOutput.InitRHIResource();

            RenderGraphBuilder graph;
            auto* first = graph.RegisterExternalTexture("ResolveTest.First", &firstOutput);
            auto* second = graph.RegisterExternalTexture("ResolveTest.Second", &secondOutput);
            colorDesc.Usage = ERHITextureCreateFlag::RenderTarget;
            colorDesc.SampleCount = 4;

            auto* init = graph.AllocateParameter<ResolveTestAttachments>();
            init->Targets.NumColorRenderTargets = 3;
            init->Targets[0].Texture = graph.CreateTexture("ResolveTest.Source0", colorDesc);
            init->Targets[1].Texture = graph.CreateTexture("ResolveTest.Source1", colorDesc);
            init->Targets[2].Texture = graph.CreateTexture("ResolveTest.Source2", colorDesc);
            init->Targets[0].ResolveTexture = first;
            init->Targets[2].ResolveTexture = second;
            for (uint32_t index = 0; index < init->Targets.NumColorRenderTargets; ++index)
            {
                init->Targets[index].ArraySlice = ArraySlice;
            }
            init->Targets[0].ClearValue = {1, 0, 0, 1};
            init->Targets[1].ClearValue = {1, 1, 1, 1};
            init->Targets[2].ClearValue = {0, 1, 0, 1};
            init->Targets[2].Action = ERenderTargetActions::Clear_Resolve;
            auto depthDesc = colorDesc;
            depthDesc.Format = ERHIFormat::D32_Float;
            depthDesc.Usage = ERHITextureCreateFlag::DepthStencil;
            init->Targets.DepthStencil.Texture = graph.CreateTexture("ResolveTest.Depth", depthDesc);
            init->Targets.DepthStencil.ArraySlice = ArraySlice;
            AddResolvePass(graph, "ResolveTest.FullMRT", init, FullArea);

            auto* partial = graph.AllocateParameter<ResolveTestAttachments>();
            partial->Targets.NumColorRenderTargets = 1;
            partial->Targets[0] = init->Targets[0];
            partial->Targets[0].ClearValue = {0, 0, 1, 1};
            partial->Targets[0].Action = ERenderTargetActions::Clear_Resolve;
            const RHIRect partialArea{PartialMin, PartialMin, PartialSize, PartialSize};
            AddResolvePass(graph, "ResolveTest.Partial", partial, partialArea);

            const auto vs = CompileTriangleStage(ERHIShaderFrequency::Vertex, "VSMain");
            const auto ps = CompileTriangleStage(ERHIShaderFrequency::Fragment, "PSMain");
            Verify(vs.bSuccess && ps.bSuccess, "Resolve test triangle shader compilation failed");
            auto vertexShader = GRHIApi->CreateVertexShader(vs.PackedBinaryData);
            auto fragmentShader = GRHIApi->CreateFragmentShader(ps.PackedBinaryData);
            RHIRasterizerStateDesc rasterDesc;
            rasterDesc.CullMode = ERHICullMode::None;
            auto rasterState = GRHIApi->CreateRasterizerState(rasterDesc);
            auto vertexState = GRHIApi->CreateVertexDescState({});
            RHIDepthStencilStateDesc depthStateDesc;
            depthStateDesc.bDepthTestEnable = false;
            depthStateDesc.bDepthWriteEnable = false;
            auto depthState = GRHIApi->CreateDepthStencilState(depthStateDesc);
            RHIColorBlendStateDesc blendStateDesc;
            blendStateDesc.Attachments.resize(1);
            auto blendState = GRHIApi->CreateColorBlendState(blendStateDesc);
            RHIGraphicsPipelineStateDesc pipelineDesc;
            pipelineDesc.ShaderStages.VertexShader = vertexShader.get();
            pipelineDesc.ShaderStages.FragmentShader = fragmentShader.get();
            pipelineDesc.RasterizerState = rasterState.get();
            pipelineDesc.VertexDescState = vertexState.get();
            pipelineDesc.DepthStencilState = depthState.get();
            pipelineDesc.ColorBlendState = blendState.get();
            pipelineDesc.AttachmentDesc.NumSamples = colorDesc.SampleCount;
            pipelineDesc.AttachmentDesc.ColorAttachmentCount = 1;
            pipelineDesc.AttachmentDesc.ColorAttachments[0].Format = colorDesc.Format;
            auto trianglePipeline = GRHIApi->CreateGraphicsPipelineState(pipelineDesc);

            auto* triangle = graph.AllocateParameter<ResolveTestAttachments>();
            triangle->Targets.NumColorRenderTargets = 1;
            colorDesc.Type = ERHITextureType::Texture2D;
            colorDesc.ArraySize = 1;
            triangle->Targets[0].Texture = graph.CreateTexture("ResolveTest.TriangleMSAA", colorDesc);
            colorDesc.SampleCount = 1;
            colorDesc.Usage |= ERHITextureCreateFlag::TransferSrc;
            triangle->Targets[0].ResolveTexture = graph.CreateTexture("ResolveTest.Triangle", colorDesc);
            triangle->Targets[0].ClearValue = {0, 0, 0, 1};
            triangle->Targets[0].Action = ERenderTargetActions::Clear_Resolve;
            AddResolvePass(graph, "ResolveTest.Triangle", triangle, FullArea, trianglePipeline.get());

            void* firstReadback = nullptr;
            void* secondReadback = nullptr;
            void* triangleReadback = nullptr;
            auto* readback = graph.AllocateParameter<ResolveTestReadback>();
            readback->First = first;
            readback->Second = second;
            readback->Triangle = triangle->Targets[0].ResolveTexture;
            graph.AddPass("ResolveTest.Readback", ResolveTestReadback::GetMetaData(), readback, EPassFlag::Graphic,
                [&](RHICommandListBase& cmd)
                {
                    const RHIReadTextureInfo info{0, ArraySlice, 1};
                    firstReadback = GRHIApi->MapReadTexture(cmd, first->GetRHITexture(), info);
                    secondReadback = GRHIApi->MapReadTexture(cmd, second->GetRHITexture(), info);
                    triangleReadback = GRHIApi->MapReadTexture(cmd, readback->Triangle->GetRHITexture(), {});
                });
            graph.Execute();

            const auto fence = firstOutput.GetTracker().GetLastAccessFence();
            Verify(fence.Value != 0, "Resolve did not declare a texture access");
            GRHIApi->GetQueue(fence.QueueType)->WaitValue(fence.Value);
            Verify(firstReadback && secondReadback && triangleReadback, "Resolve output could not be read back");
            const auto* firstPixels = static_cast<const Pixel*>(firstReadback);
            const auto* secondPixels = static_cast<const Pixel*>(secondReadback);
            const auto* trianglePixels = static_cast<const Pixel*>(triangleReadback);
            const Pixel red{255, 0, 0, 255}, green{0, 255, 0, 255}, blue{0, 0, 255, 255};
            bool firstMatches = true;
            bool secondMatches = true;
            uint32_t covered = 0;
            uint32_t partialCoverage = 0;
            for (uint32_t y = 0; y < TextureSize; ++y)
            {
                for (uint32_t x = 0; x < TextureSize; ++x)
                {
                    const bool inside = x >= PartialMin && x < PartialMin + PartialSize &&
                        y >= PartialMin && y < PartialMin + PartialSize;
                    const Pixel& firstPixel = firstPixels[y * TextureSize + x];
                    const Pixel& secondPixel = secondPixels[y * TextureSize + x];
                    const auto coverage = trianglePixels[y * TextureSize + x][0];
                    covered += coverage == 255 ? 1 : 0;
                    partialCoverage += coverage > 0 && coverage < 255 ? 1 : 0;
                    if (firstMatches && firstPixel != (inside ? blue : red))
                    {
                        std::cerr << "First resolve mismatch at (" << x << ", " << y << ") RGB "
                            << int(firstPixel[0]) << ", " << int(firstPixel[1]) << ", " << int(firstPixel[2]) << '\n';
                        firstMatches = false;
                    }
                    if (secondMatches && secondPixel != green)
                    {
                        std::cerr << "Second resolve mismatch at (" << x << ", " << y << ") RGB "
                            << int(secondPixel[0]) << ", " << int(secondPixel[1]) << ", " << int(secondPixel[2]) << '\n';
                        secondMatches = false;
                    }
                }
            }
            GRHIApi->Unmap(firstReadback);
            GRHIApi->Unmap(secondReadback);
            GRHIApi->Unmap(triangleReadback);
            Verify(firstMatches, "Resolve did not preserve the area outside the partial rectangle");
            Verify(secondMatches, "MRT resolve selected the wrong source attachment or array slice");
            Verify(covered > 0 && partialCoverage > 0, "Resolve did not preserve partially covered samples on triangle edges");
            std::cout << "Triangle fully-covered pixels=" << covered << ", partially-covered pixels=" << partialCoverage << '\n';
        }
    }

    class RHIResolveTargetTest final : public TestBase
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
            RunResolveTest();
            std::cout << "RHI_RESOLVE_TARGET_TEST_OK samples=4 attachments=3 arraySlice=1 partial=8x8\n";
        }

        void Teardown() override
        {
            GTransientResourceAllocator.ReleaseRHI();
            GRHIApi->Shutdown();
            delete GRHIApi;
            GRHIApi = nullptr;
        }
    };

    REGISTER_RENDER_TEST("RHIResolveTargetTest", RHIResolveTargetTest);
}
