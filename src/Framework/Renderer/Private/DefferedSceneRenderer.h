#include "SceneRenderer.h"

namespace Renderer {
	class DefferedSceneRenderer : public SceneRenderer {
	public:
		// 一帧渲染入口
		RENDERER_API void Build(RenderCore::RenderGraphBuilder& graphBuilder) override;
		// A single-view caller supplies the specular environment term and final composition.
		RENDERER_API RenderCore::RenderGraphTextureRef BuildWithDeferredSpecular(RenderCore::RenderGraphBuilder& builder);
		RENDERER_API RenderCore::RenderGraphTextureRef BuildLightingOnly(RenderCore::RenderGraphBuilder& builder);
	private:
		RenderCore::RenderGraphTextureRef BuildPasses(RenderCore::RenderGraphBuilder& builder, bool bDeferSpecular, bool bLightingOnly = false);
	};
}
