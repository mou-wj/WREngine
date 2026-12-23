#pragma once

#include "../Framework/Renderer/Private/GI/SurfaceCacheDirectLighting.h"

namespace Test
{
    // Modes: 0 albedo, 1 normal, 2 coverage/Card tiles, 3 roughness, 4 metallic.
    void AddSurfaceCacheDebugPass(RenderCore::RenderGraphBuilder& builder,
        const Renderer::SurfaceCacheMaterialParameters& cache, RenderCore::RenderGraphTextureRef output, uint32_t mode = 0,
        uint32_t selectedCardIndex = UINT32_MAX);

    // 32x32 pixels per query: modes 0 albedo, 1 normal, 2 Card ID; magenta = hit without coverage.
    void AddSurfaceCacheQueryDebugPass(RenderCore::RenderGraphBuilder& builder,
        RenderCore::RenderGraphBufferRef results, uint32_t queryCount, RenderCore::RenderGraphTextureRef output, uint32_t mode = 0);

    // Query results = null displays the atlas; otherwise displays 32x32 swatches of queried radiance.
    void AddSurfaceCacheLightingDebugPass(RenderCore::RenderGraphBuilder& builder,
        const Renderer::SurfaceCacheLightingParameters& lighting, RenderCore::RenderGraphTextureRef output,
        RenderCore::RenderGraphBufferRef queryResults = nullptr, uint32_t queryCount = 0, float exposure = 1);
}
