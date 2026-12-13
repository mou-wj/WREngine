#pragma once

#include "ShaderParameter.h"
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

    BEGIN_SHADER_PARAMETER_STRUCT(InstanceCullBounds)
        SHADER_PARAMETER(Core::Float4, Min)
        SHADER_PARAMETER(Core::Float4, Max)
    END_SHADER_PARAMETER_STRUCT(InstanceCullBounds)

    BEGIN_SHADER_PARAMETER_STRUCT(InstanceCullWord)
        SHADER_PARAMETER(uint32_t, Value)
    END_SHADER_PARAMETER_STRUCT(InstanceCullWord)

    // Output: one visibility flag per world-space bound, indexed by instance ID.
    RENDERER_API RenderCore::RenderGraphBufferRef AddFrustumCullPass(RenderCore::RenderGraphBuilder& builder,
        RenderCore::RenderGraphBufferRef bounds, const Core::Float4x4& viewProjection, bool bDepthRangeZeroToOne);

    // Far-depth pyramid in native texture coordinates. Output flags include the input frustum mask.
    // A null result means the caller should continue using the frustum mask.
    RENDERER_API RenderCore::RenderGraphBufferRef AddHZBOcclusionTestPass(RenderCore::RenderGraphBuilder& builder,
        RenderCore::RenderGraphBufferRef bounds, RenderCore::RenderGraphBufferRef frustumFlags,
        RenderCore::RenderGraphTextureRef depthPyramid, const Core::Float4x4& viewProjection, bool bDepthRangeZeroToOne);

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
