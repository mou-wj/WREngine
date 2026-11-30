#pragma once

#include "RenderGraphBuilder.h"
#include "RenderGraphDebug.h"

namespace RenderCore
{
    uint64_t GetRenderGraphCaptureTicket();
    void PublishRenderGraphDebugGraph(uint64_t ticket, RenderGraphDebugGraph&& graph);

    struct RenderGraphBuilder::DebugCapture
    {
        DebugCapture(const RenderGraphBuilder& builder, std::span<const RenderGraphDebugView> views);
        uint32_t AddResource(RenderGraphResource* resource);
        void AddDependency(const RenderGraphPass* producer, const RenderGraphPass* consumer,
            RenderGraphResource* resource, const RHI::RHISubresourceRange& range,
            RHI::ERHIResourceAccess before, RHI::ERHIResourceAccess after);
        void AddBarrier(const RenderGraphPass* pass, RenderGraphResource* resource,
            const RHI::RHITransitionInfo& barrier, const RHI::RHISubresourceRange& intentRange);
        void AddAccess(uint32_t passId, RenderGraphResource* resource, RHI::ERHIResourceAccess access,
            const RHI::RHISubresourceRange& range);
        void Finish(const RenderGraphBuilder& builder);

        RenderGraphDebugGraph Graph;
        std::unordered_map<const RenderGraphPass*, uint32_t> PassIds;
        std::unordered_map<RenderGraphResource*, uint32_t> ResourceIds;
    };
}
