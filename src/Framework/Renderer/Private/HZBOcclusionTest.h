#pragma once

#include "FrustumCullPass.h"

namespace Renderer
{
    // Far-depth pyramid in native texture coordinates. Output flags include the input frustum mask.
    // A null result means the caller should continue using the frustum mask.
    RENDERER_API RenderCore::RenderGraphBufferRef AddHZBOcclusionTestPass(RenderCore::RenderGraphBuilder& builder,
        RenderCore::RenderGraphBufferRef bounds, RenderCore::RenderGraphBufferRef frustumFlags,
        RenderCore::RenderGraphTextureRef depthPyramid, const Core::Float4x4& viewProjection, bool bDepthRangeZeroToOne);
}
