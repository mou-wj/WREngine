#include "GIViewerDebugPanel.h"

#include "imgui.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace Editor
{
    namespace
    {
        using Mode = ELumenViewerMode;
        using Channel = ELumenViewerCardView;

        struct ViewDescription
        {
            const char* Pass;
            const char* Description;
        };

        ViewDescription GetViewDescription(Mode mode, Channel channel, bool bPlacementOverlay)
        {
            switch (mode)
            {
            case Mode::Scene: return {"Deferred preview", "Each texel is a rendered scene pixel. Use it as a reference for the spatial debug views."};
            case Mode::MeshCards:
                if (channel == Channel::DirectLighting)
                {
                    return {"SurfaceCacheDirectLighting / LumenViewer.MeshCards", "A Card displays its captured texels. They store outgoing diffuse light from scene lights and shadows. Valid black means no light contribution."};
                }
                if (channel >= Channel::IndirectLighting)
                {
                    return {"SurfaceCacheRadiosity.Integrate / LumenViewer.MeshCards", "A coarse radiosity texel covers multiple capture texels. Compare the accumulated diffuse bounce, its sum with direct light, or the change between iterations."};
                }
                return {"SurfaceCacheCapture / LumenViewer.MeshCards", "Each facing rectangle is one orthographic capture for an instance. Interior texels contain captured material and depth-derived coverage. Use Coverage to locate atlas gaps."};
            case Mode::ProbePlacement: return {
                bPlacementOverlay ? "ScreenProbePlacementAndRayGeneration / LumenViewer.ProbeOverlay" : "ScreenProbePlacementAndRayGeneration / GIViewer.ProbeDebug",
                "One tile owns one screen probe. The sample is at floor(TileSize/2) from the tile origin, clamped to the image edge. Clear depth and unlit materials give invalid probes."};
            case Mode::ProbeRayDirections: return {"ScreenProbePlacementAndRayGeneration / LumenViewer.ProbeOverlay", "A center marker shows only ray 0. Rays use a cosine-weighted hemisphere around the world normal with hashed azimuth and sample-phase rotation. Screen probes store indexed rays without octahedral resampling."};
            case Mode::ProbeHitRatio: return {"ScreenProbeRadianceGather / LumenViewer.ProbeOverlay", "A center marker shows geometry-hit rays divided by all rays of a valid probe. SDF or hardware intersections count even if shading failed. Environment and cache-only results are misses."};
            case Mode::ProbeRadiance: return {"ScreenProbeRadianceGather / LumenViewer.ProbeOverlay", "A center marker shows mean raw incoming RGB over all rays, counting rejected rays as zero. Pin a tile to inspect every sampled direction before reconstruction, material response or filtering."};
            case Mode::ProbeWorldCacheHits: return {"ScreenProbeRadianceGather / GIViewer.ProbeDebug", "Each tile averages the source colors across all its rays. This is where lighting came from. Pin a tile for exact counts and individual samples."};
            case Mode::ProbeTraceSource: return {"GI trace / GIViewer.ProbeDebug", "Each tile averages geometry-hit colors over all its rays, including misses in the denominator. Hardware with a Card means geometric mapping succeeded. Cache-only and miss rays contribute black."};
            case Mode::ProbeRawDiffuse: return {"ScreenProbeIntegration / GIViewer.Filter (Raw)", "Each pixel reconstructs incoming light from geometrically compatible probes and applies receiver diffuse reflectance and AO. Temporal accumulation is excluded from this output."};
            case Mode::ProbeTemporalDiffuse: return {"GIViewer.Filter", "Each pixel reprojects the previous frame, rejects incompatible geometry, clamps accepted radiance and blends it with current diffuse GI."};
            case Mode::IndirectDiffuse: return {"ScreenProbeSpatial", "Each pixel filters accumulated diffuse GI using position, normal, material color and luminance. Variance guidance can use multiple passes at increasing step sizes."};
            case Mode::ProbeHistoryValidity: return {"GIViewer.Filter", "Each pixel shows whether previous-frame lighting was accepted for the current surface. Background and unlit pixels are black."};
            case Mode::ProbeHistoryWeight: return {"GIViewer.Filter", "Each pixel stores the fraction of its accumulated GI taken from history. Inspect after a camera or lighting change to see how quickly history is rejected."};
            case Mode::ProbeReprojectionError: return {"GIViewer.Filter", "Red is the smallest plane mismatch in acceptance-threshold units, green is one minus that error, and blue is four times screen motion normalized by viewport size."};
            case Mode::ProbeHistoryLength: return {"GIViewer.Filter", "Each pixel shows the effective accumulated sample count, divided by 12. Rejected history restarts from the current sample."};
            case Mode::ProbeVariance: return {"GIViewer.Filter (variance guidance)", "Each pixel shows the square root of luminance variance blended from local and temporal moments. Diagnose residual sampling noise before spatial filtering."};
            case Mode::ProbeComposite: return {"ScreenProbeSpatial (composite)", "Each pixel combines the scene lighting base with filtered indirect diffuse and shows the result in the preview. Swap to Raw or Spatial Filtered to isolate GI."};
            case Mode::WorldProbeAtlas: return {"WorldRadianceStore / WorldRadianceDebug", "Fine and coarse world grids appear side by side. Each level has its XZ slices arranged in three columns. Every probe contains an octahedral directional atlas and a border showing cache age."};
            case Mode::VoxelLightingSlice: return {"VoxelLightingInject / VoxelLightingDebug", "One square is one world voxel at the selected Y slice. Six panels show the re-sampled axis lobes: X, Y, Z columns with positive above negative. Trilinear query filtering is excluded from this display."};
            case Mode::ReflectionComposite: return {"ReflectionScreenTrace / ReflectionResolve", "Each pixel adds resolved specular to direct lighting and diffuse IBL. Use Contribution to view only the reflected term."};
            case Mode::ReflectionRayDirection: return {"ReflectionScreenTrace / GIViewer.Reflection", "Each pixel shows the generated world-space ray direction when a ray was launched. Roughness widens the sampled lobe. Black means no ray."};
            case Mode::ReflectionScreenHit: return {"ReflectionScreenTrace / GIViewer.Reflection", "For each receiver pixel, R and G encode hit UV multiplied by confidence, B is confidence. Black means the screen march found no acceptable hit."};
            case Mode::ReflectionSDFHit: return {"GI trace / GIViewer.Reflection", "Each receiver pixel shows a valid positive-distance geometry intersection. For SDF, G distinguishes usable shading and B shows distance / 50. Hardware multiplies the resolve source color by 0.5 + 0.5 * distance / 50."};
            case Mode::ReflectionHitInstance: return {"GI trace / GIViewer.Reflection", "Each hit pixel gets a stable hash color derived from its instance ID. Use it to check which mesh was intersected. Misses are black."};
            case Mode::ReflectionSource: return {"GIViewer.Reflection", "Each pixel shows the source selected for reflected light. An accepted screen hit blends its source color in proportion to confidence. Very rough materials can blend incoming light toward IBL after source selection."};
            case Mode::ReflectionRoughness: return {"GBuffer B / GIViewer.Reflection", "Each eligible receiver pixel shows its PBR roughness in grayscale. Unsupported shading models and background give black."};
            case Mode::ReflectionRadiance: return {"GIViewer.Reflection", "Each pixel stores incoming specular radiance after resolving screen, geometry, world cache or environment. Receiver Fresnel and BRDF are applied in Contribution."};
            case Mode::ReflectionContribution: return {"GIViewer.Reflection", "Each pixel stores reflected specular after the receiver Fresnel and BRDF weight. Deferred scene lighting is excluded from this view."};
            }
            return {};
        }

        void Swatch(const char* label, float r, float g, float b)
        {
            ImGui::PushID(label);
            ImGui::ColorButton("##key", {r, g, b, 1}, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, {15, 12});
            ImGui::PopID();
            ImGui::SameLine();
            ImGui::TextWrapped("%s", label);
        }

        void Gradient(const char* low, const char* high, ImU32 start = IM_COL32_BLACK, ImU32 end = IM_COL32_WHITE)
        {
            const auto top = ImGui::GetCursorScreenPos();
            const float startX = ImGui::GetCursorPosX();
            const float width = ImGui::GetContentRegionAvail().x;
            ImGui::Dummy({width, 12});
            ImGui::GetWindowDrawList()->AddRectFilledMultiColor(top, {top.x + width, top.y + 12}, start, end, end, start);
            ImGui::Text("%s", low);
            ImGui::SameLine(startX + std::max(0.0f, width - ImGui::CalcTextSize(high).x));
            ImGui::Text("%s", high);
        }

        constexpr const char* CacheLabels[] = {"No lighting result", "Surface Cache lighting", "Fine world probe", "Coarse world probe", "Voxel lighting", "Sky / environment"};
        constexpr ImVec4 CacheColors[] = {{0, 0, 0, 1}, {0.18f, 0.81f, 0.37f, 1}, {0.08f, 0.74f, 0.98f, 1},
            {0.72f, 0.32f, 1, 1}, {0.95f, 0.63f, 0.10f, 1}, {0.30f, 0.42f, 0.63f, 1}};
        constexpr const char* TraceLabels[] = {"No geometry hit", "SDF hit", "Hardware hit with Card", "Hardware hit without Card"};
        constexpr ImVec4 TraceColors[] = {{0, 0, 0, 1}, {1, 0.67f, 0.08f, 1}, {0, 0.9f, 0.95f, 1}, {0.9f, 0.15f, 0.75f, 1}};
        constexpr const char* Axes[] = {"+X", "-X", "+Y", "-Y", "+Z", "-Z"};

        uint32_t CacheSource(uint32_t status)
        {
            const uint32_t level = (status >> 1) & 3u;
            return (status & 1u) == 0 ? 0u : level != 0 ? level + 1u : (status & 8u) != 0 ? 1u : 5u;
        }

        uint32_t TraceSource(uint32_t status)
        {
            const auto flags = status >> 3;
            return (flags & 1u) == 0 ? 0u : (flags & 8u) == 0 ? 1u : (flags & 2u) != 0 ? 2u : 3u;
        }

        void DrawLegend(Mode mode, Channel channel, bool bShowCardData, float exposure, bool bPlacementOverlay)
        {
            switch (mode)
            {
            case Mode::MeshCards:
                Swatch("X Card outline", 0.95f, 0.23f, 0.22f);
                Swatch("Y Card outline", 0.23f, 0.58f, 1);
                Swatch("Z Card outline", 0.23f, 0.86f, 0.42f);
                if (!bShowCardData)
                {
                    break;
                }
                if (channel == Channel::Coverage)
                {
                    Swatch("Captured surface", 0.22f, 0.8f, 0.43f);
                    Swatch("No captured surface", 0.11f, 0.12f, 0.14f);
                }
                else if (channel == Channel::WorldNormal)
                {
                    ImGui::TextWrapped("World XYZ in RGB: 0.5 * N + 0.5. Empty texels show the scene behind the Card.");
                    Gradient("-1 / axis", "+1 / axis");
                }
                else if (channel >= Channel::DirectLighting)
                {
                    const float scale = std::exp2(exposure) * (channel == Channel::IterationDelta ? 32.0f : 1.0f);
                    ImGui::TextWrapped("Linear RGB before display. Exposure %+.1f EV. Per channel: x = L * %.3g, color = x / (1 + x).", exposure, scale);
                    Gradient("0 L", ">> 1 L");
                    ImGui::Text("%.3g L = 50%%", 1.0f / scale);
                }
                else
                {
                    ImGui::TextWrapped("Linear material values. Empty texels show the scene behind the Card.");
                    Gradient("0", "1");
                }
                break;
            case Mode::ProbePlacement:
                if (bPlacementOverlay)
                {
                    Swatch("Valid sample", 0.10f, 0.9f, 0.3f);
                    Swatch("Invalid sample", 0.9f, 0.16f, 0.2f);
                    Swatch("Tile boundary", 0.75f, 0.8f, 0.9f);
                    ImGui::TextWrapped("Optional axis colors at the sample encode the world normal as 0.5 * N + 0.5.");
                }
                else
                {
                    Swatch("Invalid or background tile", 0.35f, 0.05f, 0.05f);
                    ImGui::TextWrapped("Tile interior RGB = 0.5 * world XYZ normal + 0.5. Edges are 35%% of the same color.");
                    Gradient("-1 / axis", "+1 / axis");
                }
                break;
            case Mode::ProbeRayDirections:
            case Mode::ReflectionRayDirection:
                ImGui::TextWrapped("R, G, B map to world X, Y, Z: 0.5 * direction + 0.5.");
                Gradient("-1 / axis", "+1 / axis");
                if (mode == Mode::ProbeRayDirections)
                {
                    Swatch("Invalid probe center", 0.12f, 0.02f, 0.06f);
                    ImGui::TextWrapped("Outside the center markers: reconstructed diffuse GI.");
                }
                break;
            case Mode::ProbeHitRatio:
                Gradient("0% hits", "100% hits", IM_COL32(255, 0, 0, 255), IM_COL32(0, 255, 0, 255));
                Swatch("Invalid probe center (excluded)", 0.12f, 0.02f, 0.06f);
                ImGui::TextWrapped("Outside the center markers: reconstructed diffuse GI.");
                break;
            case Mode::ProbeWorldCacheHits:
            case Mode::ProbeTraceSource:
                if (mode == Mode::ProbeWorldCacheHits)
                {
                    for (size_t i = 0; i < std::size(CacheLabels); ++i)
                    {
                        Swatch(CacheLabels[i], CacheColors[i].x, CacheColors[i].y, CacheColors[i].z);
                    }
                }
                else
                {
                    for (size_t i = 0; i < std::size(TraceLabels); ++i)
                    {
                        Swatch(TraceLabels[i], TraceColors[i].x, TraceColors[i].y, TraceColors[i].z);
                    }
                }
                Swatch("Invalid probe", 0.12f, 0.02f, 0.06f);
                break;
            case Mode::WorldProbeAtlas:
                Swatch("Fine level border", 0.1f, 0.7f, 0.95f);
                Swatch("Coarse level border", 0.7f, 0.4f, 1);
                Swatch("Updated this frame", 1, 0.75f, 0.12f);
                Swatch("Invalid direction", 0.2f, 0.04f, 0.13f);
                Swatch("Uninitialized interior", 0.05f, 0.05f, 0.05f);
                ImGui::TextWrapped("Level borders dim with update age.");
                Gradient("0 L", ">> 1 L");
                ImGui::TextWrapped("RGB = L/(1+L); 1 L gives 50%%.");
                break;
            case Mode::VoxelLightingSlice:
                Swatch("Updated this frame", 1, 0.72f, 0.15f);
                Swatch("Invalid lobe", 0.14f, 0.04f, 0.10f);
                Swatch("Uninitialized voxel", 0.035f, 0.035f, 0.035f);
                Gradient("0 L", ">> 1 L");
                ImGui::TextWrapped("RGB = L/(1+L); 1 L gives 50%%.");
                break;
            case Mode::ProbeHistoryValidity:
                Swatch("Accepted history", 0.05f, 0.85f, 0.20f);
                Swatch("Rejected or reset", 0.8f, 0.08f, 0.06f);
                Swatch("No lit receiver", 0, 0, 0);
                break;
            case Mode::ProbeHistoryWeight: Gradient("0% history", "100%"); break;
            case Mode::ProbeHistoryLength: Gradient("0 samples", "12 samples"); break;
            case Mode::ProbeVariance: Gradient("0 L deviation", ">= 1 L"); break;
            case Mode::ProbeReprojectionError:
                Gradient("0 plane error", ">= 1 limit", IM_COL32(0, 255, 0, 255), IM_COL32(255, 0, 0, 255));
                ImGui::TextWrapped("Blue saturates at 25%% of normalized screen motion. Black indicates no lit receiver.");
                break;
            case Mode::ReflectionSource:
                Swatch("Screen result", 0.08f, 0.9f, 0.25f);
                Swatch("Hardware, shaded", 0, 0.9f, 0.95f);
                Swatch("Hardware, unshaded", 0.9f, 0.15f, 0.75f);
                Swatch("SDF, shaded", 1, 0.78f, 0.08f);
                Swatch("SDF, unshaded", 1, 0.30f, 0.06f);
                Swatch("World probe / IBL mix", 0.78f, 0.28f, 1);
                Swatch("Environment fallback", 0.12f, 0.32f, 1);
                Swatch("Unsupported receiver", 0, 0, 0);
                break;
            case Mode::ReflectionSDFHit:
                Gradient("0 units", ">= 50 units", IM_COL32(255, 204, 0, 255), IM_COL32(255, 204, 255, 255));
                ImGui::TextWrapped("Ramp shows shaded SDF hits; G = 0.15 for unshaded SDF. Hardware inherits the source tint. Black means no usable intersection.");
                break;
            case Mode::ReflectionScreenHit:
                Gradient("0 confidence", "1 confidence", IM_COL32_BLACK, IM_COL32(0, 0, 255, 255));
                ImGui::TextWrapped("R = U * B, G = V * B.");
                break;
            case Mode::ReflectionHitInstance: Swatch("Miss", 0, 0, 0); break;
            case Mode::ReflectionRoughness: Gradient("0 smooth", "1 rough"); break;
            case Mode::ProbeRadiance:
                Swatch("Invalid probe center", 0.12f, 0.02f, 0.06f);
                ImGui::TextWrapped("Outside the center markers: reconstructed diffuse GI.");
                [[fallthrough]];
            default:
                Gradient("0 linear RGB", "1 visible max");
                ImGui::TextWrapped("No exposure or tone curve here. The floating-point preview keeps values above 1 for inspection.");
                break;
            }
        }

        void DrawTextureInfo(const char* label, Core::UInt3 size, RHI::ERHIFormat format)
        {
            if (format == RHI::ERHIFormat::Unknown)
            {
                return;
            }
            const auto name = RHI::GFormatInfoMap.find(format);
            ImGui::Text("%s: %u x %u", label, size.X, size.Y);
            if (size.Z > 1)
            {
                ImGui::SameLine();
                ImGui::Text("x %u", size.Z);
            }
            if (name != RHI::GFormatInfoMap.end())
            {
                ImGui::TextDisabled("%s", name->second.Name.c_str());
            }
        }

        void PrintRGB(const char* label, const Core::Float4& value)
        {
            ImGui::Text("%s %.4g, %.4g, %.4g", label, value.X, value.Y, value.Z);
        }

        void DrawRays(const LumenViewerDebugSample& sample, uint32_t count, const Core::Float4& normal)
        {
            const Core::Float3 n{normal.X, normal.Y, normal.Z};
            const auto tangent = Core::Normalize(Core::Cross(std::abs(n.Z) < 0.999f ? Core::Float3{0, 0, 1} : Core::Float3{0, 1, 0}, n));
            const auto bitangent = Core::Cross(n, tangent);
            const float width = std::min(150.0f, ImGui::GetContentRegionAvail().x);
            const auto top = ImGui::GetCursorScreenPos();
            ImGui::Dummy({width, width});
            const float radius = std::max(2.0f, width * 0.5f - 6.0f);
            const ImVec2 center{top.x + width * 0.5f, top.y + width * 0.5f};
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddCircle(center, radius, IM_COL32(130, 145, 160, 255));
            draw->AddLine({center.x - radius, center.y}, {center.x + radius, center.y}, IM_COL32(80, 90, 105, 255));
            draw->AddLine({center.x, center.y - radius}, {center.x, center.y + radius}, IM_COL32(80, 90, 105, 255));
            for (uint32_t ray = 0; ray < count; ++ray)
            {
                const auto& dir = sample.Directions[ray];
                const Core::Float3 direction{dir.X, dir.Y, dir.Z};
                const ImVec2 point{center.x + radius * Core::Dot(direction, tangent), center.y - radius * Core::Dot(direction, bitangent)};
                const auto& light = sample.Radiance[ray];
                const auto map = [](float value) { return value / (1.0f + value); };
                const auto color = ImGui::ColorConvertFloat4ToU32({map(light.X), map(light.Y), map(light.Z), 1});
                draw->AddCircleFilled(point, 5, light.W > 0 ? color : IM_COL32(118, 28, 55, 255));
                draw->AddCircle(point, 5, IM_COL32(190, 200, 215, 255));
            }
            ImGui::TextWrapped("Actual hemisphere samples projected onto the tangent plane. Dots show L/(1+L); dark pink is invalid.");
            for (uint32_t ray = 0; ray < count; ++ray)
            {
                const auto& dir = sample.Directions[ray];
                const auto status = uint32_t(dir.W);
                ImGui::PushID(static_cast<int>(ray));
                if (ImGui::TreeNode("ray", "Ray %u / %s", ray, CacheLabels[CacheSource(status)]))
                {
                    PrintRGB("Dir", dir);
                    PrintRGB("L", sample.Radiance[ray]);
                    ImGui::TextWrapped("%s", TraceLabels[TraceSource(status)]);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
        }
    }

    bool DrawGIFlow(Mode& mode, Channel& channel, bool bShowCardData, bool bProbeOverlay)
    {
        // Rows describe data dependencies and available previews, not a capture of one RenderGraph.
        struct Stage
        {
            const char* Title;
            const char* Output;
            Mode View;
            Channel Card = Channel::BaseColor;
        };

        constexpr Stage surfaces[] = {
            {"Mesh Cards", "Material capture / coverage", Mode::MeshCards, Channel::Coverage},
            {"Direct lighting", "Lights and shadows", Mode::MeshCards, Channel::DirectLighting},
            {"Radiosity", "Optional bounce feedback", Mode::MeshCards, Channel::IndirectLighting},
            {"Surface Cache", "Outgoing diffuse radiance", Mode::MeshCards, Channel::TotalLighting},
            {"World radiance cache", "Optional far-field probes", Mode::WorldProbeAtlas},
            {"Voxel lighting", "Optional six-axis lookup", Mode::VoxelLightingSlice}
        };
        constexpr Stage diffuse[] = {
            {"Screen probe placement", "Depth and GBuffer normals", Mode::ProbePlacement},
            {"Generate rays", "Cosine-weighted hemisphere", Mode::ProbeRayDirections},
            {"Trace geometry", "SDF or hardware hits", Mode::ProbeTraceSource},
            {"Gather radiance", "Card, cache or environment", Mode::ProbeRadiance},
            {"Integrate diffuse GI", "Receiver material and AO", Mode::ProbeRawDiffuse},
            {"Temporal accumulation", "Reproject and clamp history", Mode::ProbeTemporalDiffuse},
            {"Spatial filter", "Edge-aware reconstruction", Mode::IndirectDiffuse},
            {"GI composite", "Base lighting + diffuse GI", Mode::ProbeComposite}
        };
        constexpr Stage specular[] = {
            {"Reflection rays", "Normal, view and roughness", Mode::ReflectionRayDirection},
            {"Screen trace", "Depth hit and confidence", Mode::ReflectionScreenHit},
            {"Geometry fallback", "SDF or hardware hits", Mode::ReflectionSDFHit},
            {"Resolve reflection source", "Screen, hit, cache or sky", Mode::ReflectionSource},
            {"Reflection radiance", "Incoming specular light", Mode::ReflectionRadiance},
            {"Specular contribution", "Fresnel and BRDF", Mode::ReflectionContribution},
            {"Reflection composite", "Base lighting + specular", Mode::ReflectionComposite}
        };

        ImGui::BeginChild("Flux flow", {0, 0}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
        const float em = ImGui::GetFontSize();
        const float gap = 3.2f * em;
        const auto available = ImGui::GetContentRegionAvail();
        const float width = std::max(ImGui::CalcTextSize("Edge-aware reconstruction  ").x + 2 * em, (available.x - 2 * gap) / 3);
        const float height = 2.85f * em;
        const float step = height + 1.25f * em;
        const auto origin = ImGui::GetCursorScreenPos();
        const float top = origin.y + 4.4f * em;
        auto* draw = ImGui::GetWindowDrawList();
        bool bOpenPreview = false;
        const auto node = [&](const Stage& stage, ImVec2 min, ImVec2 size, ImU32 accent)
        {
            ImGui::SetCursorScreenPos(min);
            const bool bSelected = mode == stage.View && (mode != Mode::MeshCards || (bShowCardData && channel == stage.Card));
            if (ImGui::InvisibleButton(stage.Title, size))
            {
                mode = stage.View;
                if (mode == Mode::MeshCards)
                {
                    channel = stage.Card;
                }
                bOpenPreview = true;
            }
            const bool bHovered = ImGui::IsItemHovered();
            const ImVec2 max{min.x + size.x, min.y + size.y};
            draw->AddRectFilled(min, max, bHovered ? IM_COL32(49, 71, 94, 255) : IM_COL32(28, 36, 47, 255), 5);
            draw->AddRect(min, max, bSelected || bHovered ? accent : IM_COL32(64, 78, 94, 255), 5, 0, bSelected ? 2.0f : 1.0f);
            draw->AddRectFilled({min.x, min.y + 5}, {min.x + 4, max.y - 5}, accent);
            draw->AddText({min.x + em, min.y + 0.32f * em}, accent, stage.Title);
            draw->AddText({min.x + em, min.y + 1.53f * em}, IM_COL32(206, 216, 226, 255), stage.Output);
            if (bHovered)
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort) && ImGui::BeginTooltip())
                {
                    const auto desc = GetViewDescription(stage.View, stage.Card, bProbeOverlay);
                    ImGui::PushTextWrapPos(27 * em);
                    ImGui::TextUnformatted(desc.Pass);
                    ImGui::Separator();
                    ImGui::TextUnformatted(desc.Description);
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
            }
        };
        node({"Scene", "Static meshes, materials, lights, camera and environment", Mode::Scene},
            origin, {3 * width + 2 * gap, height}, IM_COL32(213, 225, 242, 255));

        const auto lane = [&](int column, const char* label, ImU32 color, const auto& stages)
        {
            const float x = origin.x + column * (width + gap);
            const float center = x + width * 0.5f;
            draw->AddText({x, top - 1.25f * em}, color, label);
            float y = top;
            for (const auto& stage : stages)
            {
                const float start = y == top ? origin.y + height : y - step + height;
                draw->AddLine({center, start}, {center, y - 5}, color, 1.5f);
                draw->AddTriangleFilled({center - 4, y - 6}, {center + 4, y - 6}, {center, y}, color);
                node(stage, {x, y}, {width, height}, color);
                y += step;
            }
        };
        const ImU32 amber = IM_COL32(255, 193, 103, 255);
        lane(0, "SURFACES", amber, surfaces);
        lane(1, "DIFFUSE GI", IM_COL32(107, 220, 201, 255), diffuse);
        lane(2, "REFLECTIONS", IM_COL32(152, 187, 255, 255), specular);

        // Surface hits and the two optional cache lookups all feed the gather, before receiver shading.
        const float x = origin.x + width;
        const float y = top + 3 * step + height / 2;
        for (int row = 0; row < 3; ++row)
        {
            draw->AddLine({x, y + row * step}, {x + gap / 2, y + row * step}, amber, 1.5f);
        }
        draw->AddLine({x + gap / 2, y + 2 * step}, {x + gap / 2, y}, amber, 1.5f);
        draw->AddLine({x + gap / 2, y}, {x + gap - 5, y}, amber, 1.5f);
        draw->AddTriangleFilled({x + gap - 6, y - 4}, {x + gap, y}, {x + gap - 6, y + 4}, amber);
        ImGui::EndChild();
        return bOpenPreview;
    }

    void DrawGIViewInformation(Mode mode, Channel channel, bool bShowCardData, float exposure,
        const LumenViewerDebugInfo& info, uint32_t cardCount, uint32_t iteration, bool bPlacementOverlay)
    {
        const auto desc = GetViewDescription(mode, channel, bPlacementOverlay);
        if (ImGui::CollapsingHeader("View Description", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::TextWrapped("%s", desc.Description);
            ImGui::TextDisabled("Source pass");
            ImGui::TextWrapped("%s", desc.Pass);
        }
        if (ImGui::CollapsingHeader("Data Information", ImGuiTreeNodeFlags_DefaultOpen))
        {
            DrawTextureInfo("Debug texture / render", {info.RenderSize.X, info.RenderSize.Y, 1}, info.OutputFormat);
            DrawTextureInfo("Source resource", info.SourceSize, info.SourceFormat);
            DrawTextureInfo("Secondary resource", info.SecondarySize, info.SecondaryFormat);
            if (info.RaysPerProbe)
            {
                ImGui::Text("Tile: %u x %u px", info.TileSize, info.TileSize);
                ImGui::Text("Probe grid: %u x %u (%u)", info.ProbeGrid.X, info.ProbeGrid.Y, info.ProbeGrid.X * info.ProbeGrid.Y);
                ImGui::Text("Rays per probe: %u", info.RaysPerProbe);
                ImGui::Text("Sampling phase: %u", info.SamplePhase);
                ImGui::TextWrapped("Radiance / ray: float4 RGB + validity, uint4 trace/cache status. Row-major probes, rays contiguous.");
            }
            else if (mode == Mode::MeshCards)
            {
                ImGui::Text("Cards: %u; tile edge: %u texels", cardCount, info.TileSize);
                if (channel >= Channel::IndirectLighting)
                {
                    ImGui::Text("Iteration: %u", iteration);
                }
            }
            else if (mode == Mode::WorldProbeAtlas && info.DirectionSize)
            {
                ImGui::Text("Probe grid / level: %u cubed", info.ProbeGrid.X);
                ImGui::Text("Oct directions: %u x %u", info.DirectionSize, info.DirectionSize);
                ImGui::Text("Spacing: %.2f / %.2f units", info.Spacing.X, info.Spacing.Y);
                ImGui::Text("Updated this frame: %u", info.UpdatedProbes);
            }
            else if (mode == Mode::VoxelLightingSlice && info.Spacing.X > 0)
            {
                ImGui::Text("Voxel grid: %u cubed", info.SourceSize.X);
                ImGui::Text("Voxel size: %.2f units", info.Spacing.X);
                ImGui::Text("Y slice: %u; six axis lobes", info.Slice);
            }
            if (info.SourceFormat != RHI::ERHIFormat::Unknown)
            {
                ImGui::Text("Mip level: %u", info.MipLevel);
            }
        }
        if (ImGui::CollapsingHeader("Color Legend", ImGuiTreeNodeFlags_DefaultOpen))
        {
            DrawLegend(mode, channel, bShowCardData, exposure, bPlacementOverlay);
        }
    }

    void DrawGIInspection(const LumenViewerDebugSample& sample, uint32_t tileSize, bool bDetailed)
    {
        const auto& d = sample.Details;
        ImGui::Text("Render pixel (%u, %u)", sample.Pixel.X, sample.Pixel.Y);
        PrintRGB("Display RGB", sample.Display);
        if (sample.Mode == Mode::WorldProbeAtlas || sample.Mode == Mode::VoxelLightingSlice)
        {
            ImGui::Text("Cell (%d, %d, %d)", int(d[0].X), int(d[0].Y), int(d[0].Z));
            PrintRGB("World center", d[1]);
            ImGui::Text("%s | age %.0f frames", d[2].X == 0 ? "Uninitialized" : d[2].Y != 0 ? "Updated" : "Resident", d[2].Z);
            if (sample.Mode == Mode::WorldProbeAtlas)
            {
                ImGui::Text("%s level, Y slice %.0f, slot %.0f", d[0].W == 0 ? "Fine" : "Coarse", d[3].W, d[2].W);
                if (d[3].Z == 0)
                {
                    ImGui::TextUnformatted("Probe border");
                }
                else if (d[2].X != 0)
                {
                    ImGui::Text("Oct texel %.0f, %.0f", d[3].X, d[3].Y);
                    PrintRGB("Raw incoming L", d[4]);
                    ImGui::Text("%s", d[4].W == 0 ? "Invalid direction" : d[4].W < 0 ? "Sky sample" : "Geometry sample");
                    ImGui::Text("Stored signed distance %.4g", d[4].W);
                }
            }
            else
            {
                ImGui::Text("Direction %s", Axes[std::min(uint32_t(d[0].W), 5u)]);
                if (d[2].X != 0)
                {
                    PrintRGB("Raw incoming L", d[3]);
                    ImGui::Text("%s, signed distance %.4g", d[3].W == 0 ? "Invalid" : "Valid", d[3].W);
                }
            }
        }
        else if (sample.Mode == Mode::MeshCards)
        {
            if (d[0].W == 0)
            {
                ImGui::TextUnformatted("No displayed Card at this pixel");
                return;
            }
            ImGui::Text("Card %.0f (%s), instance %u", d[0].X, Axes[std::min(uint32_t(d[0].Z), 5u)], std::bit_cast<uint32_t>(d[0].Y));
            ImGui::Text("Atlas texel %.0f, %.0f%s", d[1].X, d[1].Y, d[1].Z != 0 ? " (outline)" : "");
            ImGui::TextUnformatted(d[0].W == 2 ? "Captured surface" : "No capture coverage");
            if (d[0].W == 2)
            {
                PrintRGB("World position", d[2]);
                PrintRGB("Base color", d[3]);
                PrintRGB("World normal", d[4]);
                ImGui::Text("Metallic %.4g | Roughness %.4g", d[3].W, d[4].W);
                if (sample.CardView >= Channel::DirectLighting)
                {
                    PrintRGB(d[5].W > 0.5f ? "Direct L" : "Direct unavailable", d[5]);
                }
                if (sample.CardView >= Channel::IndirectLighting)
                {
                    PrintRGB(d[6].W > 0.5f ? "Indirect L" : "Indirect unavailable", d[6]);
                }
                if (sample.CardView == Channel::IterationDelta)
                {
                    PrintRGB(d[7].W > 0.5f ? "Previous L" : "Previous unavailable", d[7]);
                }
            }
        }
        else if (sample.Mode >= Mode::ReflectionComposite && sample.Mode <= Mode::ReflectionHitInstance)
        {
            ImGui::Text("Depth %.6g | Model %.0f", d[0].X, d[0].Z);
            if (d[0].W == 0)
            {
                ImGui::TextUnformatted("No eligible reflection receiver");
                return;
            }
            ImGui::Text("Receiver roughness %.4g", d[0].Y);
            if (d[1].W > 0)
            {
                PrintRGB("World ray", d[1]);
            }
            if (d[2].Z > 0)
            {
                ImGui::Text("Screen UV %.4g, %.4g | confidence %.4g", d[2].X, d[2].Y, d[2].Z);
            }
            else
            {
                ImGui::TextUnformatted("No screen hit");
            }
            const uint32_t flags = uint32_t(d[4].Z);
            if ((flags & 1u) != 0 && d[3].W > 0.025f)
            {
                ImGui::Text("%s instance %u | %.4g units", (flags & 8u) != 0 ? "Hardware" : "SDF",
                    std::bit_cast<uint32_t>(d[4].X), d[3].W);
                PrintRGB("World hit", d[3]);
                if ((flags & 2u) != 0)
                {
                    ImGui::Text("Surface Card %u", std::bit_cast<uint32_t>(d[4].Y));
                }
                if ((uint32_t(d[4].W) & 2u) != 0)
                {
                    PrintRGB("Surface Cache light", d[5]);
                }
            }
            else
            {
                ImGui::TextUnformatted("No geometry hit");
            }
        }
        else if (d[3].W > 0 && tileSize)
        {
            if (d[7].W != 0)
            {
                if (d[6].W >= 0)
                {
                    PrintRGB("Raw diffuse L", d[4]);
                    PrintRGB("Temporal diffuse L", d[5]);
                    ImGui::Text("Confidence %.4g | history %.3g samples", d[4].W, d[5].W);
                    ImGui::Text("Depth %.6g | variance %.4g", d[6].W, d[7].Z);
                }
                else
                {
                    ImGui::TextUnformatted("Selected pixel has no lit receiver");
                }
                ImGui::TextUnformatted(d[7].W > 1 ? "Prior frame available" : "Prior frame reset");
                ImGui::Separator();
            }
            const auto count = std::min(uint32_t(d[3].W), LumenViewerDebugSample::MaxProbeRays);
            const Core::UInt2 tile{sample.Pixel.X / tileSize, sample.Pixel.Y / tileSize};
            const auto x = tile.X * tileSize;
            const auto y = tile.Y * tileSize;
            ImGui::Text("Probe %.0f, tile (%u, %u)", d[3].X, tile.X, tile.Y);
            ImGui::Text("Range [%u, %u) x [%u, %u)", x, std::min(x + tileSize, sample.RenderSize.X), y, std::min(y + tileSize, sample.RenderSize.Y));
            ImGui::Text("Sample (%.0f, %.0f), depth %.6g", d[2].X, d[2].Y, d[2].Z);
            ImGui::Text("Grid validity: %.0f valid / %.0f invalid", d[3].Y, d[3].Z - d[3].Y);
            if (d[1].W == 0)
            {
                ImGui::TextUnformatted("Invalid probe. Rays excluded.");
                return;
            }
            PrintRGB("World position", d[0]);
            PrintRGB("World normal", d[1]);
            ImGui::Text("Camera distance %.5g units", d[0].W);
            uint32_t cache[std::size(CacheLabels)]{};
            uint32_t trace[std::size(TraceLabels)]{};
            Core::Float4 mean{};
            for (uint32_t ray = 0; ray < count; ++ray)
            {
                const auto status = uint32_t(sample.Directions[ray].W);
                ++cache[CacheSource(status)];
                ++trace[TraceSource(status)];
                mean = mean + sample.Radiance[ray];
            }
            const auto hits = count - trace[0];
            ImGui::Text("Hits %u/%u (%.1f%%)", hits, count, 100.0f * float(hits) / float(count));
            if (sample.Mode == Mode::ProbeRadiance)
            {
                PrintRGB("Raw mean L", mean / float(count));
            }
            if (sample.Mode == Mode::ProbeRayDirections)
            {
                PrintRGB("Ray 0 direction", sample.Directions[0]);
            }
            if (bDetailed || sample.Mode == Mode::ProbeWorldCacheHits)
            {
                for (size_t i = 0; i < std::size(cache); ++i)
                {
                    ImGui::Text("%u  %s", cache[i], CacheLabels[i]);
                }
            }
            if (bDetailed || sample.Mode == Mode::ProbeTraceSource)
            {
                for (size_t i = 0; i < std::size(trace); ++i)
                {
                    ImGui::Text("%u  %s", trace[i], TraceLabels[i]);
                }
            }
            if (bDetailed && ImGui::CollapsingHeader("Directional samples", ImGuiTreeNodeFlags_DefaultOpen))
            {
                DrawRays(sample, count, d[1]);
            }
        }
        else
        {
            ImGui::Text("Scene depth %.6g", d[0].X);
            ImGui::TextUnformatted(d[0].X < 0.999999f ? "Scene surface at this pixel" : "Background / clear depth");
        }
    }
}
