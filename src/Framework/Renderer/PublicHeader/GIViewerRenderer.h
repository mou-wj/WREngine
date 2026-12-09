#pragma once

#include "RenderGraphBuilder.h"
#include "RenderResource.h"
#include "SceneView.h"
#include <array>
#include <memory>
#include <optional>

namespace Engine { class SceneInterface; }

namespace Renderer
{
    enum class ELumenViewerMode : uint32_t
    {
        Scene,
        ProbePlacement,
        ProbeRayDirections,
        ProbeHitRatio,
        ProbeRadiance,
        IndirectDiffuse,
        WorldProbeAtlas,
        ProbeWorldCacheHits,
        ProbeRawDiffuse,
        ProbeTemporalDiffuse,
        ProbeHistoryValidity,
        ProbeHistoryWeight,
        ProbeReprojectionError,
        ReflectionComposite,
        ReflectionRayDirection,
        ReflectionScreenHit,
        ReflectionSDFHit,
        ReflectionSource,
        ReflectionRoughness,
        ReflectionRadiance,
        ReflectionContribution,
        ReflectionHitInstance,
        ProbeTraceSource,
        VoxelLightingSlice,
        ProbeHistoryLength,
        ProbeVariance,
        ProbeComposite,
        MeshCards
    };

    enum class ELumenViewerCardView : uint32_t
    {
        BaseColor,
        WorldNormal,
        Coverage,
        Roughness,
        Metallic,
        DirectLighting,
        IndirectLighting,
        TotalLighting,
        IterationDelta
    };

    class GIViewerRendererState;

    struct LumenViewerRadiositySettings
    {
        uint32_t IterationLimit = 32;
        bool bEnabled = true;
        bool bPaused = false;
        bool bStep = false;
        bool bRestart = false;
    };

    struct LumenViewerWorldCacheSettings
    {
        bool bEnabled = true;
        int UpdateBudget = 24;
        bool bVoxelEnabled = false;
        int VoxelSlice = 3;
    };

    struct LumenViewerRayTracingInfo
    {
        uint32_t BLASCount = 0;
        uint32_t InstanceCount = 0;
        uint64_t TLASRevision = 0;
        bool bSupported = false;
        bool bActive = false;
    };

    struct LumenViewerDenoiserSettings
    {
        bool bUseVariance = false;
        int SpatialIterations = 3;
    };

    struct LumenViewerDebugInfo
    {
        RHI::ERHIFormat OutputFormat = RHI::ERHIFormat::Unknown;
        RHI::ERHIFormat SourceFormat = RHI::ERHIFormat::Unknown;
        RHI::ERHIFormat SecondaryFormat = RHI::ERHIFormat::Unknown;
        Core::UInt2 RenderSize{};
        Core::UInt2 ProbeGrid{};
        Core::UInt3 SourceSize{};
        Core::UInt3 SecondarySize{};
        Core::Float2 Spacing{};
        uint32_t TileSize = 0;
        uint32_t RaysPerProbe = 0;
        uint32_t DirectionSize = 0;
        uint32_t Slice = 0;
        uint32_t UpdatedProbes = 0;
        uint32_t SamplePhase = 0;
        uint32_t MipLevel = 0;
    };

    struct LumenViewerDebugSample
    {
        static constexpr uint32_t MaxProbeRays = 64;
        ELumenViewerMode Mode = ELumenViewerMode::Scene;
        ELumenViewerCardView CardView = ELumenViewerCardView::BaseColor;
        Core::UInt2 Pixel{};
        Core::UInt2 RenderSize{};
        Core::Float4 Display{};
        std::array<Core::Float4, 8> Details{};
        std::array<Core::Float4, MaxProbeRays> Directions{};
        std::array<Core::Float4, MaxProbeRays> Radiance{};
    };

    // Builds the Lumen stages into a caller-owned preview target and cache lifetime.
    class RENDERER_API GIViewerRenderer
    {
    public:
        GIViewerRenderer();
        ~GIViewerRenderer();
        GIViewerRenderer(const GIViewerRenderer&) = delete;
        GIViewerRenderer& operator=(const GIViewerRenderer&) = delete;

        bool AddPasses(RenderCore::RenderGraphBuilder& builder, Engine::SceneInterface* scene,
            const Engine::SceneView& view, RenderCore::RenderTexture* output, ELumenViewerMode mode,
            bool bShowCardData = true, ELumenViewerCardView cardView = ELumenViewerCardView::BaseColor, float cardExposureEV = 3.0f,
            const LumenViewerRadiositySettings& radiosity = {}, const LumenViewerWorldCacheSettings& worldCache = {},
            bool bUseHardwareTracing = false, const LumenViewerDenoiserSettings& denoiser = {},
            std::optional<Core::UInt2> inspectPixel = {}, bool bProbeOverlay = false, bool bProbeOverlayNormal = false);
        uint32_t GetSurfaceCardCount() const;
        uint32_t GetRadiosityIteration() const;
        LumenViewerRayTracingInfo GetRayTracingInfo() const;
        const LumenViewerDebugInfo& GetDebugInfo() const;
        const LumenViewerDebugSample* GetDebugSample() const;
        void EndDebugFrame();
        void Reset(RenderCore::RenderTexture* lastOutput = nullptr);

    private:
        std::unique_ptr<GIViewerRendererState> m_State;
    };
}
