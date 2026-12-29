#pragma once

#include "ScreenProbeFilter.h"
#include "SurfaceCacheRadiosity.h"

namespace Engine
{
    class SceneView;
}

namespace Renderer
{
    class Scene;

    class SurfaceCacheSceneGI
    {
    public:
        SurfaceCacheMaterialParameters AddMaterialPasses(RenderCore::RenderGraphBuilder& builder, Scene& scene,
            const Engine::SceneView& view, const GBufferInputParameters& gbuffer);
        void AddPasses(RenderCore::RenderGraphBuilder& builder, Scene& scene, const Engine::SceneView& view,
            const GBufferInputParameters& gbuffer, const SurfaceCacheMaterialParameters& material,
            RenderCore::RenderGraphTextureRef base, RenderCore::RenderGraphTextureRef output, bool bReflections);

    private:
        SurfaceCacheMaterial m_Material;
        SurfaceCacheDirectLighting m_DirectLighting;
        std::unique_ptr<SurfaceCacheRadiosity> m_Radiosity;
        WorldRadianceCache m_WorldCache;
        RenderCore::RenderTexture* m_Environment = nullptr;
        ScreenProbeFilter m_Filter;
        std::vector<SurfaceCacheLight> m_Lights;
        Core::UInt2 m_FilterSize{};
        bool m_bReportedInvalidCapture = false;
    };

    void AddIndirectLightingCompositePass(RenderCore::RenderGraphBuilder& builder, const Engine::SceneView& view,
        RenderCore::RenderGraphTextureRef baseColor, RenderCore::RenderGraphTextureRef indirect,
        RenderCore::RenderGraphTextureRef output);
}
