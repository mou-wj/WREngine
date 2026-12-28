#include "GIViewerDebugPasses.h"
#include "GIViewerRenderer.h"

#include "DefferedSceneRenderer.h"
#include "SceneRenderer.h"
#include "Scene.h"
#include "SceneShaderParameters.h"
#include "GBufferInfo.h"
#include "StaticMeshProcess.h"
#include "LocalVertexFactory.h"
#include "GI/ScreenProbeGather.h"
#include "GI/ScreenProbeFilter.h"
#include "GI/Reflections.h"
#include "GI/GIRayTracing.h"
#include "GI/SurfaceCacheMaterial.h"
#include "GI/SurfaceCacheDirectLighting.h"
#include "GI/SurfaceCacheRadiosity.h"
#include "GI/WorldRadianceCache.h"
#include "GI/VoxelLighting.h"
#include "GIViewerInspection.h"
#include "GlobalShader.h"
#include "RHIApi.h"
#include "RHIPipelineStateCache.h"
#include "DrawSkyPass.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace Editor
{
    using namespace Renderer;

    class GIViewerRendererState
    {
    public:
        std::unique_ptr<SurfaceCacheMaterial> Material;
        std::unique_ptr<SurfaceCacheDirectLighting> Lighting;
        std::unique_ptr<SurfaceCacheRadiosity> Radiosity;
        std::unique_ptr<WorldRadianceCache> WorldCache;
        std::unique_ptr<VoxelLighting> Voxels;
        std::unique_ptr<ScreenProbeFilter> ProbeFilter;
        std::unique_ptr<GIRayTracingScene> HardwareScene;
        GIViewerInspection Inspection;
        LumenViewerDebugInfo DebugInfo;
        bool bHardwareActive = false;
        bool bHistoryUsesHardware = false;
        RenderCore::RenderTexture* LightingEnvironment = nullptr;
        RenderCore::RenderTexture* HistoryEnvironment = nullptr;
        bool bHistoryUsesRadiosity = false;
        bool bHistoryUsesWorldCache = false;
        bool bHistoryUsesVoxels = false;
        RenderCore::RenderTexture* Environment = nullptr;
        bool bWorldCacheUsesRadiosity = false;
        std::vector<SurfaceCacheLight> Lights;
        Scene* CachedScene = nullptr;
        RenderCore::RenderTexture* LastOutput = nullptr;
        bool bCaptureScheduled = false;
    };

    namespace
    {
        using namespace RenderCore;
        using namespace RHI;

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerCardSceneParameters)
            SHADER_PARAMETER(Core::Mat4, CardViewProjection)
            SHADER_PARAMETER(Core::Float4, CardCameraPosition)
            SHADER_PARAMETER(uint32_t, CardChannel)
            SHADER_PARAMETER(float, CardExposureEV)
            SHADER_PARAMETER(uint32_t, bShowCardData)
            SHADER_PARAMETER(uint32_t, HasPreviousBounce)
            SHADER_PARAMETER_STRUCT_REFERENCE(SurfaceCacheMaterialParameters, Material)
            SHADER_PARAMETER_STRUCT_REFERENCE(SurfaceCacheLightingParameters, Lighting)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D, PreviousBounce)
            SHADER_PARAMETER_RENDER_TARGET_BINDING_SLOTS(Targets)
        END_SHADER_PARAMETER_STRUCT(GIViewerCardSceneParameters)

        class GIViewerCardSceneVS : public GlobalShader
        {
        public:
            DECLARE_GLOBAL_SHADER_TYPE(GIViewerCardSceneVS)
            static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment& env)
            {
                env.SetDefine("VERTEX_SHADER", 1);
            }
            static const ShaderParametersMetadata* GetShaderParameterMetadata() { return GIViewerCardSceneParameters::GetMetaData(); }
        };

        class GIViewerCardScenePS : public GlobalShader
        {
        public:
            DECLARE_GLOBAL_SHADER_TYPE(GIViewerCardScenePS)
            static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment&) {}
            static const ShaderParametersMetadata* GetShaderParameterMetadata() { return GIViewerCardSceneParameters::GetMetaData(); }
        };

        IMPLEMENT_GLOBAL_SHADER_TYPE(GIViewerCardSceneVS, "GIViewerCardSceneVS", "/editor/GIViewer/GIViewerCardSceneVSPS.sf", "MainVS", ERHIShaderFrequency::Vertex);
        IMPLEMENT_GLOBAL_SHADER_TYPE(GIViewerCardScenePS, "GIViewerCardScenePS", "/editor/GIViewer/GIViewerCardSceneVSPS.sf", "MainPS", ERHIShaderFrequency::Fragment);

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerProbeOverlayParameters)
            SHADER_PARAMETER(Core::UInt2, ScreenSize)
            SHADER_PARAMETER(Core::UInt2, ProbeGridSize)
            SHADER_PARAMETER(uint32_t, TileSize)
            SHADER_PARAMETER(uint32_t, RayCount)
            SHADER_PARAMETER(uint32_t, ViewMode)
            SHADER_PARAMETER(uint32_t, bShowNormal)
            SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(ScreenProbeRecord, Probes)
            SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheQuery, Queries)
            SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(ScreenProbeRadianceRecord, Radiance)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, Background)
            SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, Output)
        END_SHADER_PARAMETER_STRUCT(GIViewerProbeOverlayParameters)

        class GIViewerProbeOverlayCS : public GlobalShader
        {
        public:
            DECLARE_GLOBAL_SHADER_TYPE(GIViewerProbeOverlayCS)
            static const ShaderParametersMetadata* GetShaderParameterMetadata() { return GIViewerProbeOverlayParameters::GetMetaData(); }
        };

        IMPLEMENT_GLOBAL_SHADER_TYPE(GIViewerProbeOverlayCS, "GIViewerProbeOverlayCS",
            "/editor/GIViewer/GIViewerProbeOverlayCS.sf", "MainCS", ERHIShaderFrequency::Compute);

        bool AddProbeOverlayPass(RenderGraphBuilder& builder, const ScreenProbeGatherOutput& probes, uint32_t tileSize,
            RenderGraphTextureRef background, RenderGraphTextureRef color, ELumenViewerMode mode, bool bShowNormal)
        {
            auto* shader = GShaderMap.GetShader<GIViewerProbeOverlayCS>(0);
            if (!shader)
            {
                return false;
            }

            const auto makeSRV = [&builder](RenderGraphBufferRef buffer)
            {
                const auto& desc = buffer->GetDesc();
                RenderGraphBufferSRVDesc srv;
                srv.Buffer = buffer;
                srv.Stride = desc.Stride;
                srv.NumElements = static_cast<uint32_t>(desc.Size / desc.Stride);
                return builder.CreateBufferSRV(buffer->GetName() + ".OverlaySRV", srv);
            };
            const Core::UInt2 size{color->GetDesc().Width, color->GetDesc().Height};
            auto* params = builder.AllocateParameter<GIViewerProbeOverlayParameters>();
            params->ScreenSize = size;
            params->ProbeGridSize = probes.ProbeGridSize;
            params->TileSize = tileSize;
            params->RayCount = probes.RayCount;
            params->ViewMode = static_cast<uint32_t>(mode) - static_cast<uint32_t>(ELumenViewerMode::ProbePlacement);
            params->bShowNormal = bShowNormal ? 1u : 0u;
            params->Probes = makeSRV(probes.Probes);
            params->Queries = makeSRV(probes.Queries);
            params->Radiance = makeSRV(probes.Radiance);
            params->Background = background;
            RenderGraphTextureUAVDesc uav;
            uav.Texture = color;
            uav.Format = color->GetDesc().Format;
            params->Output = builder.CreateTextureUAV("LumenViewer.ProbeOverlay.UAV", uav);

            RHIComputePipelineStateDesc desc;
            desc.ComputeShader = static_cast<RHIComputeShader*>(shader->GetRHIShader());
            auto* pipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(desc);
            builder.AddPass("LumenViewer.ProbeOverlay", GIViewerProbeOverlayParameters::GetMetaData(), params,
                EPassFlag::Compute, [=](RHICommandListBase& list)
            {
                auto& cmd = static_cast<RHIComputeCommandList&>(list);
                cmd.SetComputePipelineState(pipeline);
                SetShaderParameters(cmd, shader, params);
                cmd.Dispatch((size.X + 7) / 8, (size.Y + 7) / 8, 1);
            });
            return true;
        }

        void WaitForTexture(RenderCore::RenderTexture* texture)
        {
            if (!texture || !RHI::GRHIApi)
            {
                return;
            }

            const auto fence = texture->GetTracker().GetLastAccessFence();
            if (fence.Value != 0)
            {
                RHI::GRHIApi->GetQueue(fence.QueueType)->WaitValue(fence.Value);
            }
        }

        void SetSourceInfo(LumenViewerDebugInfo& info, RenderGraphTextureRef texture, bool bSecondary = false)
        {
            if (!texture)
            {
                return;
            }
            const auto& desc = texture->GetDesc();
            (bSecondary ? info.SecondaryFormat : info.SourceFormat) = desc.Format;
            (bSecondary ? info.SecondarySize : info.SourceSize) = {desc.Width, desc.Height, desc.Depth};
        }

        RenderCore::RenderGraphTextureRef CreateTexture(RenderCore::RenderGraphBuilder& builder,
            const char* name, uint32_t width, uint32_t height, RHI::ERHIFormat format,
            RHI::ERHITextureCreateFlags usage, uint32_t mipLevels = 1)
        {
            RenderCore::RenderGraphTextureDesc desc;
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = mipLevels;
            desc.Format = format;
            desc.Usage = usage;
            return builder.CreateTexture(name, desc);
        }

        void AddCardScenePass(RenderGraphBuilder& builder, const Engine::SceneView& view, RenderGraphTextureRef color,
            const SurfaceCacheMaterialParameters& material, const SurfaceCacheLightingParameters& lighting,
            RenderGraphTextureRef previous, ELumenViewerCardView channel, bool bShowCardData, float cardExposureEV)
        {
            auto* vs = GShaderMap.GetShader<GIViewerCardSceneVS>(0);
            auto* ps = GShaderMap.GetShader<GIViewerCardScenePS>(0);
            if (!vs || !ps || material.CardCount == 0)
            {
                return;
            }

            const auto width = color->GetDesc().Width;
            const auto height = color->GetDesc().Height;
            auto* params = builder.AllocateParameter<GIViewerCardSceneParameters>();
            params->CardViewProjection = view.ViewProjectionMatrix;
            params->CardCameraPosition = {view.CameraWorldPos, 1.0f};
            params->CardChannel = static_cast<uint32_t>(channel);
            params->CardExposureEV = cardExposureEV;
            params->bShowCardData = bShowCardData ? 1u : 0u;
            params->HasPreviousBounce = previous != nullptr;
            params->Material = material;
            params->Lighting = lighting;
            // The material-only channels do not sample lighting. Bind existing textures for their inactive slots.
            if (!lighting.DirectRadiance)
            {
                params->Lighting.DirectRadiance = material.PositionCoverage;
                params->Lighting.IndirectRadiance = material.PositionCoverage;
            }
            params->PreviousBounce = previous ? previous : params->Lighting.IndirectRadiance;
            params->Targets.NumColorRenderTargets = 1;
            params->Targets[0].Texture = color;
            params->Targets[0].Action = ERenderTargetActions::Load_Store;
            // Cards show the capture representation even where the scene mesh covers the Card plane.
            params->Targets.DepthStencil.Texture = CreateTexture(builder, "LumenViewer.CardDepth", width, height,
                ERHIFormat::D32_Float, ERHITextureCreateFlag::DepthStencil);

            RHIGraphicsPipelineStateDesc desc;
            desc.ShaderStages.VertexShader = static_cast<RHIVertexShader*>(vs->GetRHIShader());
            desc.ShaderStages.FragmentShader = static_cast<RHIFragmentShader*>(ps->GetRHIShader());
            desc.VertexDescState = RHIPipelineStateCache::GetOrCreateVertexDescState({});
            RHIRasterizerStateDesc raster;
            raster.CullMode = ERHICullMode::None;
            desc.RasterizerState = RHIPipelineStateCache::GetOrCreateRasterizerState(raster);
            RHIDepthStencilStateDesc depth;
            depth.bDepthTestEnable = depth.bDepthWriteEnable = true;
            depth.DepthCompareOp = ERHICompareOp::Less;
            desc.DepthStencilState = RHIPipelineStateCache::GetOrCreateDepthStencilState(depth);
            RHIColorBlendStateDesc blend;
            blend.Attachments.resize(1);
            desc.ColorBlendState = RHIPipelineStateCache::GetOrCreateColorBlendState(blend);
            desc.AttachmentDesc.ColorAttachmentCount = 1;
            desc.AttachmentDesc.ColorAttachments[0].Format = color->GetDesc().Format;
            desc.AttachmentDesc.ColorAttachments[0].Actions = ERenderTargetActions::Load_Store;
            desc.AttachmentDesc.bEnableDepth = true;
            desc.AttachmentDesc.DepthStencilFormat = ERHIFormat::D32_Float;
            desc.AttachmentDesc.DepthActions = ERenderTargetActions::Clear_Store;
            auto* pipeline = RHIPipelineStateCache::GetOrCreateGraphicsPipelineState(desc);
            const uint32_t vertexCount = material.CardCount * 6;
            builder.AddPass("LumenViewer.MeshCards", GIViewerCardSceneParameters::GetMetaData(), params, EPassFlag::Graphic,
                [=](RHICommandListBase& list)
            {
                auto& cmd = static_cast<RHIGraphicCommandList&>(list);
                cmd.SetGraphicPipelineState(pipeline);
                RHIRenderPassInfo pass;
                pass.RenderTargets = params->Targets.GetBoundRenderTarget();
                pass.RenderTargets.DepthStencil.ClearBinding.Depth = 1.0f;
                pass.RenderArea = {0, 0, width, height};
                cmd.BeginRenderPass(pass);
                cmd.SetViewport(0, 0, width, height, 0, 1);
                cmd.SetScissor(0, 0, width, height);
                SetShaderParameters(cmd, vs, params);
                SetShaderParameters(cmd, ps, params);
                cmd.Draw(vertexCount);
                cmd.EndRenderPass();
            });
        }

        bool NeedsScreenProbe(ELumenViewerMode mode)
        {
            return mode == ELumenViewerMode::ProbePlacement ||
                mode == ELumenViewerMode::ProbeRayDirections ||
                mode == ELumenViewerMode::ProbeHitRatio ||
                mode == ELumenViewerMode::ProbeRadiance ||
                mode == ELumenViewerMode::ProbeWorldCacheHits || mode == ELumenViewerMode::ProbeTraceSource;
        }

        bool NeedsProbeFilter(ELumenViewerMode mode)
        {
            return mode == ELumenViewerMode::IndirectDiffuse ||
                (mode >= ELumenViewerMode::ProbeRawDiffuse && mode <= ELumenViewerMode::ProbeReprojectionError) ||
                (mode >= ELumenViewerMode::ProbeHistoryLength && mode <= ELumenViewerMode::ProbeComposite);
        }

        EScreenProbeFilterView GetProbeFilterView(ELumenViewerMode mode)
        {
            switch (mode)
            {
            case ELumenViewerMode::ProbeRawDiffuse: return EScreenProbeFilterView::Raw;
            case ELumenViewerMode::ProbeTemporalDiffuse: return EScreenProbeFilterView::Temporal;
            case ELumenViewerMode::ProbeHistoryValidity: return EScreenProbeFilterView::HistoryValidity;
            case ELumenViewerMode::ProbeHistoryWeight: return EScreenProbeFilterView::HistoryWeight;
            case ELumenViewerMode::ProbeReprojectionError: return EScreenProbeFilterView::ReprojectionError;
            case ELumenViewerMode::ProbeHistoryLength: return EScreenProbeFilterView::HistoryLength;
            case ELumenViewerMode::ProbeVariance: return EScreenProbeFilterView::Variance;
            default: return EScreenProbeFilterView::Spatial;
            }
        }

        bool SameInstances(const std::vector<SurfaceCacheMeshInstance>& a, const std::vector<SurfaceCacheMeshInstance>& b)
        {
            return std::ranges::equal(a, b, [](const auto& lhs, const auto& rhs)
            {
                return lhs.InstanceID == rhs.InstanceID && lhs.RenderData == rhs.RenderData &&
                    std::ranges::equal(lhs.LocalToWorld.Elements, rhs.LocalToWorld.Elements) && lhs.Materials == rhs.Materials;
            });
        }
    }

    GIViewerRenderer::GIViewerRenderer()
        : m_State(std::make_unique<GIViewerRendererState>())
    {
    }

    GIViewerRenderer::~GIViewerRenderer()
    {
        Reset(m_State ? m_State->LastOutput : nullptr);
    }

    void GIViewerRenderer::Reset(RenderCore::RenderTexture* lastOutput)
    {
        if (!m_State)
        {
            return;
        }

        WaitForTexture(lastOutput ? lastOutput : m_State->LastOutput);
        m_State->Inspection.Reset();
        m_State->DebugInfo = {};
        m_State->HardwareScene.reset();
        m_State->bHardwareActive = false;
        m_State->ProbeFilter.reset();
        m_State->LightingEnvironment = nullptr;
        m_State->HistoryEnvironment = nullptr;
        m_State->WorldCache.reset();
        m_State->Voxels.reset();
        m_State->Environment = nullptr;
        m_State->Radiosity.reset();
        m_State->Lights.clear();
        if (m_State->Lighting)
        {
            m_State->Lighting->Release();
            m_State->Lighting.reset();
        }
        if (m_State->Material)
        {
            m_State->Material->Release();
            m_State->Material.reset();
        }

        m_State->CachedScene = nullptr;
        m_State->LastOutput = nullptr;
        m_State->bCaptureScheduled = false;
    }

    bool GIViewerRenderer::AddPasses(RenderCore::RenderGraphBuilder& builder, Engine::SceneInterface* sceneInterface,
        const Engine::SceneView& sourceView, RenderCore::RenderTexture* output, ELumenViewerMode mode,
        bool bShowCardData, ELumenViewerCardView cardView, float cardExposureEV,
        const LumenViewerRadiositySettings& radiositySettings, const LumenViewerWorldCacheSettings& worldCacheSettings, bool bUseHardwareTracing,
        const LumenViewerDenoiserSettings& denoiser, std::optional<Core::UInt2> inspectPixel, bool bProbeOverlay, bool bProbeOverlayNormal)
    {
        m_State->Inspection.Begin();
        m_State->DebugInfo = {};
        if (!sceneInterface || !output || !output->GetRHI())
        {
            return false;
        }

        auto* scene = dynamic_cast<Scene*>(sceneInterface);
        if (!scene)
        {
            return false;
        }

        const auto& outputDesc = output->GetRHI()->GetDesc();
        if (outputDesc.Width == 0 || outputDesc.Height == 0 || outputDesc.Format != RHI::ERHIFormat::R32G32B32A32_Float)
        {
            return false;
        }

        if (m_State->CachedScene && m_State->CachedScene != scene)
        {
            Reset(output);
        }

        m_State->LastOutput = output;
        auto& info = m_State->DebugInfo;
        const auto initDebugInfo = [&]
        {
            info.OutputFormat = outputDesc.Format;
            info.RenderSize = {outputDesc.Width, outputDesc.Height};
        };
        initDebugInfo();
        m_State->bHardwareActive = false;
        const bool bFiltering = NeedsProbeFilter(mode);
        if (!bFiltering && m_State->ProbeFilter)
        {
            m_State->ProbeFilter->Invalidate();
        }
        Engine::SceneView view = sourceView;
        view.Viewport = {0, 0, static_cast<int>(outputDesc.Width), static_cast<int>(outputDesc.Height)};
        view.RenderTargetWidth = static_cast<float>(outputDesc.Width);
        view.RenderTargetHeight = static_cast<float>(outputDesc.Height);
        view.DrawExtensions.clear();
        const float aspect = static_cast<float>(outputDesc.Width) / static_cast<float>(outputDesc.Height);
        view.ProjectionMatrix(0, 0) = view.ProjectionMatrix(1, 1) / aspect;
        view.ViewProjectionMatrix = view.ProjectionMatrix * view.ViewMatrix;
        view.InvViewProjectionMatrix = Core::Inverse(view.ViewProjectionMatrix);

        Engine::SceneViewFamily views;
        views.Scene = scene;
        views.RenderTarget = nullptr;
        views.AddView(std::move(view));
        views.BuildAllViews();

        const auto color = builder.RegisterExternalTexture("LumenViewer.Output", output);
        const bool bPlacementOverlay = bProbeOverlay && mode == ELumenViewerMode::ProbePlacement &&
            scene->GetGPUResourceInfo().PrimitiveResourceInfo.PrimitiveCount != 0;
        auto sceneColor = bPlacementOverlay ? CreateTexture(builder, "LumenViewer.PlacementBackground", outputDesc.Width, outputDesc.Height,
            outputDesc.Format, ERHITextureCreateFlag::RenderTarget | ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::UAV) : color;
        const bool bReflectionView = mode >= ELumenViewerMode::ReflectionComposite && mode <= ELumenViewerMode::ReflectionHitInstance;
        auto instances = bReflectionView ? SurfaceCacheMaterial::GatherSceneInstances(*scene) : std::vector<SurfaceCacheMeshInstance>{};
        const bool bReflections = bReflectionView && !instances.empty();
        const bool bProbeComposite = mode == ELumenViewerMode::ProbeComposite &&
            scene->GetGPUResourceInfo().PrimitiveResourceInfo.PrimitiveCount != 0;
        const auto depthUsage = RHI::ERHITextureCreateFlag::DepthStencil | RHI::ERHITextureCreateFlag::ShaderResource;
        const auto depth = CreateTexture(builder, "LumenViewer.Depth", outputDesc.Width, outputDesc.Height,
            RHI::ERHIFormat::D32_Float, depthUsage);
        const uint32_t maxMipLevel = std::max(1u, static_cast<uint32_t>(std::log2(std::max(outputDesc.Width, outputDesc.Height))));
        const auto pyramidUsage = RHI::ERHITextureCreateFlag::ShaderResource | RHI::ERHITextureCreateFlag::UAV;
        const auto depthPyramid = bReflections || bProbeComposite ? nullptr : CreateTexture(builder, "LumenViewer.DepthPyramid", outputDesc.Width,
            outputDesc.Height, RHI::ERHIFormat::R32_Float, pyramidUsage, maxMipLevel);

        const auto gbufferInfo = CreateGBufferInfo({});
        std::vector<RenderCore::RenderGraphTextureRef> gbuffers;
        gbuffers.reserve(gbufferInfo.NumTargets);
        for (int index = 0; index < gbufferInfo.NumTargets; ++index)
        {
            const auto usage = RHI::ERHITextureCreateFlag::RenderTarget | RHI::ERHITextureCreateFlag::ShaderResource;
            gbuffers.push_back(CreateTexture(builder, ("LumenViewer.GBuffer" + std::to_string(index)).c_str(),
                outputDesc.Width, outputDesc.Height, gbufferInfo.Targets[index].TargetFormat, usage));
        }

        Engine::LocalVertexFactoryInstanceManager::Get().BeginUpdateGPUResources();
        auto sceneRenderer = std::make_shared<DefferedSceneRenderer>();
        sceneRenderer->Scene = scene;
        sceneRenderer->Views = &views;
        sceneRenderer->SceneTextures.SceneColor = sceneColor;
        sceneRenderer->SceneTextures.SceneDepth = depth;
        sceneRenderer->SceneTextures.SceneDepthPyramid = depthPyramid;
        sceneRenderer->SceneTextures.GBufferA = gbuffers[0];
        sceneRenderer->SceneTextures.GBufferB = gbuffers[1];
        sceneRenderer->SceneTextures.GBufferC = gbuffers[2];
        sceneRenderer->SceneTextures.GBufferD = gbuffers[3];
        sceneRenderer->BuildSceneLightShadowMap(scene, builder);
        sceneRenderer->UploadShadowMapInfo(scene, builder);
        RenderCore::RenderGraphTextureRef reflectionBase = nullptr;
        RenderCore::RenderGraphTextureRef probeBase = nullptr;
        if (bReflections)
        {
            reflectionBase = sceneRenderer->BuildWithDeferredSpecular(builder);
        }
        else if (bProbeComposite)
        {
            probeBase = sceneRenderer->BuildLightingOnly(builder);
        }
        else
        {
            sceneRenderer->BuildScreenSpacePreview(builder);
        }
        Engine::LocalVertexFactoryInstanceManager::Get().UpdateGPUResources();
        scene->UpdateGlobalDistanceFieldIfNeeded();

        if (bReflections && !reflectionBase)
        {
            return false;
        }

        if (mode == ELumenViewerMode::Scene)
        {
            if (inspectPixel)
            {
                m_State->Inspection.Capture(builder, color, depth, *inspectPixel, mode);
            }
            return true;
        }

        if (!bReflectionView)
        {
            instances = SurfaceCacheMaterial::GatherSceneInstances(*scene);
        }
        std::ranges::sort(instances, {}, &SurfaceCacheMeshInstance::InstanceID);
        if (m_State->Material && !SameInstances(m_State->Material->GetInstances(), instances))
        {
            // Reset waits for the old preview before invalidating resources. Geometry can keep its BLAS.
            auto hardwareScene = std::move(m_State->HardwareScene);
            Reset(output);
            m_State->HardwareScene = std::move(hardwareScene);
            m_State->LastOutput = output;
            initDebugInfo();
        }
        if (!m_State->Material)
        {
            if (instances.empty())
            {
                return false;
            }

            m_State->Material = std::make_unique<SurfaceCacheMaterial>();
            m_State->Material->Initialize(instances);
            m_State->Lighting = std::make_unique<SurfaceCacheDirectLighting>();
            m_State->Lighting->Initialize(*m_State->Material);
            m_State->CachedScene = scene;
        }

        SurfaceCacheMaterialParameters material;
        if (!m_State->bCaptureScheduled)
        {
            material = m_State->Material->AddCapturePasses(builder);
            m_State->bCaptureScheduled = true;
        }
        else
        {
            material = m_State->Material->Register(builder);
        }

        const bool bScreenProbe = NeedsScreenProbe(mode) || bFiltering;
        if ((bScreenProbe || bReflections) && bUseHardwareTracing && GIRayTracingScene::IsSupported())
        {
            if (!m_State->HardwareScene)
            {
                m_State->HardwareScene = std::make_unique<GIRayTracingScene>();
            }
            m_State->bHardwareActive = m_State->HardwareScene->Update(instances);
        }
        const bool bCardScene = mode == ELumenViewerMode::MeshCards;
        const bool bCardLighting = bCardScene && bShowCardData && cardView >= ELumenViewerCardView::DirectLighting;
        const bool bCardRadiosity = bCardLighting && cardView != ELumenViewerCardView::DirectLighting;
        const bool bWorldCacheView = mode == ELumenViewerMode::WorldProbeAtlas;
        const bool bVoxelView = mode == ELumenViewerMode::VoxelLightingSlice;
        const bool bTraceReflectionHardware = bReflections && m_State->bHardwareActive;
        SurfaceCachePunctualLightParameters hardwareLights{};
        SurfaceCacheHemisphereParameters skyVisibility{};
        const auto& lightResources = scene->GetGPUResourceInfo().LightResourceInfo;
        auto* environment = lightResources.IBLDiffuseTexture ? lightResources.IBLSpecularTexture : nullptr;
        bool bLightingChanged = false;
        if (bScreenProbe || bCardLighting || bWorldCacheView || bVoxelView || bReflections)
        {
            const auto lights = SurfaceCacheDirectLighting::GatherSceneLights(*scene);
            if (!m_State->Lighting->IsValidFor(*m_State->Material) || lights != m_State->Lights || environment != m_State->LightingEnvironment)
            {
                auto* skyMap = environment ? builder.RegisterExternalTexture("IBLSpecularTexture", environment) : nullptr;
                m_State->Lighting->AddUpdatePasses(builder, *m_State->Material, lights,
                    bTraceReflectionHardware ? &hardwareLights : nullptr, skyMap, &skyVisibility);
                m_State->LightingEnvironment = environment;
                bLightingChanged = true;
                m_State->Lights = lights;
                if (m_State->Radiosity)
                {
                    m_State->Radiosity->Invalidate();
                }
                if (m_State->WorldCache)
                {
                    m_State->WorldCache->Invalidate();
                }
            }
        }
        if (m_State->Radiosity && radiositySettings.bRestart)
        {
            m_State->Radiosity->Invalidate();
        }
        if (m_State->WorldCache && radiositySettings.bRestart)
        {
            m_State->WorldCache->Invalidate();
        }

        if (bCardScene && !bCardRadiosity)
        {
            const auto lighting = bCardLighting ? m_State->Lighting->Register(builder, *m_State->Material) :
                SurfaceCacheLightingParameters{};
            AddCardScenePass(builder, views.GetViews().front(), color, material, lighting, nullptr, cardView,
                bShowCardData, cardExposureEV);
            const auto source = cardView == ELumenViewerCardView::DirectLighting ? lighting.DirectRadiance :
                cardView == ELumenViewerCardView::Coverage ? material.PositionCoverage :
                cardView == ELumenViewerCardView::WorldNormal || cardView == ELumenViewerCardView::Roughness ?
                    material.NormalRoughness : material.BaseColorMetallic;
            SetSourceInfo(info, source);
            if (material.CardCount != 0)
            {
                info.TileSize = m_State->Material->GetCards().front().Tile.Z;
            }
            if (inspectPixel)
            {
                m_State->Inspection.CaptureCard(builder, color, views.GetViews().front(), *inspectPixel, material, lighting,
                    nullptr, cardView, bShowCardData);
            }
            return true;
        }

        if (!bScreenProbe && !bCardRadiosity && !bWorldCacheView && !bVoxelView && !bReflections)
        {
            return true;
        }

        const auto direct = m_State->Lighting->Register(builder, *m_State->Material);
        const bool bUseRadiosity = bCardRadiosity || radiositySettings.bEnabled;
        if (bUseRadiosity && !m_State->Radiosity)
        {
            m_State->Radiosity = std::make_unique<SurfaceCacheRadiosity>();
        }
        const bool bRadiosityAdvances = bUseRadiosity && (radiositySettings.bStep || (!radiositySettings.bPaused &&
            m_State->Radiosity->GetIteration() < radiositySettings.IterationLimit));
        if (bRadiosityAdvances)
        {
            m_State->Radiosity->AddIteration(builder, material, direct, &skyVisibility);
        }
        if (bCardRadiosity)
        {
            const auto lighting = m_State->Radiosity->Register(builder, direct);
            const auto previous = cardView == ELumenViewerCardView::IterationDelta ?
                m_State->Radiosity->RegisterPreviousAtlas(builder) : nullptr;
            AddCardScenePass(builder, views.GetViews().front(), color, material, lighting, previous, cardView,
                bShowCardData, cardExposureEV);
            SetSourceInfo(info, lighting.IndirectRadiance);
            if (cardView == ELumenViewerCardView::TotalLighting)
            {
                SetSourceInfo(info, lighting.DirectRadiance, true);
            }
            info.TileSize = lighting.RadiosityTileSize;
            if (inspectPixel)
            {
                m_State->Inspection.CaptureCard(builder, color, views.GetViews().front(), *inspectPixel, material, lighting,
                    previous, cardView, bShowCardData);
            }
            return true;
        }

        ScreenProbeGatherPassInput probeInput;
        probeInput.HardwareScene = m_State->bHardwareActive ? m_State->HardwareScene.get() : nullptr;
        probeInput.GBufferA = gbuffers[0];
        probeInput.GBufferB = gbuffers[1];
        probeInput.GBufferC = gbuffers[2];
        probeInput.Depth = depth;
        probeInput.InvViewProj = views.GetViews().front().InvViewProjectionMatrix;
        probeInput.CameraPosition = views.GetViews().front().CameraWorldPos;
        BuildEvnIBLLightParameters(scene, builder, probeInput.Environment);
        probeInput.bHasEnvironment = environment != nullptr;
        probeInput.bIncludeSky = probeInput.bHasEnvironment;
        const auto inspectProbes = [&](const ScreenProbeGatherOutput& probes, const ScreenProbeFilterOutput* filter = nullptr)
        {
            info.ProbeGrid = probes.ProbeGridSize;
            info.TileSize = probeInput.TileSize;
            info.RaysPerProbe = probes.RayCount;
            info.SamplePhase = probeInput.SamplePhase;
            if (inspectPixel)
            {
                m_State->Inspection.Capture(builder, color, depth, *inspectPixel, mode, &probes, probeInput.TileSize, filter);
            }
        };
        const auto lighting = bUseRadiosity ? m_State->Radiosity->Register(builder, direct) : direct;
        WorldRadianceCacheParameters worldCache{};
        VoxelLightingParameters voxels{};
        const bool bUseVoxels = bScreenProbe && worldCacheSettings.bEnabled && worldCacheSettings.bVoxelEnabled;
        if (bWorldCacheView || bVoxelView || worldCacheSettings.bEnabled)
        {
            if (!m_State->WorldCache)
            {
                m_State->WorldCache = std::make_unique<WorldRadianceCache>();
            }
            if (m_State->Environment != environment || m_State->bWorldCacheUsesRadiosity != bUseRadiosity)
            {
                m_State->WorldCache->Invalidate();
                m_State->Environment = environment;
                m_State->bWorldCacheUsesRadiosity = bUseRadiosity;
            }
            worldCache = m_State->WorldCache->Update(builder, probeInput.CameraPosition,
                uint32_t(std::clamp(worldCacheSettings.UpdateBudget, 0, 128)), material, lighting,
                probeInput.Environment, probeInput.bHasEnvironment, probeInput.bIncludeSky);
            if (bVoxelView || bUseVoxels)
            {
                if (!m_State->Voxels)
                {
                    m_State->Voxels = std::make_unique<VoxelLighting>();
                }
                voxels = m_State->Voxels->Update(builder, worldCache);
                if (bVoxelView)
                {
                    info.Slice = static_cast<uint32_t>(std::clamp(worldCacheSettings.VoxelSlice, 0, int(voxels.VoxelGridSize) - 1));
                    info.Spacing.X = voxels.VoxelSpacing;
                    info.UpdatedProbes = m_State->WorldCache->GetUpdatedProbeCount();
                    SetSourceInfo(info, voxels.VoxelRadiance);
                    AddVoxelLightingDebugPass(builder, worldCache, voxels, color, info.Slice);
                    if (inspectPixel)
                    {
                        m_State->Inspection.CaptureWorld(builder, color, *inspectPixel, worldCache, &voxels, info.Slice);
                    }
                    return true;
                }
                probeInput.Voxels = &voxels;
            }
            else if (m_State->Voxels)
            {
                // The source continues to scroll and refresh in modes that don't consume voxels.
                m_State->Voxels->Invalidate();
            }
            if (bWorldCacheView)
            {
                SetSourceInfo(info, worldCache.WorldRadianceAtlas);
                info.DirectionSize = worldCache.DirectionSize;
                info.ProbeGrid = {worldCache.GridSize, worldCache.GridSize};
                info.Spacing = worldCache.CellSize;
                info.UpdatedProbes = m_State->WorldCache->GetUpdatedProbeCount();
                AddWorldRadianceDebugPass(builder, worldCache, color);
                if (inspectPixel)
                {
                    m_State->Inspection.CaptureWorld(builder, color, *inspectPixel, worldCache, nullptr, 0);
                }
                return true;
            }
            probeInput.WorldCache = &worldCache;
        }
        if (reflectionBase)
        {
            auto previewView = views.GetViews().front();
            ReflectionsInput reflections;
            reflections.GBuffer.GBufferA = gbuffers[0];
            reflections.GBuffer.GBufferB = gbuffers[1];
            reflections.GBuffer.GBufferC = gbuffers[2];
            reflections.GBuffer.Depth = depth;
            reflections.GBuffer.PointSampler = RenderCore::GlobalNearestSampler.get();
            reflections.DeferredColor = reflectionBase;
            reflections.Output = color;
            reflections.ViewProjection = previewView.ViewProjectionMatrix;
            reflections.InverseViewProjection = previewView.InvViewProjectionMatrix;
            reflections.CameraPosition = previewView.CameraWorldPos;
            reflections.Environment = probeInput.Environment;
            reflections.bHasEnvironment = probeInput.bHasEnvironment;
            reflections.WorldCache = probeInput.WorldCache;
            reflections.HardwareScene = probeInput.HardwareScene;
            if (bTraceReflectionHardware)
            {
                if (!bLightingChanged)
                {
                    hardwareLights = m_State->Lighting->RegisterPunctualLights(builder);
                }
                reflections.HardwareLights = &hardwareLights;
            }
            const auto reflectionView = static_cast<EReflectionView>(uint32_t(mode) - uint32_t(ELumenViewerMode::ReflectionComposite));
            const auto reflected = AddReflectionView(builder, reflections, material, lighting, reflectionView);
            if (reflectionView == EReflectionView::Composite && environment)
            {
                AddDrawSkyBoxPass(builder, environment, color, depth, previewView);
            }
            SetSourceInfo(info, reflected.ScreenHit);
            if (mode == ELumenViewerMode::ReflectionRoughness)
            {
                SetSourceInfo(info, gbuffers[1]);
            }
            if (inspectPixel)
            {
                m_State->Inspection.CaptureReflection(builder, color, *inspectPixel, mode, reflected, reflections.GBuffer);
            }
            return true;
        }
        if (bFiltering)
        {
            if (!m_State->ProbeFilter)
            {
                m_State->ProbeFilter = std::make_unique<ScreenProbeFilter>();
            }
            if (bLightingChanged || radiositySettings.bRestart || m_State->HistoryEnvironment != environment ||
                m_State->bHistoryUsesRadiosity != bUseRadiosity || m_State->bHistoryUsesWorldCache != worldCacheSettings.bEnabled ||
                m_State->bHistoryUsesHardware != m_State->bHardwareActive || m_State->bHistoryUsesVoxels != bUseVoxels)
            {
                m_State->ProbeFilter->Invalidate();
                m_State->HistoryEnvironment = environment;
                m_State->bHistoryUsesRadiosity = bUseRadiosity;
                m_State->bHistoryUsesWorldCache = worldCacheSettings.bEnabled;
                m_State->bHistoryUsesHardware = m_State->bHardwareActive;
                m_State->bHistoryUsesVoxels = bUseVoxels;
            }
            probeInput.SamplePhase = m_State->ProbeFilter->GetSamplePhase();
            auto probes = AddScreenProbeGatherPasses(builder, material, lighting, probeInput);
            const auto& previewView = views.GetViews().front();
            ScreenProbeFilterInput filter;
            filter.RawGI = probes.IndirectDiffuse;
            filter.Output = color;
            filter.SceneColor = probeBase;
            filter.GBuffer.GBufferA = probeInput.GBufferA;
            filter.GBuffer.GBufferB = probeInput.GBufferB;
            filter.GBuffer.GBufferC = probeInput.GBufferC;
            filter.GBuffer.Depth = probeInput.Depth;
            filter.GBuffer.PointSampler = RenderCore::GlobalNearestSampler.get();
            filter.ViewProjection = previewView.ViewProjectionMatrix;
            filter.InverseViewProjection = previewView.InvViewProjectionMatrix;
            filter.CameraPosition = previewView.CameraWorldPos;
            filter.bUseVariance = denoiser.bUseVariance || mode == ELumenViewerMode::ProbeVariance;
            filter.SpatialIterations = static_cast<uint32_t>(std::clamp(denoiser.SpatialIterations, 1, 4));
            if (bRadiosityAdvances || (probeInput.WorldCache && m_State->WorldCache->GetUpdatedProbeCount() != 0))
            {
                filter.HistoryWeightLimit = 0.72f;
            }
            const auto filtered = AddProbeFilterView(builder, *m_State->ProbeFilter, filter, GetProbeFilterView(mode));
            if (probeBase && environment)
            {
                auto skyView = previewView;
                AddDrawSkyBoxPass(builder, environment, color, depth, skyView);
            }
            SetSourceInfo(info, probes.IndirectDiffuse);
            inspectProbes(probes, &filtered);
            return true;
        }
        const bool bViewerProbeView = bPlacementOverlay ||
            (mode >= ELumenViewerMode::ProbeRayDirections && mode <= ELumenViewerMode::ProbeRadiance);
        const auto probes = AddScreenProbeGatherPasses(builder, material, lighting, probeInput);
        if (bViewerProbeView)
        {
            if (!AddProbeOverlayPass(builder, probes, probeInput.TileSize, bPlacementOverlay ? sceneColor : probes.IndirectDiffuse,
                color, mode, bProbeOverlayNormal))
            {
                return false;
            }
        }
        else
        {
            const auto viewMode = mode == ELumenViewerMode::ProbePlacement ? EProbeDebugView::Placement :
                mode == ELumenViewerMode::ProbeWorldCacheHits ? EProbeDebugView::CacheSource : EProbeDebugView::TraceSource;
            AddProbeDebugPass(builder, probes, probeInput.TileSize, color, viewMode);
        }
        inspectProbes(probes);
        return true;
    }

    uint32_t GIViewerRenderer::GetSurfaceCardCount() const
    {
        return m_State->Material ? static_cast<uint32_t>(m_State->Material->GetCards().size()) : 0;
    }

    LumenViewerRayTracingInfo GIViewerRenderer::GetRayTracingInfo() const
    {
        const auto* scene = m_State->HardwareScene.get();
        return {scene ? scene->GetBLASCount() : 0u, scene ? scene->GetInstanceCount() : 0u,
            scene ? scene->GetTLASRevision() : 0u, GIRayTracingScene::IsSupported(), m_State->bHardwareActive};
    }

    uint32_t GIViewerRenderer::GetRadiosityIteration() const
    {
        return m_State->Radiosity ? m_State->Radiosity->GetIteration() : 0;
    }

    const LumenViewerDebugInfo& GIViewerRenderer::GetDebugInfo() const
    {
        return m_State->DebugInfo;
    }

    const LumenViewerDebugSample* GIViewerRenderer::GetDebugSample() const
    {
        return m_State->Inspection.GetSample();
    }

    void GIViewerRenderer::EndDebugFrame()
    {
        m_State->Inspection.End();
    }
}
