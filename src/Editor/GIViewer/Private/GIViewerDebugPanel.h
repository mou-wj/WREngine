#pragma once

#include "GIViewerRenderer.h"

namespace Editor
{
    void DrawGIViewInformation(Renderer::ELumenViewerMode mode, Renderer::ELumenViewerCardView channel, bool bShowCardData,
        float exposure, const Renderer::LumenViewerDebugInfo& info, uint32_t cardCount, uint32_t iteration, bool bPlacementOverlay);
    void DrawGIInspection(const Renderer::LumenViewerDebugSample& sample, uint32_t tileSize, bool bDetailed);
}
