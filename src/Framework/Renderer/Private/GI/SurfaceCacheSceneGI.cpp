#include "SurfaceCacheSceneGI.h"
#include "../Scene.h"
#include "GlobalShader.h"
#include "Log.h"
#include "RHIApi.h"
#include "RHIPipelineStateCache.h"
#include "SceneView.h"
#include <algorithm>
#include <stdexcept>

namespace Renderer
{
    using namespace RenderCore;
    using namespace RHI;

    namespace
    {
        BEGIN_SHADER_PARAMETER_STRUCT(SceneIndirectLightingCompositeParameters)
            SHADER_PARAMETER(Core::UInt2, ViewOffset)
            SHADER_PARAMETER(Core::UInt2, ViewSize)
            SHADER_PARAMETER(uint32_t, bAddIndirect)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D, BaseLighting)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D, IndirectDiffuse)
            SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, SceneOutput)
        END_SHADER_PARAMETER_STRUCT(SceneIndirectLightingCompositeParameters)

        class SceneIndirectLightingCompositeCS : public GlobalShader
        {
        public:
            DECLARE_GLOBAL_SHADER_TYPE(SceneIndirectLightingCompositeCS)
            static const ShaderParametersMetadata* GetShaderParameterMetadata()
            {
                return SceneIndirectLightingCompositeParameters::GetMetaData();
            }
        };

        IMPLEMENT_GLOBAL_SHADER_TYPE(SceneIndirectLightingCompositeCS, "SceneIndirectLightingCompositeCS",
            "/GI/SceneIndirectLightingCompositeCS.sf", "MainCS", ERHIShaderFrequency::Compute);
    }

    SurfaceCacheSceneGI::~SurfaceCacheSceneGI()
    {
        WaitForLastUse();
    }

    void SurfaceCacheSceneGI::WaitForLastUse()
    {
        if (m_LastUse.Value)
        {
            GRHIApi->GetQueue(m_LastUse.QueueType)->WaitValue(m_LastUse.Value);
            m_LastUse = {};
        }
    }

    RenderGraphTextureRef SurfaceCacheSceneGI::AddPasses(RenderGraphBuilder& builder, Scene& scene,
        const Engine::SceneView& view, const GBufferInputParameters& gbuffer)
    {
        const auto& desc = gbuffer.Depth->GetDesc();
        const auto& viewport = view.Viewport;
        if (desc.Width == 0 || desc.Height == 0 || viewport.X != 0 || viewport.Y != 0 ||
            viewport.Width != static_cast<int>(desc.Width) || viewport.Height != static_cast<int>(desc.Height))
        {
            return nullptr;
        }

        auto instances = SurfaceCacheMaterial::GatherSceneInstances(scene);
        std::ranges::sort(instances, {}, &SurfaceCacheMeshInstance::InstanceID);
        const bool bCaptureChanged = instances != m_Material.GetInstances();
        const Core::UInt2 size{desc.Width, desc.Height};
        if (bCaptureChanged || size != m_FilterSize)
        {
            WaitForLastUse();
            m_Filter.Invalidate();
            m_FilterSize = size;
        }
        if (bCaptureChanged)
        {
            m_Radiosity.reset();
            m_WorldCache.Invalidate();
            m_DirectLighting.Release();
            m_Material.Release();
            if (instances.empty())
            {
                return nullptr;
            }

            try
            {
                m_Material.Initialize(instances, 32);
                m_DirectLighting.Initialize(m_Material);
            }
            catch (const std::invalid_argument& error)
            {
                m_DirectLighting.Release();
                m_Material.Release();
                if (!m_bReportedInvalidCapture)
                {
                    LOG_WARN("Surface Cache GI capture unavailable: %s", error.what());
                    m_bReportedInvalidCapture = true;
                }
                return nullptr;
            }
            m_bReportedInvalidCapture = false;
        }
        if (!m_Material.GetBaseColorAtlas())
        {
            return nullptr;
        }

        const auto material = bCaptureChanged ? m_Material.AddCapturePasses(builder) : m_Material.Register(builder);
        const auto lights = SurfaceCacheDirectLighting::GatherSceneLights(scene);
        const bool bUpdateLighting = !m_DirectLighting.IsValidFor(m_Material) || lights != m_Lights;
        SurfaceCacheLightingParameters direct;
        if (bUpdateLighting)
        {
            WaitForLastUse(); // The update overwrites the shadow slices read by the previous graph.
            direct = m_DirectLighting.AddUpdatePasses(builder, m_Material, lights);
            m_Lights = lights;
            if (m_Radiosity)
            {
                m_Radiosity->Invalidate();
            }
            m_WorldCache.Invalidate();
            m_Filter.Invalidate();
        }
        else
        {
            direct = m_DirectLighting.Register(builder, m_Material);
        }

        if (!m_Radiosity)
        {
            m_Radiosity = std::make_unique<SurfaceCacheRadiosity>();
        }
        constexpr uint32_t radiosityIterationLimit = 8;
        const bool bAdvanceRadiosity = m_Radiosity->GetIteration() < radiosityIterationLimit;
        if (bAdvanceRadiosity)
        {
            m_Radiosity->AddIteration(builder, material, direct);
        }
        const auto lighting = m_Radiosity->Register(builder, direct);

        ScreenProbeGatherPassInput probes;
        probes.GBufferA = gbuffer.GBufferA;
        probes.GBufferB = gbuffer.GBufferB;
        probes.GBufferC = gbuffer.GBufferC;
        probes.Depth = gbuffer.Depth;
        probes.InvViewProj = view.InvViewProjectionMatrix;
        probes.CameraPosition = view.CameraWorldPos;
        probes.TileSize = 16;
        probes.SamplePhase = m_Filter.GetSamplePhase();
        probes.bIncludeSky = false; // The base lighting already applies environment IBL.
        probes.bWriteDefaultDebug = false;
        BuildEvnIBLLightParameters(&scene, builder, probes.Environment);
        constexpr uint32_t worldProbeBudget = 16;
        const auto world = m_WorldCache.Update(builder, probes.CameraPosition, worldProbeBudget, material,
            lighting, probes.Environment, probes.bHasEnvironment, probes.bIncludeSky);
        probes.WorldCache = &world;
        const auto gathered = AddScreenProbeGatherPasses(builder, material, lighting, probes);

        auto filteredDesc = gathered.IndirectDiffuse->GetDesc();
        auto* filtered = builder.CreateTexture("SceneGI.FilteredIndirectDiffuse", filteredDesc);
        ScreenProbeFilterInput filter;
        filter.RawGI = gathered.IndirectDiffuse;
        filter.Output = filtered;
        filter.GBuffer = gbuffer;
        filter.GBuffer.PointSampler = GlobalNearestSampler.get();
        filter.ViewProjection = view.ViewProjectionMatrix;
        filter.InverseViewProjection = view.InvViewProjectionMatrix;
        filter.CameraPosition = view.CameraWorldPos;
        if (bAdvanceRadiosity || m_WorldCache.GetUpdatedProbeCount() != 0)
        {
            filter.HistoryWeightLimit = 0.72f;
        }
        m_Filter.AddPasses(builder, filter);
        return filtered;
    }

    void AddIndirectLightingCompositePass(RenderGraphBuilder& builder, const Engine::SceneView& view,
        RenderGraphTextureRef baseColor, RenderGraphTextureRef indirect, RenderGraphTextureRef output)
    {
        auto* shader = GShaderMap.GetShader<SceneIndirectLightingCompositeCS>(0);
        auto* compute = shader ? dynamic_cast<RHIComputeShader*>(shader->GetRHIShader()) : nullptr;
        if (!compute)
        {
            throw std::runtime_error("Scene indirect lighting composite shader is unavailable");
        }
        RHIComputePipelineStateDesc pipelineDesc;
        pipelineDesc.ComputeShader = compute;
        auto* pipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(pipelineDesc);

        auto* params = builder.AllocateParameter<SceneIndirectLightingCompositeParameters>();
        params->ViewOffset = {static_cast<uint32_t>(view.Viewport.X), static_cast<uint32_t>(view.Viewport.Y)};
        params->ViewSize = {static_cast<uint32_t>(view.Viewport.Width), static_cast<uint32_t>(view.Viewport.Height)};
        params->bAddIndirect = indirect ? 1u : 0u;
        params->BaseLighting = baseColor;
        params->IndirectDiffuse = indirect ? indirect : baseColor;
        RenderGraphTextureUAVDesc outputDesc{};
        outputDesc.Texture = output;
        outputDesc.Format = output->GetDesc().Format;
        params->SceneOutput = builder.CreateTextureUAV("SceneGI.Composite.UAV", outputDesc);
        builder.AddPass(indirect ? "SceneGI.Composite" : "SceneGI.CopyBaseLighting",
            SceneIndirectLightingCompositeParameters::GetMetaData(), params, EPassFlag::Compute,
            [pipeline, shader, params](RHICommandListBase& list)
            {
                auto& cmd = static_cast<RHIComputeCommandList&>(list);
                cmd.SetComputePipelineState(pipeline);
                SetShaderParameters(cmd, shader, params);
                cmd.Dispatch((params->ViewSize.X + 7) / 8, (params->ViewSize.Y + 7) / 8, 1);
            });
    }
}
