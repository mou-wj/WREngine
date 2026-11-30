#include "TestBase.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphDebug.h"
#include "RHIApi.h"

#include <array>
#include <future>
#include <iostream>
#include <stdexcept>

namespace Test
{
    namespace
    {
        using namespace RenderCore;
        using RHI::ERHIResourceAccess;

        BEGIN_SHADER_PARAMETER_STRUCT(SnapshotReadParameters)
            RDG_BUFFER_ACCESS(Buffer, ERHIResourceAccess::SRV)
        END_SHADER_PARAMETER_STRUCT(SnapshotReadParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(SnapshotWriteParameters)
            RDG_BUFFER_ACCESS(Buffer, ERHIResourceAccess::TransferDest)
        END_SHADER_PARAMETER_STRUCT(SnapshotWriteParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(SnapshotTextureParameters)
            SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, Target)
        END_SHADER_PARAMETER_STRUCT(SnapshotTextureParameters)

        void Require(bool condition, const char* message)
        {
            if (!condition)
            {
                throw std::runtime_error(message);
            }
        }

        uint32_t PassId(const RenderGraphDebugGraph& snapshot, std::string_view name)
        {
            for (uint32_t pass = 0; pass < snapshot.Passes.size(); ++pass)
            {
                if (snapshot.Passes[pass].Name == name)
                {
                    return pass;
                }
            }
            throw std::runtime_error("Pass missing: " + std::string(name));
        }

        void RunGraph(RenderBuffer& externalBuffer)
        {
            RenderGraphBuilder graph;
            auto* buffer = graph.RegisterExternalBuffer("ExternalBuffer", &externalBuffer);
            auto* read = graph.AllocateParameter<SnapshotReadParameters>();
            read->Buffer = buffer;
            auto* write = graph.AllocateParameter<SnapshotWriteParameters>();
            write->Buffer = buffer;
            const auto noCommands = [](RHI::RHICommandListBase&) {};
            const auto first = graph.AddPass("Read", SnapshotReadParameters::GetMetaData(), read, EPassFlag::Graphic, noCommands);
            graph.AddPass("Overwrite", SnapshotWriteParameters::GetMetaData(), write, EPassFlag::Graphic, noCommands);
            const auto second = graph.AddPass("ReadAgain", SnapshotReadParameters::GetMetaData(), read, EPassFlag::Graphic, noCommands);
            graph.AddPassDependency(first, second);
            const uint32_t value = 42;
            graph.AddUploadBuffer(buffer, &value, sizeof(value));

            RenderGraphTextureDesc textureDesc;
            textureDesc.Width = 16;
            textureDesc.Height = 8;
            textureDesc.MipLevels = 2;
            textureDesc.Format = RHI::ERHIFormat::R8G8B8A8_UNorm;
            textureDesc.Usage = RHI::ERHITextureCreateFlag::ShaderResource | RHI::ERHITextureCreateFlag::UAV;
            auto* texture = graph.CreateTexture("MipTexture", textureDesc);
            graph.CreateTexture("UnusedTexture", textureDesc);
            RenderGraphTextureUAVDesc viewDesc;
            viewDesc.Texture = texture;
            viewDesc.FirstMipSlice = 1;
            viewDesc.MipCount = 1;
            viewDesc.ArraySize = 1;
            auto* textureParams = graph.AllocateParameter<SnapshotTextureParameters>();
            textureParams->Target = graph.CreateTextureUAV("SecondMipUAV", viewDesc);
            graph.AddPass("WriteMip", SnapshotTextureParameters::GetMetaData(), textureParams, EPassFlag::Compute, noCommands);
            graph.AddPass("RewriteMip", SnapshotTextureParameters::GetMetaData(), textureParams, EPassFlag::Compute, noCommands);

            const std::array<RenderGraphDebugView, 2> views{{{13, 0, 0, 16, 8}, {13, 16, 0, 16, 8}}};
            graph.Execute(views);
        }

        void CheckSnapshot(const RenderGraphDebugGraph& graph)
        {
            Require(graph.Views.size() == 2 && graph.Views[1].X == 16, "View identities were lost");
            Require(graph.Passes.size() == 6 && graph.Schedule.size() == 6, "A scheduled pass is missing");
            const uint32_t upload = PassId(graph, "GraphicBufferUpload");
            const uint32_t first = PassId(graph, "Read");
            const uint32_t overwrite = PassId(graph, "Overwrite");
            const uint32_t second = PassId(graph, "ReadAgain");
            const uint32_t writeMip = PassId(graph, "WriteMip");
            const uint32_t rewriteMip = PassId(graph, "RewriteMip");
            Require(graph.Passes[upload].ScheduleIndex < graph.Passes[first].ScheduleIndex &&
                graph.Passes[first].ScheduleIndex < graph.Passes[overwrite].ScheduleIndex &&
                graph.Passes[overwrite].ScheduleIndex < graph.Passes[second].ScheduleIndex &&
                graph.Passes[writeMip].ScheduleIndex < graph.Passes[rewriteMip].ScheduleIndex, "Schedule differs from dependencies");
            Require(graph.Passes[writeMip].Queue == RHI::EQueueType::Compute, "Queue was lost");
            for (uint32_t index = 0; index < graph.Schedule.size(); ++index)
            {
                Require(graph.Passes.at(graph.Schedule[index]).ScheduleIndex == index, "Schedule IDs are inconsistent");
            }

            const auto bufferId = graph.Accesses.at(graph.Passes[upload].AccessIds.at(0)).ResourceId;
            const auto& buffer = graph.Resources.at(bufferId);
            Require(buffer.Name == "ExternalBuffer" && buffer.bExternal && !buffer.bTexture &&
                buffer.LogicalBytes == 16 && buffer.AccessIds.size() == 4 &&
                buffer.ObjectId != InvalidRenderGraphDebugId, "External buffer metadata is inconsistent");
            Require(graph.Accesses.at(buffer.AccessIds.front()).PassId == upload &&
                graph.Accesses.at(buffer.AccessIds.back()).PassId == second, "Buffer lifetimes differ from scheduled accesses");
            const auto writeAccess = graph.Accesses.at(graph.Passes[writeMip].AccessIds.at(0));
            Require(writeAccess.Range.MipIndex == 1 && GetRenderGraphDebugAccessMode(writeAccess.Access) ==
                ERenderGraphDebugAccessMode::ReadWrite, "Texture mip or UAV access was lost");
            const auto& texture = graph.Resources.at(writeAccess.ResourceId);
            Require(texture.Name == "MipTexture" && texture.MipCount == 2 && texture.LogicalBytes == 640 &&
                texture.AccessIds.size() == 2 && texture.BarrierIds.size() == 2, "Texture metadata is inconsistent");
            const auto& barrier = graph.Barriers.at(graph.Passes[rewriteMip].BarrierIds.at(0));
            Require(barrier.PassId == rewriteMip && barrier.ResourceId == writeAccess.ResourceId &&
                barrier.Before == ERHIResourceAccess::UAV && barrier.After == ERHIResourceAccess::UAV &&
                barrier.IntentRange.MipIndex == 1, "UAV transition or declared range is incorrect");
            Require(std::any_of(graph.Resources.begin(), graph.Resources.end(), [](const auto& resource)
            {
                return resource.Name == "UnusedTexture" && resource.AccessIds.empty() && resource.ObjectId == InvalidRenderGraphDebugId;
            }), "Unused logical resource should be retained without an allocation");

            using Hazard = ERenderGraphDebugHazard;
            const auto hasEdge = [&](uint32_t from, uint32_t to, uint32_t resource, Hazard hazard)
            {
                const auto& pass = graph.Passes.at(to);
                return std::any_of(pass.PredecessorEdges.begin(), pass.PredecessorEdges.end(), [&](uint32_t index)
                {
                    const auto& edge = graph.Dependencies.at(index);
                    const auto bits = static_cast<uint8_t>(edge.Hazard);
                    return edge.FromPassId == from && edge.ToPassId == to && edge.ResourceId == resource &&
                        (hazard == Hazard::None ? bits == 0 : (bits & static_cast<uint8_t>(hazard)) != 0);
                });
            };
            Require(hasEdge(upload, first, bufferId, Hazard::ReadAfterWrite) &&
                hasEdge(first, overwrite, bufferId, Hazard::WriteAfterRead) &&
                hasEdge(writeMip, rewriteMip, writeAccess.ResourceId, Hazard::WriteAfterWrite) &&
                hasEdge(first, second, InvalidRenderGraphDebugId, Hazard::None), "Expected RAW/WAR/WAW/explicit edge is missing");
            std::cout << "Snapshot: " << graph.Passes.size() << " passes, " << graph.Resources.size() << " resources, "
                << graph.Dependencies.size() << " edges, " << graph.Barriers.size() << " barriers, mip intent "
                << barrier.IntentRange.MipIndex << ", emitted range "
                << (barrier.Range.IsWholeResource() ? "whole resource" : "specific subresource") << '\n';
        }
    }

    class RenderGraphSnapshotTest final : public TestBase
    {
    public:
        void Setup() override
        {
            RHI::GRHIApi = CreateTestRHIApi();
            RHI::GRHIApi->Init();
            GTransientResourceAllocator.InitRHI();
        }

        void Run() override
        {
            RHI::RHIBufferDesc desc;
            desc.Size = 16;
            desc.Stride = sizeof(uint32_t);
            desc.Usage = RHI::ERHIBufferUsageFlag::Structured | RHI::ERHIBufferUsageFlag::ShaderResource |
                RHI::ERHIBufferUsageFlag::TransferDst;
            RenderBuffer externalBuffer(desc);
            externalBuffer.InitRHIResource();
            Require(!IsRenderGraphCaptureActive() && !EndRenderGraphCapture(), "Capture must be disabled by default");
            RunGraph(externalBuffer);
            Require(!EndRenderGraphCapture(), "Disabled capture recorded data");

            BeginRenderGraphCapture(21);
            RunGraph(externalBuffer);
            std::async(std::launch::async, [&] { RunGraph(externalBuffer); }).get();
            const auto frame = EndRenderGraphCapture();
            Require(frame && frame->FrameIndex == 21 && frame->Graphs.size() == 2, "Graphs were not isolated within the frame");
            for (const auto& graph : frame->Graphs)
            {
                CheckSnapshot(graph);
            }
            BeginRenderGraphCapture(22);
            const auto empty = EndRenderGraphCapture();
            Require(empty && empty->Graphs.empty() && frame->Graphs.size() == 2, "Completed snapshots must remain immutable");

            const auto fence = externalBuffer.GetTracker().GetLastAccessFence();
            RHI::GRHIApi->GetQueue(fence.QueueType)->WaitValue(fence.Value);
        }

        void Teardown() override
        {
            EndRenderGraphCapture();
            GTransientResourceAllocator.ReleaseRHI();
            RHI::GRHIApi->Shutdown();
            delete RHI::GRHIApi;
            RHI::GRHIApi = nullptr;
        }
    };

    REGISTER_RENDER_TEST("RenderGraphSnapshotTest", RenderGraphSnapshotTest);
}
