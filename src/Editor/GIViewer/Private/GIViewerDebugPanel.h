#pragma once

#include "GIViewerRenderer.h"

namespace Editor
{
    bool DrawGIFlow(ELumenViewerMode& mode, ELumenViewerCardView& channel, bool bShowCardData, bool bProbeOverlay);
    void DrawGIViewInformation(ELumenViewerMode mode, ELumenViewerCardView channel, bool bShowCardData,
        float exposure, const LumenViewerDebugInfo& info, uint32_t cardCount, uint32_t iteration, bool bPlacementOverlay);
    void DrawGIInspection(const LumenViewerDebugSample& sample, uint32_t tileSize, bool bDetailed);
}
