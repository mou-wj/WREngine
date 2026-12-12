#pragma once

#include "EditorGIViewer.h"
#include "RenderResource.h"
#include <memory>

namespace Editor
{
    class GIViewerPreview
    {
    public:
        ~GIViewerPreview();
        bool Render(const GIViewerSource& source, Core::Int2 size, ELumenViewerMode mode,
            bool bShowCardData, ELumenViewerCardView cardView, float cardExposureEV,
            const LumenViewerRadiositySettings& radiosity, const LumenViewerWorldCacheSettings& worldCache,
            bool bUseHardwareTracing, const LumenViewerDenoiserSettings& denoiser, std::optional<Core::UInt2> inspectPixel,
            bool bProbeOverlay, bool bProbeOverlayNormal);
        void ResetCamera(const GIViewerSource& source);
        void UpdateCamera(const GIViewerSource& source);
        void Reset();
        void ResetCache();
        RenderCore::RenderTexture* GetTexture() const { return m_Color.get(); }
        uint32_t GetSurfaceCardCount() const { return m_Renderer.GetSurfaceCardCount(); }
        LumenViewerRayTracingInfo GetRayTracingInfo() const { return m_Renderer.GetRayTracingInfo(); }
        uint32_t GetRadiosityIteration() const { return m_Renderer.GetRadiosityIteration(); }
        const LumenViewerDebugInfo& GetDebugInfo() const { return m_Renderer.GetDebugInfo(); }
        const LumenViewerDebugSample* GetDebugSample() const { return m_Renderer.GetDebugSample(); }

    private:
        bool RenderPreview(const GIViewerSource& source, Core::Int2 size, ELumenViewerMode mode,
            bool bShowCardData, ELumenViewerCardView cardView, float cardExposureEV,
            const LumenViewerRadiositySettings& radiosity, const LumenViewerWorldCacheSettings& worldCache,
            bool bUseHardwareTracing, const LumenViewerDenoiserSettings& denoiser, std::optional<Core::UInt2> inspectPixel,
            bool bProbeOverlay, bool bProbeOverlayNormal);
        void WaitForLastDraw();
        Core::Float3 OrbitDirection() const;
        std::unique_ptr<RenderCore::RenderTexture> m_Color;
        GIViewerRenderer m_Renderer;
        Engine::SceneInterface* m_CameraScene = nullptr;
        Core::Float3 m_Focus{};
        float m_Distance = 5.0f;
        float m_Yaw = 0.0f;
        float m_Pitch = 0.0f;
        float m_FovY = Core::DegToRad(45.0f);
        float m_MaxDistance = 100.0f;
        int m_DragButton = -1;
        bool m_bDragging = false;
        bool m_bResetCachePending = false;
    };
}
