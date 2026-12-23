#include "EditorGIViewer.h"
#include "GIViewerDebugPanel.h"
#include "GIViewerPreview.h"
#include "imgui.h"
#include <algorithm>

namespace Editor
{
    namespace
    {
        struct ViewerModeOption
        {
            const char* Name;
            ELumenViewerMode Mode;
        };

        constexpr ViewerModeOption Modes[] = {
            {"Scene", ELumenViewerMode::Scene},
            {"Mesh Cards in Scene", ELumenViewerMode::MeshCards},
            {"World Probes / Radiance Atlas", ELumenViewerMode::WorldProbeAtlas},
            {"Voxel Lighting / Axis Slice", ELumenViewerMode::VoxelLightingSlice},
            {"Screen Probes / Placement", ELumenViewerMode::ProbePlacement},
            {"Screen Probes / Ray Directions", ELumenViewerMode::ProbeRayDirections},
            {"Screen Probes / Hit Ratio", ELumenViewerMode::ProbeHitRatio},
            {"Screen Probes / Radiance", ELumenViewerMode::ProbeRadiance},
            {"Screen Probes / Cache Source", ELumenViewerMode::ProbeWorldCacheHits},
            {"Screen Probes / Trace Source", ELumenViewerMode::ProbeTraceSource},
            {"GI / Raw", ELumenViewerMode::ProbeRawDiffuse},
            {"GI / Temporal", ELumenViewerMode::ProbeTemporalDiffuse},
            {"GI / Spatial Filtered", ELumenViewerMode::IndirectDiffuse},
            {"GI / History Validity", ELumenViewerMode::ProbeHistoryValidity},
            {"GI / History Weight", ELumenViewerMode::ProbeHistoryWeight},
            {"GI / Reprojection Error", ELumenViewerMode::ProbeReprojectionError},
            {"GI / History Length", ELumenViewerMode::ProbeHistoryLength},
            {"GI / Luminance Deviation", ELumenViewerMode::ProbeVariance},
            {"GI / Composite", ELumenViewerMode::ProbeComposite},
            {"Reflections / Composite", ELumenViewerMode::ReflectionComposite},
            {"Reflections / Ray Direction", ELumenViewerMode::ReflectionRayDirection},
            {"Reflections / Screen Hit", ELumenViewerMode::ReflectionScreenHit},
            {"Reflections / Geometry Hit", ELumenViewerMode::ReflectionSDFHit},
            {"Reflections / Hit Instance", ELumenViewerMode::ReflectionHitInstance},
            {"Reflections / Source", ELumenViewerMode::ReflectionSource},
            {"Reflections / Roughness", ELumenViewerMode::ReflectionRoughness},
            {"Reflections / Radiance", ELumenViewerMode::ReflectionRadiance},
            {"Reflections / Contribution", ELumenViewerMode::ReflectionContribution}
        };

        const char* GetModeName(ELumenViewerMode mode)
        {
            for (const auto& option : Modes)
            {
                if (option.Mode == mode)
                {
                    return option.Name;
                }
            }
            return "Scene";
        }

        void DrawCardViewSelector(ELumenViewerCardView& view)
        {
            constexpr const char* viewNames[] = {"Base Color", "World Normal", "Coverage", "Roughness", "Metallic",
                "Direct Lighting (Diffuse)", "Indirect / Radiosity", "Direct + Indirect", "Radiosity Delta"};
            int current = static_cast<int>(view);
            ImGui::TextUnformatted("Surface Cache channel");
            ImGui::SetNextItemWidth(-1.0f);
            const int count = static_cast<int>(std::size(viewNames));
            if (ImGui::Combo("##Surface Cache channel", &current, viewNames, count, count))
            {
                view = static_cast<ELumenViewerCardView>(current);
            }
        }
    }

    EditorGIViewer::EditorGIViewer(std::function<GIViewerSource()> getSource)
        : m_GetSource(std::move(getSource)), m_Preview(std::make_unique<GIViewerPreview>())
    {
    }

    EditorGIViewer::~EditorGIViewer() = default;

    void EditorGIViewer::Open()
    {
        m_bOpen = true;
        m_bVisible = true;
    }

    void EditorGIViewer::Reset()
    {
        m_Preview->Reset();
        m_bShowFlow = false;
        m_bOpen = false;
        m_bVisible = false;
        m_bHasScene = false;
        m_SelectionPixel.reset();
        m_Selection.reset();
    }

    bool EditorGIViewer::HitTest(float x, float y) const
    {
        return m_bOpen && m_bVisible && x >= m_PopupGeometry.X && y >= m_PopupGeometry.Y &&
            x < m_PopupGeometry.X + m_PopupGeometry.Width && y < m_PopupGeometry.Y + m_PopupGeometry.Height;
    }

    void EditorGIViewer::Draw()
    {
        if (!m_bOpen)
        {
            return;
        }

        ImGui::SetNextWindowSize({1180, 780}, ImGuiCond_FirstUseEver);
        m_bVisible = ImGui::Begin("Flux GI Viewer", &m_bOpen);
        const auto position = ImGui::GetWindowPos();
        const auto size = ImGui::GetWindowSize();
        m_PopupGeometry = {position.x, position.y, size.x, size.y};
        if (m_bOpen && m_bVisible)
        {
            if (ImGui::RadioButton("Preview", !m_bShowFlow))
            {
                m_bShowFlow = false;
            }
            ImGui::SameLine();
            if (ImGui::RadioButton("GI Flow", m_bShowFlow))
            {
                m_bShowFlow = true;
            }
        }
        if (m_bOpen && m_bVisible && m_bShowFlow)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("Hover for pass details. Click a stage to preview it.");
            if (DrawGIFlow(m_Mode, m_CardView, m_bShowCardData, m_bProbeOverlay))
            {
                m_bShowFlow = false;
                if (m_Mode == ELumenViewerMode::MeshCards)
                {
                    m_bShowCardData = true;
                }
                m_SelectionPixel.reset();
                m_Selection.reset();
                m_NextInspectionTime = 0.0;
            }
        }
        else if (m_bOpen && m_bVisible)
        {
            const auto source = m_GetSource ? m_GetSource() : GIViewerSource{};
            const auto previousMode = m_Mode;
            const auto previousChannel = m_CardView;
            const int previousSlice = m_WorldCache.VoxelSlice;
            const auto drawRadiosityControls = [this](bool bInline)
            {
                ImGui::Checkbox("Pause", &m_Radiosity.bPaused);
                ImGui::SameLine();
                if (ImGui::Button("Step"))
                {
                    m_Radiosity.bPaused = true;
                    m_Radiosity.bStep = true;
                }
                ImGui::SameLine();
                m_Radiosity.bRestart = ImGui::Button("Restart");
                if (bInline)
                {
                    ImGui::SameLine();
                }
                ImGui::Text("Iteration %u / %u", m_Preview->GetRadiosityIteration(), m_Radiosity.IterationLimit);
            };
            ImGui::BeginChild("Flux GI stages", {300, 0}, ImGuiChildFlags_Borders);
            if (ImGui::Selectable("Scene", m_Mode == ELumenViewerMode::Scene))
            {
                m_Mode = ELumenViewerMode::Scene;
            }
            if (ImGui::Selectable("Mesh Cards in Scene", m_Mode == ELumenViewerMode::MeshCards))
            {
                m_Mode = ELumenViewerMode::MeshCards;
            }
            if (m_Mode == ELumenViewerMode::MeshCards)
            {
                ImGui::Checkbox("Show Mesh Card data", &m_bShowCardData);
                ImGui::BeginDisabled(!m_bShowCardData);
                DrawCardViewSelector(m_CardView);
                ImGui::EndDisabled();
                if (m_bShowCardData && m_CardView >= ELumenViewerCardView::DirectLighting)
                {
                    float& exposureEV = m_CardView == ELumenViewerCardView::IndirectLighting
                        ? m_CardIndirectExposureEV : m_CardExposureEV;
                    ImGui::TextUnformatted("Lighting display exposure");
                    ImGui::SetNextItemWidth(-1.0f);
                    ImGui::SliderFloat("##Card lighting exposure", &exposureEV, -8.0f, 12.0f, "%+.1f EV");
                    if (m_CardView >= ELumenViewerCardView::IndirectLighting)
                    {
                        drawRadiosityControls(false);
                    }
                }
            }
            ImGui::SetNextItemWidth(-1.0f);
            const bool bSceneMode = m_Mode == ELumenViewerMode::Scene || m_Mode == ELumenViewerMode::MeshCards;
            if (ImGui::BeginCombo("##GIDebugView", bSceneMode ? "Debug views..." : GetModeName(m_Mode)))
            {
                for (const auto& option : Modes)
                {
                    if (option.Mode != ELumenViewerMode::Scene && option.Mode != ELumenViewerMode::MeshCards &&
                        ImGui::Selectable(option.Name, option.Mode == m_Mode))
                    {
                        m_Mode = option.Mode;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::Separator();
            const auto cardCount = m_Preview->GetSurfaceCardCount();
            const char* captureLabel = cardCount == 0 ? "Build Surface Cache" : "Rebuild Surface Cache";
            if (ImGui::Button(captureLabel, {-1, 0}))
            {
                if (cardCount != 0)
                {
                    m_Preview->ResetCache();
                }
                m_Mode = ELumenViewerMode::MeshCards;
            }
            if (m_Mode == ELumenViewerMode::MeshCards)
            {
                ImGui::Text("Mesh Cards (%u)", m_Preview->GetSurfaceCardCount());
            }
            if (m_Mode != previousMode || m_CardView != previousChannel)
            {
                m_SelectionPixel.reset();
                m_Selection.reset();
                m_NextInspectionTime = 0.0;
            }
            const float exposureEV = m_CardView == ELumenViewerCardView::IndirectLighting
                ? m_CardIndirectExposureEV : m_CardExposureEV;
            const auto& debugInfo = m_Preview->GetDebugInfo();
            ImGui::Separator();
            if (ImGui::CollapsingHeader("Selection Inspector", ImGuiTreeNodeFlags_DefaultOpen))
            {
                if (m_SelectionPixel && ImGui::SmallButton("Clear selection"))
                {
                    m_SelectionPixel.reset();
                    m_Selection.reset();
                }
                if (m_Selection)
                {
                    DrawGIInspection(*m_Selection, debugInfo.RaysPerProbe ? debugInfo.TileSize : 0, true);
                }
                else
                {
                    ImGui::TextDisabled("%s", m_SelectionPixel ? "Waiting for GPU sample..." : "Click the image to pin a sample.");
                }
            }
            DrawGIViewInformation(m_Mode, m_CardView, m_bShowCardData, exposureEV, debugInfo,
                m_Preview->GetSurfaceCardCount(), m_Preview->GetRadiosityIteration(), m_bProbeOverlay);
            ImGui::EndChild();

            ImGui::SameLine();
            ImGui::BeginChild("GI preview", {0, 0}, ImGuiChildFlags_None,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::Text("View: %s", GetModeName(m_Mode));
            const bool bReflections = m_Mode >= ELumenViewerMode::ReflectionComposite &&
                m_Mode <= ELumenViewerMode::ReflectionHitInstance;
            const bool bDenoiserView = m_Mode >= ELumenViewerMode::ProbeHistoryLength &&
                m_Mode <= ELumenViewerMode::ProbeComposite;
            const bool bScreenProbe = bDenoiserView || (m_Mode >= ELumenViewerMode::ProbePlacement &&
                m_Mode <= ELumenViewerMode::IndirectDiffuse) ||
                (m_Mode >= ELumenViewerMode::ProbeWorldCacheHits && m_Mode <= ELumenViewerMode::ProbeReprojectionError) ||
                m_Mode == ELumenViewerMode::ProbeTraceSource;
            const bool bWorldProbeView = m_Mode == ELumenViewerMode::WorldProbeAtlas;
            const bool bVoxelView = m_Mode == ELumenViewerMode::VoxelLightingSlice;
            const bool bInteractive = m_Mode == ELumenViewerMode::Scene || m_Mode == ELumenViewerMode::MeshCards ||
                bScreenProbe || bReflections;
            if (bInteractive)
            {
                if (ImGui::Button("Reset camera"))
                {
                    m_Preview->ResetCamera(source);
                }
                ImGui::SameLine();
                ImGui::TextDisabled("Left / Right drag: orbit | Middle drag: pan | Wheel: zoom");
            }
            if (bDenoiserView || m_Mode == ELumenViewerMode::IndirectDiffuse ||
                (m_Mode >= ELumenViewerMode::ProbeRawDiffuse && m_Mode <= ELumenViewerMode::ProbeReprojectionError))
            {
                ImGui::Checkbox("Variance-guided filter", &m_Denoiser.bUseVariance);
                if (m_Denoiser.bUseVariance)
                {
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::SliderInt("Spatial passes", &m_Denoiser.SpatialIterations, 1, 4);
                }
            }
            if (m_Mode == ELumenViewerMode::ProbePlacement)
            {
                ImGui::Checkbox("Overlay on scene", &m_bProbeOverlay);
                if (m_bProbeOverlay)
                {
                    ImGui::SameLine();
                    ImGui::Checkbox("Encode normal at sample", &m_bProbeOverlayNormal);
                }
            }
            if (bReflections || bScreenProbe)
            {
                const auto tracing = m_Preview->GetRayTracingInfo();
                ImGui::BeginDisabled(!tracing.bSupported);
                ImGui::Checkbox("Vulkan hardware tracing", &m_bUseHardwareTracing);
                ImGui::EndDisabled();
                if (m_bUseHardwareTracing && tracing.bActive)
                {
                    ImGui::Text("Hardware  |  BLAS %u  |  TLAS instances %u  |  Revision %llu", tracing.BLASCount,
                        tracing.InstanceCount, static_cast<unsigned long long>(tracing.TLASRevision));
                }
                else
                {
                    const char* label = !tracing.bSupported ? "SDF tracing (hardware unavailable)" :
                        m_bUseHardwareTracing ? "SDF tracing (hardware scene unavailable)" : "SDF tracing";
                    ImGui::TextDisabled("%s", label);
                }
            }
            if (bScreenProbe || bReflections || bWorldProbeView || bVoxelView)
            {
                ImGui::Checkbox(bReflections ? "Use radiosity in reflections" : "Use radiosity in probes", &m_Radiosity.bEnabled);
                ImGui::SameLine();
                drawRadiosityControls(true);
            }
            if (bScreenProbe || bWorldProbeView || bVoxelView || bReflections)
            {
                if (bScreenProbe || bReflections)
                {
                    ImGui::Checkbox("Use world cache", &m_WorldCache.bEnabled);
                    ImGui::SameLine();
                }
                ImGui::SetNextItemWidth(140.0f);
                ImGui::SliderInt("World probes per frame", &m_WorldCache.UpdateBudget, 0, 128);
                if (bScreenProbe)
                {
                    ImGui::BeginDisabled(!m_WorldCache.bEnabled);
                    ImGui::Checkbox("Use voxel lighting", &m_WorldCache.bVoxelEnabled);
                    ImGui::EndDisabled();
                }
                if (bVoxelView)
                {
                    ImGui::SetNextItemWidth(140.0f);
                    const int gridSize = static_cast<int>(debugInfo.SourceSize.X);
                    ImGui::BeginDisabled(gridSize == 0);
                    ImGui::SliderInt("Y slice", &m_WorldCache.VoxelSlice, 0, std::max(0, gridSize - 1));
                    ImGui::EndDisabled();
                }
            }
            const auto available = ImGui::GetContentRegionAvail();
            float aspect = 16.0f / 9.0f;
            if (source.View && source.View->Viewport.Height > 0)
            {
                aspect = static_cast<float>(source.View->Viewport.Width) / static_cast<float>(source.View->Viewport.Height);
            }
            float imageHeight = std::max(1.0f, available.y - 28.0f);
            float imageWidth = std::max(1.0f, available.x);
            if (!bInteractive)
            {
                imageWidth = std::min(imageWidth, imageHeight * aspect);
                imageHeight = imageWidth / std::max(0.01f, aspect);
            }
            // The per-pixel reflection query buffers are bounded independently of the UI layout.
            const float previewScale = bReflections ? std::min({1.0f, 1920.0f / std::max(1.0f, imageWidth),
                1080.0f / std::max(1.0f, imageHeight)}) : 1.0f;
            m_PreviewSize = {std::max(1, static_cast<int>(imageWidth * previewScale)),
                std::max(1, static_cast<int>(imageHeight * previewScale))};
            m_bHasScene = false;
            if (source.Scene && source.View)
            {
                const ImVec2 imageSize{bReflections ? std::max(1.0f, imageWidth) : static_cast<float>(m_PreviewSize.X),
                    bReflections ? std::max(1.0f, imageHeight) : static_cast<float>(m_PreviewSize.Y)};
                ImGui::InvisibleButton("##GI scene input", imageSize, ImGuiButtonFlags_MouseButtonLeft |
                    ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
                if (bInteractive)
                {
                    m_Preview->UpdateCamera(source);
                }
                const auto imageMin = ImGui::GetItemRectMin();
                const auto imageMax = ImGui::GetItemRectMax();
                const Core::UInt2 renderSize{uint32_t(m_PreviewSize.X), uint32_t(m_PreviewSize.Y)};
                if ((m_Selection && m_Selection->RenderSize != renderSize) || previousSlice != m_WorldCache.VoxelSlice ||
                    (m_SelectionPixel && (m_SelectionPixel->X >= renderSize.X || m_SelectionPixel->Y >= renderSize.Y)))
                {
                    m_SelectionPixel.reset();
                    m_Selection.reset();
                }
                const auto mouse = ImGui::GetMousePos();
                const bool bHovered = ImGui::IsItemHovered();
                const Core::UInt2 hoverPixel{
                    static_cast<uint32_t>(std::clamp((mouse.x - imageMin.x) / imageSize.x, 0.0f, 1.0f) * float(renderSize.X)),
                    static_cast<uint32_t>(std::clamp((mouse.y - imageMin.y) / imageSize.y, 0.0f, 1.0f) * float(renderSize.Y))};
                const Core::UInt2 pixel{std::min(hoverPixel.X, renderSize.X - 1u), std::min(hoverPixel.Y, renderSize.Y - 1u)};
                const auto drag = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
                const auto click = ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left];
                const float clickDistance = (click.x - mouse.x) * (click.x - mouse.x) + (click.y - mouse.y) * (click.y - mouse.y);
                const float threshold = ImGui::GetIO().MouseDragThreshold;
                if (bHovered && ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                    drag.x == 0 && drag.y == 0 && clickDistance <= threshold * threshold)
                {
                    m_SelectionPixel = pixel;
                    m_Selection.reset();
                    m_NextInspectionTime = 0.0;
                }
                std::optional<Core::UInt2> inspect;
                if (ImGui::GetTime() >= m_NextInspectionTime && ((m_SelectionPixel && !m_Selection) ||
                    (bHovered && !ImGui::IsItemActive())))
                {
                    inspect = m_SelectionPixel && !m_Selection ? m_SelectionPixel : std::optional<Core::UInt2>(pixel);
                    m_NextInspectionTime = ImGui::GetTime() + 0.15;
                }
                m_bHasScene = m_Preview->Render(source, m_PreviewSize, m_Mode, m_bShowCardData, m_CardView,
                    exposureEV, m_Radiosity, m_WorldCache, m_bUseHardwareTracing, m_Denoiser, inspect, m_bProbeOverlay, m_bProbeOverlayNormal);
                if (auto* texture = m_Preview->GetTexture())
                {
                    const auto textureId = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(texture));
                    ImGui::GetWindowDrawList()->AddImage(textureId, imageMin, imageMax);
                }
                const auto* sample = m_Preview->GetDebugSample();
                if (!sample || !m_bHasScene || sample->Mode != m_Mode || sample->RenderSize != renderSize ||
                    (m_Mode == ELumenViewerMode::MeshCards && sample->CardView != m_CardView) ||
                    (bVoxelView && sample->Details[2].W != float(m_Preview->GetDebugInfo().Slice)))
                {
                    sample = nullptr;
                }
                if (m_SelectionPixel && !m_Selection && sample && sample->Pixel == *m_SelectionPixel)
                {
                    m_Selection = *sample;
                }
                const uint32_t tileSize = m_Preview->GetDebugInfo().RaysPerProbe ? m_Preview->GetDebugInfo().TileSize : 0u;
                if (m_SelectionPixel)
                {
                    const float x = imageMin.x + (float(m_SelectionPixel->X) + 0.5f) * imageSize.x / float(renderSize.X);
                    const float y = imageMin.y + (float(m_SelectionPixel->Y) + 0.5f) * imageSize.y / float(renderSize.Y);
                    ImGui::GetWindowDrawList()->AddCircle({x, y}, 5.0f, IM_COL32(255, 214, 64, 255), 0, 2.0f);
                }
                if (bHovered && !ImGui::IsItemActive() && m_bHasScene && ImGui::BeginTooltip())
                {
                    ImGui::Text("Mouse / image: %.0f, %.0f", mouse.x - imageMin.x, mouse.y - imageMin.y);
                    if (sample && sample->Pixel == pixel)
                    {
                        DrawGIInspection(*sample, tileSize, false);
                    }
                    else
                    {
                        ImGui::Text("Render pixel (%u, %u)", pixel.X, pixel.Y);
                        ImGui::TextDisabled("Waiting for GPU sample...");
                    }
                    ImGui::EndTooltip();
                }
            }
            m_Radiosity.bStep = false;
            m_Radiosity.bRestart = false;
            if (!m_bHasScene)
            {
                ImGui::TextDisabled("Add a static mesh to the scene to build the Surface Cache and run Screen Probe Gather.");
            }
            ImGui::EndChild();
        }
        ImGui::End();
        if (!m_bOpen)
        {
            Reset();
        }
    }
}
