#include "EditorGIViewer.h"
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
            Renderer::ELumenViewerMode Mode;
        };

        constexpr ViewerModeOption Modes[] = {
            {"Scene", Renderer::ELumenViewerMode::Scene},
            {"Mesh Cards in Scene", Renderer::ELumenViewerMode::MeshCards},
            {"World Probes / Radiance Atlas", Renderer::ELumenViewerMode::WorldProbeAtlas},
            {"Voxel Lighting / Axis Slice", Renderer::ELumenViewerMode::VoxelLightingSlice},
            {"Screen Probes / Placement", Renderer::ELumenViewerMode::ProbePlacement},
            {"Screen Probes / Ray Directions", Renderer::ELumenViewerMode::ProbeRayDirections},
            {"Screen Probes / Hit Ratio", Renderer::ELumenViewerMode::ProbeHitRatio},
            {"Screen Probes / Radiance", Renderer::ELumenViewerMode::ProbeRadiance},
            {"Screen Probes / Cache Source", Renderer::ELumenViewerMode::ProbeWorldCacheHits},
            {"Screen Probes / Trace Source", Renderer::ELumenViewerMode::ProbeTraceSource},
            {"GI / Raw", Renderer::ELumenViewerMode::ProbeRawDiffuse},
            {"GI / Temporal", Renderer::ELumenViewerMode::ProbeTemporalDiffuse},
            {"GI / Spatial Filtered", Renderer::ELumenViewerMode::IndirectDiffuse},
            {"GI / History Validity", Renderer::ELumenViewerMode::ProbeHistoryValidity},
            {"GI / History Weight", Renderer::ELumenViewerMode::ProbeHistoryWeight},
            {"GI / Reprojection Error", Renderer::ELumenViewerMode::ProbeReprojectionError},
            {"GI / History Length", Renderer::ELumenViewerMode::ProbeHistoryLength},
            {"GI / Luminance Deviation", Renderer::ELumenViewerMode::ProbeVariance},
            {"GI / Composite", Renderer::ELumenViewerMode::ProbeComposite},
            {"Reflections / Composite", Renderer::ELumenViewerMode::ReflectionComposite},
            {"Reflections / Ray Direction", Renderer::ELumenViewerMode::ReflectionRayDirection},
            {"Reflections / Screen Hit", Renderer::ELumenViewerMode::ReflectionScreenHit},
            {"Reflections / Geometry Hit", Renderer::ELumenViewerMode::ReflectionSDFHit},
            {"Reflections / Hit Instance", Renderer::ELumenViewerMode::ReflectionHitInstance},
            {"Reflections / Source", Renderer::ELumenViewerMode::ReflectionSource},
            {"Reflections / Roughness", Renderer::ELumenViewerMode::ReflectionRoughness},
            {"Reflections / Radiance", Renderer::ELumenViewerMode::ReflectionRadiance},
            {"Reflections / Contribution", Renderer::ELumenViewerMode::ReflectionContribution}
        };

        const char* GetModeName(Renderer::ELumenViewerMode mode)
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

        const char* GetModeDescription(Renderer::ELumenViewerMode mode)
        {
            switch (mode)
            {
            case Renderer::ELumenViewerMode::Scene:
                return "Scene lighting preview.";
            case Renderer::ELumenViewerMode::MeshCards:
                return "Surface Cache data is drawn on the Cards in the scene.";
            case Renderer::ELumenViewerMode::WorldProbeAtlas:
                return "Fine and coarse grids, six XZ slices per grid. Yellow borders are updated probes, dim borders are pending. Pink texels are invalid.";
            case Renderer::ELumenViewerMode::VoxelLightingSlice:
                return "XZ slice. Columns X, Y, Z. Positive axes above negative axes. Yellow borders mark updates; pink marks rejected lobes.";
            case Renderer::ELumenViewerMode::ProbePlacement:
                return "Screen-space probe placement, surface normals, and tile boundaries.";
            case Renderer::ELumenViewerMode::ProbeRayDirections:
                return "Cosine-weighted hemisphere ray directions for each screen-space probe.";
            case Renderer::ELumenViewerMode::ProbeHitRatio:
                return "Fraction of probe rays with a valid Surface Cache lighting result.";
            case Renderer::ELumenViewerMode::ProbeRadiance:
                return "Average incoming radiance gathered by each screen-space probe.";
            case Renderer::ELumenViewerMode::IndirectDiffuse:
                return "Indirect diffuse after temporal accumulation and edge-aware spatial filtering.";
            case Renderer::ELumenViewerMode::ProbeWorldCacheHits:
                return "Gold: voxel lighting. Cyan: fine world probes. Violet: coarse world probes. Gray: geometry trace or environment.";
            case Renderer::ELumenViewerMode::ProbeTraceSource:
                return "Per-tile geometry hits. Yellow: SDF. Cyan: hardware with a Card. Magenta: hardware without a Card.";
            case Renderer::ELumenViewerMode::ProbeRawDiffuse:
                return "Current indirect diffuse after probe reconstruction, before temporal accumulation.";
            case Renderer::ELumenViewerMode::ProbeTemporalDiffuse:
                return "Indirect diffuse after reprojecting and blending compatible history.";
            case Renderer::ELumenViewerMode::ProbeHistoryValidity:
                return "Green identifies a valid previous surface. Red identifies rejected or reset history.";
            case Renderer::ELumenViewerMode::ProbeHistoryWeight:
                return "Brightness is the fraction of the current result taken from history.";
            case Renderer::ELumenViewerMode::ProbeReprojectionError:
                return "Red shows geometric disagreement, green shows agreement, and blue shows screen motion.";
            case Renderer::ELumenViewerMode::ReflectionComposite:
                return "Deferred direct lighting and diffuse IBL with the resolved specular term.";
            case Renderer::ELumenViewerMode::ReflectionRayDirection:
                return "World-space ray direction mapped from [-1, 1] to RGB.";
            case Renderer::ELumenViewerMode::ReflectionScreenHit:
                return "Screen hit UV in red and green, confidence in blue.";
            case Renderer::ELumenViewerMode::ReflectionSDFHit:
                return "Geometry trace source colored by distance. Cyan and magenta indicate hardware hits.";
            case Renderer::ELumenViewerMode::ReflectionHitInstance:
                return "Each traced scene instance has a stable color. Misses are black.";
            case Renderer::ELumenViewerMode::ReflectionSource:
                return "Green: screen. Cyan: shaded hardware. Magenta: unshaded hardware. Yellow/orange: SDF. Purple: world probe. Blue: environment.";
            case Renderer::ELumenViewerMode::ReflectionRoughness:
                return "Receiver roughness from GBuffer B.";
            case Renderer::ELumenViewerMode::ReflectionRadiance:
                return "Incoming specular radiance before the receiver's Fresnel and BRDF.";
            case Renderer::ELumenViewerMode::ReflectionContribution:
                return "Reflected specular light after applying the receiver's Fresnel and BRDF.";
            }
            return "";
        }

        void DrawCardViewSelector(Renderer::ELumenViewerCardView& view)
        {
            constexpr const char* viewNames[] = {"Base Color", "World Normal", "Coverage", "Roughness", "Metallic",
                "Direct Lighting (Diffuse)", "Indirect / Radiosity", "Direct + Indirect", "Radiosity Delta"};
            int current = static_cast<int>(view);
            ImGui::TextUnformatted("Surface Cache channel");
            ImGui::SetNextItemWidth(-1.0f);
            const int count = static_cast<int>(std::size(viewNames));
            if (ImGui::Combo("##Surface Cache channel", &current, viewNames, count, count))
            {
                view = static_cast<Renderer::ELumenViewerCardView>(current);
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
        m_bOpen = false;
        m_bVisible = false;
        m_bHasScene = false;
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
        m_bVisible = ImGui::Begin("Lumen GI Viewer", &m_bOpen);
        const auto position = ImGui::GetWindowPos();
        const auto size = ImGui::GetWindowSize();
        m_PopupGeometry = {position.x, position.y, size.x, size.y};
        if (m_bOpen && m_bVisible)
        {
            const auto source = m_GetSource ? m_GetSource() : GIViewerSource{};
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
            ImGui::BeginChild("Lumen GI stages", {255, 0}, ImGuiChildFlags_Borders);
            if (ImGui::Selectable("Scene", m_Mode == Renderer::ELumenViewerMode::Scene))
            {
                m_Mode = Renderer::ELumenViewerMode::Scene;
            }
            if (ImGui::Selectable("Mesh Cards in Scene", m_Mode == Renderer::ELumenViewerMode::MeshCards))
            {
                m_Mode = Renderer::ELumenViewerMode::MeshCards;
            }
            if (m_Mode == Renderer::ELumenViewerMode::MeshCards)
            {
                ImGui::Checkbox("Show Mesh Card data", &m_bShowCardData);
                ImGui::BeginDisabled(!m_bShowCardData);
                DrawCardViewSelector(m_CardView);
                ImGui::EndDisabled();
                if (m_bShowCardData && m_CardView >= Renderer::ELumenViewerCardView::DirectLighting)
                {
                    float& exposureEV = m_CardView == Renderer::ELumenViewerCardView::IndirectLighting
                        ? m_CardIndirectExposureEV : m_CardExposureEV;
                    ImGui::TextUnformatted("Lighting display exposure");
                    ImGui::SetNextItemWidth(-1.0f);
                    ImGui::SliderFloat("##Card lighting exposure", &exposureEV, -8.0f, 12.0f, "%+.1f EV");
                    if (m_CardView >= Renderer::ELumenViewerCardView::IndirectLighting)
                    {
                        drawRadiosityControls(false);
                    }
                }
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##GIDebugView", "Debug views..."))
            {
                for (const auto& option : Modes)
                {
                    if (option.Mode != Renderer::ELumenViewerMode::Scene && option.Mode != Renderer::ELumenViewerMode::MeshCards &&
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
                m_Mode = Renderer::ELumenViewerMode::MeshCards;
            }
            if (m_Mode == Renderer::ELumenViewerMode::MeshCards)
            {
                ImGui::Text("Mesh Cards (%u)", m_Preview->GetSurfaceCardCount());
            }
            ImGui::EndChild();

            ImGui::SameLine();
            ImGui::BeginChild("GI preview", {0, 0}, ImGuiChildFlags_None,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::Text("View: %s", GetModeName(m_Mode));
            ImGui::TextWrapped("%s", GetModeDescription(m_Mode));
            const bool bReflections = m_Mode >= Renderer::ELumenViewerMode::ReflectionComposite &&
                m_Mode <= Renderer::ELumenViewerMode::ReflectionHitInstance;
            const bool bDenoiserView = m_Mode >= Renderer::ELumenViewerMode::ProbeHistoryLength &&
                m_Mode <= Renderer::ELumenViewerMode::ProbeComposite;
            const bool bScreenProbe = bDenoiserView || (m_Mode >= Renderer::ELumenViewerMode::ProbePlacement &&
                m_Mode <= Renderer::ELumenViewerMode::IndirectDiffuse) ||
                (m_Mode >= Renderer::ELumenViewerMode::ProbeWorldCacheHits && m_Mode <= Renderer::ELumenViewerMode::ProbeReprojectionError) ||
                m_Mode == Renderer::ELumenViewerMode::ProbeTraceSource;
            const bool bWorldProbeView = m_Mode == Renderer::ELumenViewerMode::WorldProbeAtlas;
            const bool bVoxelView = m_Mode == Renderer::ELumenViewerMode::VoxelLightingSlice;
            const bool bInteractive = m_Mode == Renderer::ELumenViewerMode::Scene || m_Mode == Renderer::ELumenViewerMode::MeshCards ||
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
            if (bDenoiserView || m_Mode == Renderer::ELumenViewerMode::IndirectDiffuse ||
                (m_Mode >= Renderer::ELumenViewerMode::ProbeRawDiffuse && m_Mode <= Renderer::ELumenViewerMode::ProbeReprojectionError))
            {
                ImGui::Checkbox("Variance-guided filter", &m_Denoiser.bUseVariance);
                if (m_Denoiser.bUseVariance)
                {
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(120.0f);
                    ImGui::SliderInt("Spatial passes", &m_Denoiser.SpatialIterations, 1, 4);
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
                    ImGui::SliderInt("Y slice", &m_WorldCache.VoxelSlice, 0, 5);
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
                if (bInteractive)
                {
                    ImGui::InvisibleButton("##GI scene input", imageSize, ImGuiButtonFlags_MouseButtonLeft |
                        ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
                    m_Preview->UpdateCamera(source);
                }
                else
                {
                    ImGui::Dummy(imageSize);
                }
                const auto imageMin = ImGui::GetItemRectMin();
                const auto imageMax = ImGui::GetItemRectMax();
                const float exposureEV = m_CardView == Renderer::ELumenViewerCardView::IndirectLighting
                    ? m_CardIndirectExposureEV : m_CardExposureEV;
                m_bHasScene = m_Preview->Render(source, m_PreviewSize, m_Mode, m_bShowCardData, m_CardView,
                    exposureEV, m_Radiosity, m_WorldCache, m_bUseHardwareTracing, m_Denoiser);
                if (auto* texture = m_Preview->GetTexture())
                {
                    const auto textureId = static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(texture));
                    ImGui::GetWindowDrawList()->AddImage(textureId, imageMin, imageMax);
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
            m_Preview->Reset();
        }
    }
}
