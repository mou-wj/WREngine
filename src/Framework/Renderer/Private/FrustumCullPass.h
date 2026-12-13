#pragma once

#include "RenderGraphBuilder.h"

namespace Renderer
{
    BEGIN_SHADER_PARAMETER_STRUCT(InstanceCullBounds)
        SHADER_PARAMETER(Core::Float4, Min)
        SHADER_PARAMETER(Core::Float4, Max)
    END_SHADER_PARAMETER_STRUCT(InstanceCullBounds)

    BEGIN_SHADER_PARAMETER_STRUCT(InstanceCullWord)
        SHADER_PARAMETER(uint32_t, Value)
    END_SHADER_PARAMETER_STRUCT(InstanceCullWord)

    // Output: one visibility flag per world-space bound, indexed by instance ID.
    RENDERER_API RenderCore::RenderGraphBufferRef AddFrustumCullPass(RenderCore::RenderGraphBuilder& builder,
        RenderCore::RenderGraphBufferRef bounds, const Core::Float4x4& viewProjection, bool bDepthRangeZeroToOne);
}
