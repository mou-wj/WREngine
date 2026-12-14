#include "SceneRenderer.h"

namespace Renderer {
    class SurfaceCacheSceneGI;

	class DefferedSceneRenderer : public SceneRenderer {
	public:
		// 一帧渲染入口
		RENDERER_API void Build(RenderCore::RenderGraphBuilder& graphBuilder) override;
		RENDERER_API void BuildScreenSpacePreview(RenderCore::RenderGraphBuilder& builder);
		// A single-view caller supplies the specular environment term and final composition.
		RENDERER_API RenderCore::RenderGraphTextureRef BuildWithDeferredSpecular(RenderCore::RenderGraphBuilder& builder);
		RENDERER_API RenderCore::RenderGraphTextureRef BuildLightingOnly(RenderCore::RenderGraphBuilder& builder);
	private:
		RenderCore::RenderGraphTextureRef BuildPasses(RenderCore::RenderGraphBuilder& builder, bool bDeferSpecular,
            bool bLightingOnly = false, bool bScreenSpaceGI = true, SurfaceCacheSceneGI* surfaceCacheGI = nullptr);
	};
}
