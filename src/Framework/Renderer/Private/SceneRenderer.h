#pragma once 
#include "SceneView.h"
#include "Scene.h"
#include "RenderGraphBuilder.h"
#include "IBLPrecomputeShader.h"
#include "StaticMeshProcess.h"
#include <optional>
namespace Renderer {
    
    struct SceneTextures
    {
       
        // Primary scene render targets.
        RenderCore::RenderGraphTextureRef SceneColor;
        RenderCore::RenderGraphTextureRef SceneDepth;
        RenderCore::RenderGraphTextureRef SceneDepthPyramid;
        // GBuffer targets.
        RenderCore::RenderGraphTextureRef GBufferA;
        RenderCore::RenderGraphTextureRef GBufferB;
        RenderCore::RenderGraphTextureRef GBufferC;
        RenderCore::RenderGraphTextureRef GBufferD;

        // Optional auxiliary targets.
        RenderCore::RenderGraphTextureRef Velocity;
        RenderCore::RenderGraphTextureRef CustomDepth;

        uint32_t Width = 0;
        uint32_t Height = 0;

        void Reset()
        {

        }
    };
    struct ShadowRenderSlice {
        RenderCore::RenderGraphTextureRef Texture;
        uint32_t Mip = 0;
        uint32_t Layer = 0;
        uint32_t X = 0;
        uint32_t Y = 0;
        uint32_t Width = 0;
        uint32_t Height = 0;
    };
    struct ShadowRenderView
    {
        ShadowRenderSlice Allocation;
        Core::Float4x4 ViewProjection;
        uint32_t TargetWidth = 0;
        uint32_t TargetHeight = 0;
        bool bWantRawDepth = false;
        Core::Float3 CameraPos;
        Core::Float4 RawDepthClearValue;
    };
    // SceneRenderer.h
    class SceneRenderer
    {
    public:
        Scene* Scene;
        Engine::SceneViewFamily* Views;
        SceneTextures SceneTextures;
        std::optional<RHI::ERHICullMode> CullModeOverride;

        virtual ~SceneRenderer() = default;

        // Build the rendering passes for a frame.
        virtual void Build(RenderCore::RenderGraphBuilder& graphBuilder) = 0;
        static void AddClearRenderTargetsPass(RenderCore::RenderGraphBuilder& bulder, RenderCore::RenderTargetBindingSlots& renderTargetBindingSlots);
        static RENDERER_API void BuildSceneLightShadowMap(Renderer::Scene* scene, RenderCore::RenderGraphBuilder& graphBuilder);
        
        static RENDERER_API void UploadShadowMapInfo(Renderer::Scene* scene, RenderCore::RenderGraphBuilder& graphBuilder);
        // Shared parameter preparation for independent deferred consumers as well as scene renderers.
        static void UpdateCascadeShadowInfo(Renderer::Scene* scene, RenderCore::RenderGraphBuilder& graphBuilder, const Engine::SceneView& view);
        void AddSelectionHighlightPass(RenderCore::RenderGraphBuilder& builder, const Engine::SceneView& view,
            RenderCore::RenderGraphTextureRef color, const Engine::SceneSetting& settings);
        static void AddPreDepthPass(RenderCore::RenderGraphBuilder& graphBuilder, const MeshBatchList& meshBatchList,
            const Core::Mat4& viewProj, RenderCore::RenderGraphTextureRef depth,
            std::optional<RHI::ERHICullMode> cullModeOverride = std::nullopt, bool bIncludeTransparent = false);
    protected:
        IndirectStaticMeshDraws BuildStaticMeshDraws(RenderCore::RenderGraphBuilder& builder,
            const Engine::SceneView& view, MeshBatchList& batches);
        static void BuildSceneLightCascadeShadowMap(Renderer::Scene* scene, RenderCore::RenderGraphBuilder& graphBuilder, const Engine::SceneView& view);
        static void AddClearShadowMapPass( RenderCore::RenderGraphBuilder& graphBuilder, std::vector<ShadowRenderView>& shadowRenderViews);
        static void BuildLightShadow(Renderer::Scene* scene, RenderCore::RenderGraphBuilder& graphBuilder , std::vector<ShadowRenderView>& shadowRenderViews, std::optional<RHI::ERHICullMode> cullModeOverride = std::nullopt);
    };
    using SceneRendererSP = std::shared_ptr<SceneRenderer>;


}
