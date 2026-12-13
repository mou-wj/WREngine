#pragma once

#include "RenderGraphResource.h"
#include <vector>

namespace RenderCore { class RenderTexture; }

namespace Engine
{
    class SceneView;
    class StaticMeshProxy;
}

namespace Renderer
{
    class Scene;

    struct StaticMeshInstance
    {
        Engine::StaticMeshProxy* Mesh = nullptr;
        uint32_t InstanceID = 0;
    };

    struct GPUInstanceCullingResult
    {
        // One uint32_t visibility flag per scene instance ID. Graph-local lifetime.
        RenderCore::RenderGraphBufferRef VisibilityFlags = nullptr;
        uint32_t InstanceCount = 0;
    };

    class RENDERER_API InstanceCullingManager
    {
    public:
        InstanceCullingManager() = default;
        // The graph-local pyramid must be produced before the query's passes.
        explicit InstanceCullingManager(RenderCore::RenderGraphBuilder& builder,
            RenderCore::RenderGraphTextureRef depthPyramid = nullptr);
        // Supply a completed far-depth pyramid for this exact scene/view to enable CPU readback.
        explicit InstanceCullingManager(RenderCore::RenderTexture& completedDepthPyramid);

        std::vector<StaticMeshInstance> CullInstancesCPU(const Scene& scene, const Engine::SceneView& view) const;
        GPUInstanceCullingResult CullInstancesGPU(const Scene& scene, const Engine::SceneView& view) const;

    private:
        RenderCore::RenderGraphBuilder* m_Builder = nullptr;
        RenderCore::RenderGraphTextureRef m_DepthPyramid = nullptr;
        RenderCore::RenderTexture* m_CompletedDepthPyramid = nullptr;
    };
}
