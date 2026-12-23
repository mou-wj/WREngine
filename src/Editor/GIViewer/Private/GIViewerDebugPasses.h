#pragma once

#include "GI/VoxelLighting.h"
#include "GI/ScreenProbeFilter.h"
#include "GI/Reflections.h"

namespace Editor
{
    void AddWorldRadianceDebugPass(RenderCore::RenderGraphBuilder& builder, const Renderer::WorldRadianceCacheParameters& cache,
        RenderCore::RenderGraphTextureRef output);
    void AddVoxelLightingDebugPass(RenderCore::RenderGraphBuilder& builder, const Renderer::WorldRadianceCacheParameters& source,
        const Renderer::VoxelLightingParameters& voxels, RenderCore::RenderGraphTextureRef output, uint32_t slice);

    enum class EProbeDebugView : uint32_t { Placement, CacheSource, TraceSource };

    void AddProbeDebugPass(RenderCore::RenderGraphBuilder& builder, const Renderer::ScreenProbeGatherOutput& probes,
        uint32_t tileSize, RenderCore::RenderGraphTextureRef output, EProbeDebugView view);

    enum class EScreenProbeFilterView : uint32_t
    {
        Spatial, Raw, Temporal, HistoryValidity, HistoryWeight, ReprojectionError, HistoryLength, Variance
    };

    Renderer::ScreenProbeFilterOutput AddProbeFilterView(RenderCore::RenderGraphBuilder& builder,
        Renderer::ScreenProbeFilter& filter, const Renderer::ScreenProbeFilterInput& input, EScreenProbeFilterView view);

    enum class EReflectionView : uint32_t
    {
        Composite, RayDirection, ScreenHit, SDFHit, Source, Roughness, Radiance, Contribution, HitInstance
    };

    Renderer::ReflectionsOutput AddReflectionView(RenderCore::RenderGraphBuilder& builder, const Renderer::ReflectionsInput& input,
        const Renderer::SurfaceCacheMaterialParameters& material, const Renderer::SurfaceCacheLightingParameters& lighting, EReflectionView view);
}
