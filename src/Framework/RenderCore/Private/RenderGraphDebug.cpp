#include "RenderGraphDebugCapture.h"

#include <algorithm>
#include <atomic>
#include <limits>
#include <mutex>

namespace RenderCore
{
    using namespace RHI;

    namespace
    {
        ERenderGraphDebugHazard DescribeHazard(ERHIResourceAccess before, ERHIResourceAccess after)
        {
            using Mode = ERenderGraphDebugAccessMode;
            using Hazard = ERenderGraphDebugHazard;
            const auto previous = GetRenderGraphDebugAccessMode(before);
            const auto current = GetRenderGraphDebugAccessMode(after);
            const bool readBefore = previous == Mode::Read || previous == Mode::ReadWrite;
            const bool writeBefore = previous == Mode::Write || previous == Mode::ReadWrite;
            const bool readAfter = current == Mode::Read || current == Mode::ReadWrite;
            const bool writeAfter = current == Mode::Write || current == Mode::ReadWrite;
            uint8_t result = 0;
            if (writeBefore && readAfter)
            {
                result |= static_cast<uint8_t>(Hazard::ReadAfterWrite);
            }
            if (readBefore && writeAfter)
            {
                result |= static_cast<uint8_t>(Hazard::WriteAfterRead);
            }
            if (writeBefore && writeAfter)
            {
                result |= static_cast<uint8_t>(Hazard::WriteAfterWrite);
            }
            return static_cast<Hazard>(result);
        }

        std::optional<uint64_t> EstimateTextureBytes(const RHITextureDesc& desc)
        {
            const auto format = GFormatInfoMap.find(desc.Format);
            if (format == GFormatInfoMap.end() || !format->second.BytesPerPixel || !desc.MipLevels ||
                !desc.Width || !desc.Height || !desc.Depth || !desc.ArraySize || !desc.SampleCount)
            {
                return std::nullopt;
            }

            uint64_t bytes = 0;
            for (uint32_t mip = 0; mip < desc.MipLevels; ++mip)
            {
                const uint32_t shift = std::min(mip, 31u);
                const uint32_t factors[]{std::max(1u, desc.Width >> shift), std::max(1u, desc.Height >> shift),
                    std::max(1u, desc.Depth >> shift), desc.ArraySize, desc.SampleCount, format->second.BytesPerPixel};
                uint64_t mipBytes = 1;
                for (uint32_t factor : factors)
                {
                    if (mipBytes > std::numeric_limits<uint64_t>::max() / factor)
                    {
                        return std::nullopt;
                    }
                    mipBytes *= factor;
                }
                if (bytes > std::numeric_limits<uint64_t>::max() - mipBytes)
                {
                    return std::nullopt;
                }
                bytes += mipBytes;
            }
            return bytes;
        }
    }

    RenderGraphBuilder::DebugCapture::DebugCapture(const RenderGraphBuilder& builder, std::span<const RenderGraphDebugView> views)
    {
        Graph.Views.assign(views.begin(), views.end());
        for (const auto* pass : builder.m_Passes)
        {
            PassIds.emplace(pass, static_cast<uint32_t>(Graph.Passes.size()));
            auto& record = Graph.Passes.emplace_back();
            record.Name = pass->GetName();
            record.Queue = static_cast<EQueueType>(pass->GetPassFlag());
        }
        for (const auto* pass : builder.m_Passes)
        {
            for (const auto* producer : pass->_passProducers)
            {
                AddDependency(producer, pass, nullptr, {}, ERHIResourceAccess::Unknown, ERHIResourceAccess::Unknown);
            }
        }

        // Include unused resources, with deterministic IDs for the same graph declaration.
        std::vector<RenderGraphResource*> resources;
        for (const auto& [name, texture] : builder.m_TextureCache)
        {
            if (texture)
            {
                resources.push_back(texture);
            }
        }
        for (const auto& [name, buffer] : builder.m_BufferCache)
        {
            if (buffer)
            {
                resources.push_back(buffer);
            }
        }
        std::sort(resources.begin(), resources.end(), [](const auto* left, const auto* right)
        {
            if (left->GetName() == right->GetName())
            {
                return left->GetType() < right->GetType();
            }
            return left->GetName() < right->GetName();
        });
        for (auto* resource : resources)
        {
            AddResource(resource);
        }
    }

    uint32_t RenderGraphBuilder::DebugCapture::AddResource(RenderGraphResource* resource)
    {
        const auto [entry, inserted] = ResourceIds.try_emplace(resource, static_cast<uint32_t>(Graph.Resources.size()));
        if (inserted)
        {
            auto& record = Graph.Resources.emplace_back();
            record.Name = resource->GetName();
            record.bTexture = resource->GetType() == RenderGraphResourceType::Texture;
            if (record.bTexture)
            {
                const auto* texture = static_cast<const RenderGraphTexture*>(resource);
                const auto& desc = texture->GetDesc();
                record.bExternal = texture->m_bIsExternal;
                record.Width = desc.Width;
                record.Height = desc.Height;
                record.Depth = desc.Depth;
                record.MipCount = desc.MipLevels;
                record.ArraySize = desc.ArraySize;
                record.SampleCount = desc.SampleCount;
                record.TextureType = desc.Type;
                record.Format = desc.Format;
                record.Usage = desc.Usage.GetBits();
                record.LogicalBytes = EstimateTextureBytes(desc);
            }
            else
            {
                const auto* buffer = static_cast<const RenderGraphBuffer*>(resource);
                const auto& desc = buffer->GetDesc();
                record.bExternal = buffer->m_bIsExternal;
                record.Usage = desc.Usage.GetBits();
                record.Stride = desc.Stride;
                record.LogicalBytes = desc.Size;
            }
        }
        return entry->second;
    }

    void RenderGraphBuilder::DebugCapture::AddDependency(const RenderGraphPass* producer, const RenderGraphPass* consumer,
        RenderGraphResource* resource, const RHISubresourceRange& range,
        ERHIResourceAccess before, ERHIResourceAccess after)
    {
        const auto from = PassIds.find(producer);
        const auto to = PassIds.find(consumer);
        if (from == PassIds.end() || to == PassIds.end())
        {
            return;
        }
        const auto edgeId = static_cast<uint32_t>(Graph.Dependencies.size());
        const auto resourceId = resource ? AddResource(resource) : InvalidRenderGraphDebugId;
        Graph.Dependencies.push_back({from->second, to->second, resourceId, DescribeHazard(before, after), range});
        Graph.Passes[from->second].SuccessorEdges.push_back(edgeId);
        Graph.Passes[to->second].PredecessorEdges.push_back(edgeId);
    }

    void RenderGraphBuilder::DebugCapture::AddBarrier(const RenderGraphPass* pass, RenderGraphResource* resource,
        const RHITransitionInfo& barrier, const RHISubresourceRange& intentRange)
    {
        const auto passId = PassIds.at(pass);
        const auto resourceId = AddResource(resource);
        const auto barrierId = static_cast<uint32_t>(Graph.Barriers.size());
        Graph.Barriers.push_back({passId, resourceId, barrier.AccessBefore, barrier.AccessAfter,
            DescribeHazard(barrier.AccessBefore, barrier.AccessAfter), barrier, intentRange});
        Graph.Passes[passId].BarrierIds.push_back(barrierId);
    }

    void RenderGraphBuilder::DebugCapture::AddAccess(uint32_t passId, RenderGraphResource* resource, ERHIResourceAccess access,
        const RHISubresourceRange& range)
    {
        const auto resourceId = AddResource(resource);
        const auto accessId = static_cast<uint32_t>(Graph.Accesses.size());
        Graph.Accesses.push_back({passId, resourceId, access, range});
        Graph.Passes[passId].AccessIds.push_back(accessId);
        Graph.Resources[resourceId].AccessIds.push_back(accessId);
    }

    void RenderGraphBuilder::DebugCapture::Finish(const RenderGraphBuilder& builder)
    {
        uint32_t groupId = 0;
        for (const auto& group : builder.m_ParallelPasses)
        {
            for (const auto* pass : group)
            {
                const uint32_t passId = PassIds.at(pass);
                auto& record = Graph.Passes[passId];
                record.ScheduleGroup = groupId;
                record.ScheduleIndex = static_cast<uint32_t>(Graph.Schedule.size());
                Graph.Schedule.push_back(passId);
                for (const auto& intent : pass->_textureIntents)
                {
                    AddAccess(passId, intent.Texture, intent.RequiredAccess, intent.SubresourceRange);
                }
                for (const auto& intent : pass->_bufferStates)
                {
                    AddAccess(passId, intent.Buffer, intent.RequiredAccess, {});
                }
                for (const uint32_t barrierId : record.BarrierIds)
                {
                    Graph.Resources[Graph.Barriers[barrierId].ResourceId].BarrierIds.push_back(barrierId);
                }
            }
            ++groupId;
        }

        // Object identity only. Native allocation size, aliasing and residency
        // are not reported by the graph and are not inferred from addresses.
        std::vector<const RHIResource*> objects;
        objects.resize(Graph.Resources.size());
        for (const auto& [resource, resourceId] : ResourceIds)
        {
            auto& record = Graph.Resources[resourceId];
            objects[resourceId] = resource->GetRHIResource();
            const auto lifetime = builder.m_ResourceLifetimes.find(resource);
            if (lifetime != builder.m_ResourceLifetimes.end())
            {
                record.AllocationBegin = lifetime->second.BeginPassIndex;
                record.AllocationEnd = lifetime->second.EndPassIndex;
            }
        }
        std::unordered_map<const RHIResource*, uint32_t> objectIds;
        for (uint32_t id = 0; id < objects.size(); ++id)
        {
            if (const auto* object = objects[id])
            {
                const auto entry = objectIds.try_emplace(object, static_cast<uint32_t>(objectIds.size())).first;
                Graph.Resources[id].ObjectId = entry->second;
            }
        }
    }

    namespace
    {
        std::atomic<uint64_t> GActiveCapture = 0;
        std::mutex GCaptureMutex;
        uint64_t GCaptureSequence = 0;
        std::shared_ptr<RenderGraphDebugFrame> GPendingFrame;
    }

    void BeginRenderGraphCapture(uint64_t frameIndex)
    {
        const std::lock_guard lock(GCaptureMutex);
        GPendingFrame = std::make_shared<RenderGraphDebugFrame>();
        GPendingFrame->FrameIndex = frameIndex;
        GActiveCapture.store(++GCaptureSequence, std::memory_order_release);
    }

    std::shared_ptr<const RenderGraphDebugFrame> EndRenderGraphCapture()
    {
        const std::lock_guard lock(GCaptureMutex);
        GActiveCapture.store(0, std::memory_order_release);
        return std::move(GPendingFrame);
    }

    uint64_t GetRenderGraphCaptureTicket()
    {
        return GActiveCapture.load(std::memory_order_acquire);
    }

    bool IsRenderGraphCaptureActive()
    {
        return GetRenderGraphCaptureTicket() != 0;
    }

    void PublishRenderGraphDebugGraph(uint64_t ticket, RenderGraphDebugGraph&& graph)
    {
        const std::lock_guard lock(GCaptureMutex);
        if (ticket == GetRenderGraphCaptureTicket() && GPendingFrame)
        {
            GPendingFrame->Graphs.push_back(std::move(graph));
        }
    }
}
