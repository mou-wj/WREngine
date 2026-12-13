#include "ForwardSceneRenderer.h"
#include "ScreenPass.h"
#include "StaticMeshProcess.h"
#include "DrawSkyPass.h"
#include "Scene.h"
#include <iostream>
using namespace RenderCore;
using namespace Engine;
namespace Renderer {

    void ForwardSceneRenderer::Build(RenderCore::RenderGraphBuilder& builder)
    {
        RenderTargetBindingSlots targets;
        targets.NumColorRenderTargets = 1;
        targets[0].Texture = SceneTextures.SceneColor;
        targets.DepthStencil.Texture = SceneTextures.SceneDepth;
        AddClearRenderTargetsPass(builder, targets);
        targets[0].Action = ERenderTargetActions::Load_Store;
        targets.DepthStencil.DepthAction = ERenderTargetActions::Load_Store;

        auto sceneEnvMap = Scene->GetGPUResourceInfo().LightResourceInfo.IBLSpecularTexture;
        for (auto view : Views->GetViews())
        {
            UpdateCascadeShadowInfo(Scene, builder, view);
            MeshBatchList drawMeshBatches;
            const auto indirectDraws = BuildStaticMeshDraws(builder, view, drawMeshBatches);
            for (const auto& batch : drawMeshBatches)
            {
                AddStaticMeshForwardPass(builder, *Scene, view, batch, indirectDraws, targets, CullModeOverride);
            }
            if (sceneEnvMap != nullptr) {
                AddDrawSkyBoxPass(builder, sceneEnvMap, SceneTextures.SceneColor, SceneTextures.SceneDepth, view);
            }
        }
    }
}