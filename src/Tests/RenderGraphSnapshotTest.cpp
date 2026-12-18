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

        BEGIN_SHADER_PARAMETER_STRUCT(SnapshotTextureReadParameters)
            RDG_TEXTURE_ACCESS(Source, ERHIResourceAccess::SRV)
        END_SHADER_PARAMETER_STRUCT(SnapshotTextureReadParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(SnapshotTextureParameters)
            SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, Target)
        END_SHADER_PARAMETER_STRUCT(SnapshotTextureParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(SnapshotPairParameters)
            SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, First)
            SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, Second)
        END_SHADER_PARAMETER_STRUCT(SnapshotPairParameters)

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

        void CheckTracker()
        {
            using Range = RHI::RHISubresourceRange;
            constexpr auto all = Range::KAllSubresources;
            RenderTextureTracker tracker;
            tracker.Initialize(3, 2, 2);
            tracker.UpdateSubresourceAccess({}, ERHIResourceAccess::SRV);
            tracker.UpdateSubresourceAccess({1, all, 0}, ERHIResourceAccess::TransferDest);
            tracker.UpdateSubresourceAccess({all, 2, all}, ERHIResourceAccess::UAV);
            Require(tracker.GetSubresourceAccess({}) == ERHIResourceAccess::Unknown &&
                tracker.GetSubresourceAccess({1, all, 0}) == ERHIResourceAccess::Unknown &&
                tracker.GetSubresourceAccess({1, 1, 0}) == ERHIResourceAccess::TransferDest &&
                tracker.GetSubresourceAccess({1, 1, 1}) == ERHIResourceAccess::SRV &&
                tracker.GetSubresourceAccess({all, 2, all}) == ERHIResourceAccess::UAV, "Overlapping tracker ranges are incorrect");
            auto changes = tracker.GetNeededTransientSubInfo(ERHIResourceAccess::SRV, 0, 3, 0, 2, 0, 2);
            Require(changes.size() == 6, "Tracker lost partial writes");
            tracker.UpdateSubresourceAccess({}, ERHIResourceAccess::SRV);
            Require(tracker.GetNeededTransientSubInfo(ERHIResourceAccess::SRV, 0, 3, 0, 2, 0, 2).empty(),
                "Whole texture transition did not replace partial states");
        }

        template<typename Batch>
        void CheckBarrierBatch(RenderGraphTexture* texture, RenderGraphBuffer* buffer)
        {
            using Range = RHI::RHISubresourceRange;
            using Info = RHI::RHITransitionInfo;
            constexpr auto all = Range::KAllSubresources;
            auto makeTransition = [](uint32_t mip, uint32_t layer)
            {
                Info info(static_cast<RHI::RHITexture*>(nullptr), ERHIResourceAccess::UAV, ERHIResourceAccess::SRV);
                static_cast<Range&>(info) = {mip, layer, 0};
                return info;
            };

            Batch batch;
            batch.AddTransition(texture, makeTransition(0, 1));
            batch.AddTransition(texture, makeTransition(1, 1));
            Info bufferInfo;
            bufferInfo.Type = Info::EType::Buffer;
            batch.AddTransition(buffer, bufferInfo);
            for (uint32_t layer = 0; layer < 3; ++layer)
            {
                batch.AddTransition(texture, makeTransition(1, layer));
            }
            for (uint32_t layer = 0; layer < 3; ++layer)
            {
                batch.AddTransition(texture, makeTransition(0, layer));
                batch.AddTransition(texture, makeTransition(1, layer));
            }
            batch.Process();
            const auto& result = batch.GetTransitions();
            Require(result.size() == 4 && result[0].Texture == texture->GetRHITexture() &&
                static_cast<const Range&>(result[0]) == Range(all, 1, 0) && result[1].Buffer == buffer->GetRHIBuffer() &&
                static_cast<const Range&>(result[2]) == Range(1, all, 0) &&
                static_cast<const Range&>(result[3]) == Range(all, all, 0), "Incorrect compacted barrier batch");

            auto checkSeparate = [&](Info second)
            {
                Batch split;
                split.AddTransition(texture, makeTransition(0, 1));
                split.AddTransition(texture, second);
                split.Process();
                Require(split.GetTransitions().size() == 2, "Merged incompatible texture barriers");
            };
            auto changed = makeTransition(1, 1);
            changed.AccessBefore = ERHIResourceAccess::TransferDest;
            checkSeparate(changed);
            changed = makeTransition(1, 1);
            changed.QueueTypeAfter = RHI::EQueueType::Compute;
            checkSeparate(changed);
            changed = makeTransition(1, 1);
            changed.Flags = RHI::EResourceTransitionFlags::Discard;
            checkSeparate(changed);
            checkSeparate(makeTransition(1, 2));
            checkSeparate(makeTransition(0, 1));

            Batch partial;
            partial.AddTransition(texture, makeTransition(0, 0));
            partial.AddTransition(texture, makeTransition(0, 2));
            partial.Process();
            Require(partial.GetTransitions().size() == 2, "Merged across a missing array layer");
        }

        void CheckOverlappingRanges(RenderBuffer& buffer)
        {
            RHI::RHITextureDesc desc;
            desc.Width = desc.Height = 16;
            desc.MipLevels = 2;
            desc.ArraySize = 3;
            desc.Type = RHI::ERHITextureType::Texture2DArray;
            desc.Format = RHI::ERHIFormat::R8G8B8A8_UNorm;
            desc.Usage = RHI::ERHITextureCreateFlag::ShaderResource | RHI::ERHITextureCreateFlag::UAV;
            RenderTexture texture(desc);
            texture.InitRHIResource();
            auto& tracker = texture.GetTracker();
            const auto noCommands = [](RHI::RHICommandListBase&) {};

            BeginRenderGraphCapture(23);
            {
                RenderGraphBuilder graph;
                auto* read = graph.AllocateParameter<SnapshotTextureReadParameters>();
                read->Source = graph.RegisterExternalTexture("Layers", &texture);
                auto write = [&](const char* name, uint32_t mip, uint32_t layer, uint32_t count)
                {
                    RenderGraphTextureUAVDesc view;
                    view.Texture = read->Source;
                    view.FirstMipSlice = mip;
                    view.FirstArraySlice = layer;
                    view.ArraySize = count;
                    auto* params = graph.AllocateParameter<SnapshotTextureParameters>();
                    params->Target = graph.CreateTextureUAV(name, view);
                    graph.AddPass(name, SnapshotTextureParameters::GetMetaData(), params, EPassFlag::Graphic, noCommands);
                };
                graph.AddPass("ReadAll", SnapshotTextureReadParameters::GetMetaData(), read, EPassFlag::Graphic, noCommands);
                write("Tail", 1, 1, 2);
                write("Head", 0, 0, 1);
                graph.AddPass("ReadAfterWrites", SnapshotTextureReadParameters::GetMetaData(), read, EPassFlag::Graphic, noCommands);
                write("Last", 1, 2, 1);
                graph.Execute();
            }
            Require(tracker.GetSubresourceAccess({1, 2, 0}) == ERHIResourceAccess::UAV &&
                tracker.GetSubresourceAccess({1, 1, 0}) == ERHIResourceAccess::SRV &&
                tracker.GetSubresourceAccess({}) == ERHIResourceAccess::Unknown, "Incorrect mixed final state");

            {
                RenderGraphBuilder graph;
                auto* read = graph.AllocateParameter<SnapshotTextureReadParameters>();
                read->Source = graph.RegisterExternalTexture("Layers", &texture);
                graph.AddPass("NextGraph", SnapshotTextureReadParameters::GetMetaData(), read, EPassFlag::Graphic, noCommands);
                auto* independent = graph.AllocateParameter<SnapshotReadParameters>();
                independent->Buffer = graph.RegisterExternalBuffer("Independent", &buffer);
                graph.AddPass("Independent", SnapshotReadParameters::GetMetaData(), independent, EPassFlag::Compute, noCommands);
                graph.Execute();
            }
            const auto frame = EndRenderGraphCapture();
            const auto fence = tracker.GetLastAccessFence();
            RHI::GRHIApi->GetQueue(fence.QueueType)->WaitValue(fence.Value);
            Require(frame && frame->Graphs.size() == 2, "Missing texture graphs");
            Require(fence.QueueType == RHI::GRHIApi->GetQueue(RHI::EQueueType::Graphics)->GetType() &&
                buffer.GetTracker().GetLastAccessFence().QueueType == RHI::GRHIApi->GetQueue(RHI::EQueueType::Compute)->GetType(),
                "A mixed group overwrote another queue's last access fence");
            const auto& graph = frame->Graphs.front();
            const auto all = PassId(graph, "ReadAll");
            const auto tail = PassId(graph, "Tail");
            const auto head = PassId(graph, "Head");
            const auto after = PassId(graph, "ReadAfterWrites");
            auto hasEdge = [&](uint32_t from, uint32_t to)
            {
                return std::any_of(graph.Dependencies.begin(), graph.Dependencies.end(), [&](const auto& edge)
                {
                    return edge.FromPassId == from && edge.ToPassId == to;
                });
            };
            Require(hasEdge(all, tail) && hasEdge(all, head) && hasEdge(tail, after) && hasEdge(head, after) &&
                !hasEdge(tail, head) && graph.Passes[tail].ScheduleGroup == graph.Passes[head].ScheduleGroup,
                "Subresource dependencies do not match overlap");
            Require(graph.Passes[tail].BarrierIds.size() == 2 && graph.Passes[after].BarrierIds.size() == 3,
                "Partial array or whole read emitted the wrong number of barriers");
            const auto& barriers = frame->Graphs.back().Barriers;
            Require(barriers.size() == 1 && barriers[0].Range == RHI::RHISubresourceRange(1, 2, 0) &&
                barriers[0].IntentRange.IsWholeResource() && barriers[0].Before == ERHIResourceAccess::UAV &&
                barriers[0].After == ERHIResourceAccess::SRV && tracker.GetSubresourceAccess({}) == ERHIResourceAccess::SRV,
                "Next graph did not transition exactly the modified subresource");

            RenderGraphBuilder layerGraph;
            auto* read = layerGraph.AllocateParameter<SnapshotTextureReadParameters>();
            read->Source = layerGraph.RegisterExternalTexture("Layers", &texture);
            auto* rdgBuffer = layerGraph.RegisterExternalBuffer("Independent", &buffer);
            CheckBarrierBatch<BarrierBatchBegin>(read->Source, rdgBuffer);
            CheckBarrierBatch<BarrierBatchEnd>(read->Source, rdgBuffer);

            // 两个前驱分别写同一层的不同 Mip，读整图时只需转换这一层。
            BeginRenderGraphCapture(24);
            auto makeView = [&](const std::string& name, uint32_t mip, uint32_t layer, uint32_t count)
            {
                RenderGraphTextureUAVDesc view;
                view.Texture = read->Source;
                view.FirstMipSlice = mip;
                view.FirstArraySlice = layer;
                view.ArraySize = count;
                return layerGraph.CreateTextureUAV(name, view);
            };
            auto* pair = layerGraph.AllocateParameter<SnapshotPairParameters>();
            pair->First = makeView("UpperMip", 1, 1, 1);
            pair->Second = makeView("LowerMip", 0, 1, 1);
            for (uint32_t mip = 0; mip < desc.MipLevels; ++mip)
            {
                auto* params = layerGraph.AllocateParameter<SnapshotTextureParameters>();
                params->Target = mip == 0 ? pair->Second : pair->First;
                const auto name = "WriteLayerMip" + std::to_string(mip);
                layerGraph.AddPass(name, SnapshotTextureParameters::GetMetaData(), params, EPassFlag::Graphic, noCommands);
            }
            layerGraph.AddPass("ReadLayer", SnapshotTextureReadParameters::GetMetaData(), read, EPassFlag::Graphic, noCommands);
            layerGraph.AddPass("WritePair", SnapshotPairParameters::GetMetaData(), pair, EPassFlag::Graphic, noCommands);
            layerGraph.AddPass("ReadPair", SnapshotTextureReadParameters::GetMetaData(), read, EPassFlag::Graphic, noCommands);

            auto* column = layerGraph.AllocateParameter<SnapshotPairParameters>();
            column->First = makeView("LastLayers", 1, 1, 2);
            column->Second = makeView("FirstLayer", 1, 0, 1);
            layerGraph.AddPass("WriteColumn", SnapshotPairParameters::GetMetaData(), column, EPassFlag::Graphic, noCommands);
            layerGraph.AddPass("ReadColumn", SnapshotTextureReadParameters::GetMetaData(), read, EPassFlag::Graphic, noCommands);
            layerGraph.Execute();
            const auto layerFrame = EndRenderGraphCapture();
            const auto completed = tracker.GetLastAccessFence();
            RHI::GRHIApi->GetQueue(completed.QueueType)->WaitValue(completed.Value);
            Require(tracker.GetSubresourceAccess({}) == ERHIResourceAccess::SRV, "Merged layer did not return to SRV");

            using Range = RHI::RHISubresourceRange;
            constexpr auto any = Range::KAllSubresources;
            Require(layerFrame && layerFrame->Graphs.size() == 1, "Missing merged layer graph");
            const auto& snapshot = layerFrame->Graphs.front();
            const auto& splitRead = snapshot.Passes[PassId(snapshot, "ReadLayer")];
            Require(splitRead.BarrierIds.size() == 1 && splitRead.PredecessorEdges.size() == 2 &&
                snapshot.Barriers.at(splitRead.BarrierIds.front()).Range == Range(any, 1, 0),
                "Merged transition lost separate producer dependencies");
            for (uint32_t mip = 0; mip < desc.MipLevels; ++mip)
            {
                const auto producer = PassId(snapshot, "WriteLayerMip" + std::to_string(mip));
                const auto& edges = snapshot.Passes[producer].SuccessorEdges;
                Require(edges.size() == 1 && snapshot.Dependencies.at(edges.front()).Range == Range(mip, 1, 0),
                    "Producer edge covers the wrong mip");
            }

            const auto& write = snapshot.Passes[PassId(snapshot, "WritePair")];
            Require(write.AccessIds.size() == 1 && write.BarrierIds.size() == 1 &&
                snapshot.Accesses.at(write.AccessIds.front()).Range == Range(any, 1, any) &&
                snapshot.Barriers.at(write.BarrierIds.front()).IntentRange == Range(any, 1, any) &&
                snapshot.Barriers.at(write.BarrierIds.front()).Range == Range(any, 1, 0),
                "Pass declarations and captured layer barriers should be compact");
            Require(write.SuccessorEdges.size() == 1 &&
                snapshot.Dependencies.at(write.SuccessorEdges.front()).Range == Range(any, 1, 0),
                "Identical dependencies from a single producer should be merged");

            const auto& writeColumn = snapshot.Passes[PassId(snapshot, "WriteColumn")];
            const auto& readColumn = snapshot.Passes[PassId(snapshot, "ReadColumn")];
            Require(writeColumn.AccessIds.size() == 1 && writeColumn.BarrierIds.size() == 1 &&
                snapshot.Accesses.at(writeColumn.AccessIds.front()).Range == Range(1, any, any) &&
                readColumn.BarrierIds.size() == 1 && snapshot.Barriers.at(readColumn.BarrierIds.front()).Range == Range(1, any, 0),
                "All array layers of one mip should use a single range");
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
                barrier.IntentRange.MipIndex == 1 && barrier.Range == RHI::RHISubresourceRange(1, 0, 0), "UAV transition or declared range is incorrect");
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

            Require(externalBuffer.GetTracker().GetLastAccess() == ERHIResourceAccess::SRV,
                "External buffer did not retain its final read access");
            CheckTracker();
            CheckOverlappingRanges(externalBuffer);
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
