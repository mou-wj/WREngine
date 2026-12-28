#pragma once

#include "SurfaceCacheDirectLighting.h"
#include <array>

namespace Renderer
{
    // Sky visibility and surface transport use the same cosine distribution and self-intersection bias.
    BEGIN_SHADER_PARAMETER_STRUCT(SurfaceCacheHemisphereParameters)
        SHADER_PARAMETER(uint32_t, TileSize)
        SHADER_PARAMETER(uint32_t, TilesPerRow)
        SHADER_PARAMETER(uint32_t, RaysPerTexel)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheQuery, RadiosityQueries)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheQueryResult, RadiosityHits)
    END_SHADER_PARAMETER_STRUCT(SurfaceCacheHemisphereParameters)

    SurfaceCacheHemisphereParameters AddSurfaceCacheHemispherePasses(RenderCore::RenderGraphBuilder& builder,
        const SurfaceCacheMaterialParameters& material);

    // Iterations use the same material capture and direct lighting. Invalidate the history
    // when either changes. Submit graphs in construction order and retire GPU uses before destruction.
    class RENDERER_API SurfaceCacheRadiosity
    {
    public:
        SurfaceCacheRadiosity() = default;
        SurfaceCacheRadiosity(const SurfaceCacheRadiosity&) = delete;
        SurfaceCacheRadiosity& operator=(const SurfaceCacheRadiosity&) = delete;

        void Invalidate() { m_Iteration = 0; }
        uint32_t GetIteration() const { return m_Iteration; }
        void AddIteration(RenderCore::RenderGraphBuilder& builder, const SurfaceCacheMaterialParameters& material,
            const SurfaceCacheLightingParameters& direct, const SurfaceCacheHemisphereParameters* skyVisibility = nullptr);
        SurfaceCacheLightingParameters Register(RenderCore::RenderGraphBuilder& builder,
            const SurfaceCacheLightingParameters& direct) const;
        RenderCore::RenderGraphTextureRef RegisterPreviousAtlas(RenderCore::RenderGraphBuilder& builder) const;
        RenderCore::RenderTexture* GetAtlas() const;

    private:
        RenderCore::RenderGraphTextureRef RegisterAtlas(RenderCore::RenderGraphBuilder& builder, uint32_t index) const;

        std::array<RenderCore::RenderTextureSP, 2> m_Atlases;
        uint32_t m_Iteration = 0;
    };
}
