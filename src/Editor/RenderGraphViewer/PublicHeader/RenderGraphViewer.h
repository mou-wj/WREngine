#pragma once

#include "ImWidget.h"
#include <array>
#include <memory>
#include <vector>

namespace RenderCore
{
    struct RenderGraphDebugFrame;
    struct RenderGraphDebugGraph;
    struct RenderGraphDebugBarrier;
}

namespace Editor
{
    class RENDERGRAPHVIEWER_API RenderGraphViewer final : public ImGUISlate::PopupImWidget
    {
    public:
        ~RenderGraphViewer() override;
        void Open();
        void BeginFrame();
        void EndFrame();
        void Draw() override;
        bool HitTest(float x, float y) const override;

    private:
        enum class EPage { Overview, Passes, Resources, Graph, Lifetime, Barriers, None };
        enum class ENodeType { Pass, Resource };

        void DrawOverview(const RenderCore::RenderGraphDebugGraph& graph) const;
        void DrawPasses(const RenderCore::RenderGraphDebugGraph& graph);
        void DrawResources(const RenderCore::RenderGraphDebugGraph& graph);
        void DrawGraph(const RenderCore::RenderGraphDebugGraph& graph);
        void DrawLifetime(const RenderCore::RenderGraphDebugGraph& graph);
        void DrawBarriers(const RenderCore::RenderGraphDebugGraph& graph);
        void DrawBarrierTable(const RenderCore::RenderGraphDebugGraph& graph, const std::vector<uint32_t>* subset, const char* id);
        void DrawPassLink(const RenderCore::RenderGraphDebugGraph& graph, uint32_t id);
        void DrawResourceLink(const RenderCore::RenderGraphDebugGraph& graph, uint32_t id);
        void DrawResourceFilters(const char* id);
        void SelectPass(uint32_t id, bool navigate);
        void SelectResource(uint32_t id, bool navigate);
        void ResetSelection();
        bool MatchesResource(const RenderCore::RenderGraphDebugGraph& graph, uint32_t id) const;

        std::shared_ptr<const RenderCore::RenderGraphDebugFrame> m_Snapshot;
        SlateCore::WidgetGeometry m_WindowGeometry{};
        uint64_t m_FrameIndex = 0;
        size_t m_GraphIndex = 0;
        int m_SelectedPass = -1;
        int m_SelectedResource = -1;
        ENodeType m_SelectedNodeType = ENodeType::Pass;
        EPage m_NextPage = EPage::None;
        bool m_bOpen = false;
        bool m_bFocusOnOpen = false;
        bool m_bVisible = false;
        bool m_bAutoCapture = false;
        bool m_bCaptureRequested = false;
        bool m_bCapturing = false;
        bool m_bLocalGraph = false;
        std::array<char, 128> m_PassFilter{};
        std::array<char, 128> m_ResourceFilter{};
        std::array<char, 128> m_BarrierPassFilter{};
        std::array<char, 128> m_BarrierResourceFilter{};
        int m_QueueFilter = 0;
        int m_ResourceTypeFilter = 0;
        int m_OriginFilter = 0;
        int m_HazardFilter = 0;
        float m_GraphZoom = 1.0f;
        float m_GraphPanX = 20.0f;
        float m_GraphPanY = 20.0f;
        float m_LifetimeZoom = 1.0f;
    };
}
