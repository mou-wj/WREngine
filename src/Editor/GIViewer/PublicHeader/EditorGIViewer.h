#pragma once

#include "ImWidget.h"
#include "Math.hpp"
#include "GIViewerRenderer.h"
#include <functional>
#include <memory>

namespace Engine
{
    class SceneInterface;
    class SceneView;
}

namespace Editor
{
    struct GIViewerSource
    {
        Engine::SceneInterface* Scene = nullptr;
        const Engine::SceneView* View = nullptr;
    };

    class GIViewerPreview;

    class GIVIEWER_API EditorGIViewer final : public ImGUISlate::PopupImWidget
    {
    public:
        explicit EditorGIViewer(std::function<GIViewerSource()> getSource);
        ~EditorGIViewer() override;
        void Open();
        void Reset();
        void Draw() override;
        bool HitTest(float x, float y) const override;

    private:
        std::function<GIViewerSource()> m_GetSource;
        std::unique_ptr<GIViewerPreview> m_Preview;
        SlateCore::WidgetGeometry m_PopupGeometry;
        Core::Int2 m_PreviewSize{640, 360};
        Renderer::ELumenViewerMode m_Mode = Renderer::ELumenViewerMode::Scene;
        Renderer::ELumenViewerCardView m_CardView = Renderer::ELumenViewerCardView::BaseColor;
        float m_CardExposureEV = 3.0f;
        float m_CardIndirectExposureEV = 8.0f;
        Renderer::LumenViewerRadiositySettings m_Radiosity;
        Renderer::LumenViewerWorldCacheSettings m_WorldCache;
        Renderer::LumenViewerDenoiserSettings m_Denoiser;
        std::optional<Core::UInt2> m_SelectionPixel;
        std::optional<Renderer::LumenViewerDebugSample> m_Selection;
        double m_NextInspectionTime = 0.0;
        bool m_bProbeOverlay = false;
        bool m_bProbeOverlayNormal = false;
        bool m_bUseHardwareTracing = false;
        bool m_bShowCardData = true;
        bool m_bOpen = false;
        bool m_bVisible = false;
        bool m_bHasScene = false;
    };
}
