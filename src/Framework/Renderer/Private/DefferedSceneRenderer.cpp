#include "DefferedSceneRenderer.h"
#include "ScreenPass.h"
#include "StaticMeshProcess.h"
#include "StaticMeshMaterialShader.h"
#include "GBufferInfo.h"
#include "DrawSkyPass.h"
#include "GI/ScreenSpaceGI.h"
#include "GI/SurfaceCacheSceneGI.h"
#include "GI/Reflections.h"
#include <iostream>
using namespace RenderCore;
using namespace Engine;

namespace Renderer {

    void DefferedSceneRenderer::Build(RenderGraphBuilder& builder)
    {
        const auto settings = Scene->GetSceneSetting();
        auto& surfaceCacheGI = Scene->m_SurfaceCacheGI;
        if (settings.bEnableGlobalIllumination && settings.GlobalIlluminationMethod == EGlobalIlluminationMethod::Flux)
        {
            if (!surfaceCacheGI)
            {
                surfaceCacheGI = std::make_unique<SurfaceCacheSceneGI>();
            }
        }
        else
        {
            surfaceCacheGI.reset();
        }

        const bool bScreenSpaceGI = settings.bEnableGlobalIllumination &&
            settings.GlobalIlluminationMethod == EGlobalIlluminationMethod::ScreenSpace;
        BuildPasses(builder, false, false, bScreenSpaceGI, surfaceCacheGI.get());
    }

    void DefferedSceneRenderer::BuildScreenSpacePreview(RenderGraphBuilder& builder)
    {
        BuildPasses(builder, false);
    }

    RenderGraphTextureRef DefferedSceneRenderer::BuildWithDeferredSpecular(RenderGraphBuilder& builder)
    {
        return BuildPasses(builder, true);
    }

    RenderGraphTextureRef DefferedSceneRenderer::BuildLightingOnly(RenderGraphBuilder& builder)
    {
        return BuildPasses(builder, false, true);
    }

    RenderGraphTextureRef DefferedSceneRenderer::BuildPasses(RenderGraphBuilder& builder, bool bDeferSpecular,
        bool bLightingOnly, bool bScreenSpaceGI, SurfaceCacheSceneGI* surfaceCacheGI)
    {
        RenderTargetBindingSlots renderTargetBindingSlots;
        renderTargetBindingSlots.NumColorRenderTargets = CreateGBufferInfo({}).NumTargets;
        renderTargetBindingSlots[0].Texture = SceneTextures.GBufferA;
        renderTargetBindingSlots[1].Texture = SceneTextures.GBufferB;
        renderTargetBindingSlots[2].Texture = SceneTextures.GBufferC;
        renderTargetBindingSlots[3].Texture = SceneTextures.GBufferD;
        renderTargetBindingSlots.DepthStencil.Texture = SceneTextures.SceneDepth;
        AddClearRenderTargetsPass(builder, renderTargetBindingSlots);


        auto sceneEnvMap = Scene->GetGPUResourceInfo().LightResourceInfo.IBLSpecularTexture;
        if (Scene->GetGPUResourceInfo().PrimitiveResourceInfo.PrimitiveCount == 0)
        {
            // There are no surfaces to shade. Initialize the scene color/depth
            // for sky and view extensions without dispatching material lighting.
            RenderTargetBindingSlots background;
            background.NumColorRenderTargets = 1;
            background[0].Texture = SceneTextures.SceneColor;
            background[0].ClearValue = {0,0,0,1};
            AddClearRenderTargetsPass(builder,background);
            if (sceneEnvMap)
                for (auto view : Views->GetViews())
                    AddDrawSkyBoxPass(builder,sceneEnvMap,SceneTextures.SceneColor,SceneTextures.SceneDepth,view);
            return nullptr;
        }
        for (uint32_t i = 0; i < renderTargetBindingSlots.NumColorRenderTargets; ++i)
        {
            renderTargetBindingSlots[i].Action = ERenderTargetActions::Load_Store;
        }
        renderTargetBindingSlots.DepthStencil.DepthAction = ERenderTargetActions::Load_Store;

        for (auto view : Views->GetViews())
        {
            UpdateCascadeShadowInfo(Scene, builder, view);
            MeshBatchList drawMeshBatches;
            const auto indirectDraws = BuildStaticMeshDraws(builder, view, drawMeshBatches);
            for (const auto& batch : drawMeshBatches)
            {
                if (!AddStaticMeshGBufferPass(builder, view, batch, indirectDraws, renderTargetBindingSlots, CullModeOverride))
                {
                    return nullptr;
                }
            }

            // Add the deferred shading compute pass.
            auto width = view.Viewport.Width;
            auto height = view.Viewport.Height;
            auto* paramss = builder.AllocateParameter<StaticMeshMaterialDefferedShadingCSParameters>();
            paramss->InvViewProj = view.InvViewProjectionMatrix;
            paramss->CameraPos = view.CameraWorldPos;
            paramss->ScreenSize.X = width;
            paramss->ScreenSize.Y = height;
            paramss->GBuffer.GBufferInput.GBufferA = SceneTextures.GBufferA;
            paramss->GBuffer.GBufferInput.GBufferB = SceneTextures.GBufferB;
            paramss->GBuffer.GBufferInput.GBufferC = SceneTextures.GBufferC;
            paramss->GBuffer.GBufferD = SceneTextures.GBufferD;
            paramss->GBuffer.GBufferInput.Depth = SceneTextures.SceneDepth;
            
            //创建一个临时的color用于输出deferred shading的结果
            RenderGraphTextureDesc colorDesc;
            colorDesc = SceneTextures.SceneColor->GetDesc();
            auto defferedColor = builder.CreateTexture("defferedColor", colorDesc);

            const bool bApplyIBL = !bDeferSpecular ||
                (Scene->GetGPUResourceInfo().LightResourceInfo.IBLDiffuseTexture && sceneEnvMap);
            const auto directColor = bApplyIBL ? SceneTextures.SceneColor : defferedColor;
            RenderGraphTextureUAVDesc uavDesc;
            uavDesc.Texture = directColor;
            paramss->GBuffer.OutputColor = builder.CreateTextureUAV("DeferredDirect.UAV", uavDesc);
            paramss->GBuffer.GBufferInput.PointSampler = GlobalSampler.get();
            BuildShaderParameters(Scene, builder, paramss->Scene);
            // Decide before IBL so missing Cards or an unsupported target retain environment highlights.
            const auto material = surfaceCacheGI && Views->Size() == 1
                ? surfaceCacheGI->AddMaterialPasses(builder, *Scene, view, paramss->GBuffer.GBufferInput)
                : SurfaceCacheMaterialParameters{};
            const bool bFluxReflections = material.CardCount && view.ProjectionMatrix(3, 3) == 0.0f &&
                colorDesc.Format == RHI::ERHIFormat::R32G32B32A32_Float && colorDesc.Width == width &&
                colorDesc.Height == height && uint64_t(width) * height <= ReflectionsInput::MaxPixels;
            paramss->bDeferSpecularIBL = bDeferSpecular || bFluxReflections;
            paramss->bDeferDiffuseIBL = material.CardCount != 0 || bLightingOnly;
            AddStaticMeshDefferedShadingPass(builder, paramss, false);
            if (bApplyIBL)
            {
                auto* ibl = builder.AllocateParameter<StaticMeshMaterialDefferedShadingCSParameters>();
                *ibl = *paramss;
                ibl->DirectLighting = directColor;
                uavDesc.Texture = defferedColor;
                ibl->GBuffer.OutputColor = builder.CreateTextureUAV("DeferredIBL.UAV", uavDesc);
                BuildEvnIBLLightParameters(Scene, builder, ibl->EnvIBLParameters);
                AddStaticMeshDefferedShadingPass(builder, ibl, true);
            }
            if (bDeferSpecular || bLightingOnly)
            {
                return defferedColor;
            }
            if (bScreenSpaceGI)
            {
                AddBuildDepthPyramidPass(builder, {SceneTextures.SceneDepth, SceneTextures.SceneDepthPyramid});
                ScreenSpaceGIPassInput input;
                input.DepthPyramid = SceneTextures.SceneDepthPyramid;
                input.GBufferA = SceneTextures.GBufferA;
                input.GBufferB = SceneTextures.GBufferB;
                input.GBufferC = SceneTextures.GBufferC;
                input.SceneColor = defferedColor;
                input.OutputGI = SceneTextures.SceneColor;
                input.ViewProj = view.ViewProjectionMatrix;
                input.InvViewProj = view.InvViewProjectionMatrix;
                input.CameraPos = view.CameraWorldPos;
                AddScreenSpaceGIPass(builder, input);
            }
            else if (material.CardCount)
            {
                surfaceCacheGI->AddPasses(builder, *Scene, view, paramss->GBuffer.GBufferInput, material,
                    defferedColor, SceneTextures.SceneColor, bFluxReflections);
            }
            else
            {
                AddIndirectLightingCompositePass(builder, view, defferedColor, nullptr, SceneTextures.SceneColor);
            }

            if (sceneEnvMap != nullptr) {
                AddDrawSkyBoxPass(builder, sceneEnvMap, SceneTextures.SceneColor, SceneTextures.SceneDepth, view);
            }
        }
        return nullptr;
    }
}
