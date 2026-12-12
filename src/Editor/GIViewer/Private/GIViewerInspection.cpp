#include "GIViewerInspection.h"

#include "BVH.hpp"
#include "GlobalShader.h"
#include "RHIApi.h"
#include "RHIPipelineStateCache.h"
#include "GI/Reflections.h"
#include "GI/ScreenProbeFilter.h"
#include "GI/ScreenProbeGather.h"
#include "GI/VoxelLighting.h"
#include <algorithm>

namespace Editor
{
    using namespace Renderer;

    namespace
    {
        using namespace RHI;
        using namespace RenderCore;

        constexpr uint32_t HeaderWords = 9;
        constexpr uint32_t MaxWords = HeaderWords + LumenViewerDebugSample::MaxProbeRays * 2;

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerInspectWord)
            SHADER_PARAMETER(Core::Float4, Value)
        END_SHADER_PARAMETER_STRUCT(GIViewerInspectWord)

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerInspectParameters)
            SHADER_PARAMETER(Core::UInt2, InspectPixel)
            SHADER_PARAMETER(Core::UInt2, InspectSize)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, PreviewColor)
            SHADER_PARAMETER_RDG_RWSTRUCTURED_BUFFER(GIViewerInspectWord, InspectionOutput)
        END_SHADER_PARAMETER_STRUCT(GIViewerInspectParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerInspectPixelParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(GIViewerInspectParameters, Common)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, PreviewDepth)
        END_SHADER_PARAMETER_STRUCT(GIViewerInspectPixelParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerInspectProbeParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(GIViewerInspectParameters, Common)
            SHADER_PARAMETER(Core::UInt2, InspectGrid)
            SHADER_PARAMETER(uint32_t, InspectTileSize)
            SHADER_PARAMETER(uint32_t, InspectRayCount)
            SHADER_PARAMETER(uint32_t, InspectFilter)
            SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(ScreenProbeRecord, InspectProbes)
            SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheQuery, InspectQueries)
            SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(ScreenProbeRadianceRecord, InspectRadiance)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, InspectRaw)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, InspectTemporal)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, InspectGeometry)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, InspectMoments)
        END_SHADER_PARAMETER_STRUCT(GIViewerInspectProbeParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerInspectWorldParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(GIViewerInspectParameters, Common)
            SHADER_PARAMETER_STRUCT_REFERENCE(WorldRadianceCacheParameters, World)
        END_SHADER_PARAMETER_STRUCT(GIViewerInspectWorldParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerInspectVoxelParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(GIViewerInspectParameters, Common)
            SHADER_PARAMETER_STRUCT_REFERENCE(WorldRadianceCacheParameters, World)
            SHADER_PARAMETER_STRUCT_REFERENCE(VoxelLightingParameters, Voxels)
            SHADER_PARAMETER(uint32_t, InspectSlice)
        END_SHADER_PARAMETER_STRUCT(GIViewerInspectVoxelParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerInspectCardParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(GIViewerInspectParameters, Common)
            SHADER_PARAMETER_STRUCT_REFERENCE(SurfaceCacheMaterialParameters, Material)
            SHADER_PARAMETER_STRUCT_REFERENCE(SurfaceCacheLightingParameters, Lighting)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, InspectPreviousBounce)
            SHADER_PARAMETER(Core::Float4, InspectOrigin)
            SHADER_PARAMETER(Core::Float4, InspectDirection)
            SHADER_PARAMETER(uint32_t, InspectCardChannel)
            SHADER_PARAMETER(uint32_t, InspectShowCardData)
            SHADER_PARAMETER(uint32_t, InspectHasDirect)
            SHADER_PARAMETER(uint32_t, InspectHasPrevious)
        END_SHADER_PARAMETER_STRUCT(GIViewerInspectCardParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerInspectReflectionParameters)
            SHADER_PARAMETER_STRUCT_REFERENCE(GIViewerInspectParameters, Common)
            SHADER_PARAMETER_STRUCT_REFERENCE(GBufferInputParameters, GBuffer)
            SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, InspectScreenHit)
            SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheQuery, InspectReflectionQueries)
            SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheQueryResult, InspectReflectionHits)
            SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheLightingQueryResult, InspectHitLighting)
        END_SHADER_PARAMETER_STRUCT(GIViewerInspectReflectionParameters)

        BEGIN_SHADER_PARAMETER_STRUCT(GIViewerInspectReadbackParameters)
            RDG_BUFFER_ACCESS(Source, ERHIResourceAccess::TransferSrc)
        END_SHADER_PARAMETER_STRUCT(GIViewerInspectReadbackParameters)

        #define IMPLEMENT_INSPECT_SHADER(Name) \
            class Name##CS : public GlobalShader \
            { \
            public: \
                DECLARE_GLOBAL_SHADER_TYPE(Name##CS) \
                static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment&) {} \
                static const ShaderParametersMetadata* GetShaderParameterMetadata() { return Name##Parameters::GetMetaData(); } \
            }; \
            IMPLEMENT_GLOBAL_SHADER_TYPE(Name##CS, #Name "CS", "/editor/GIViewer/" #Name "CS.sf", "MainCS", ERHIShaderFrequency::Compute);

        IMPLEMENT_INSPECT_SHADER(GIViewerInspectPixel)
        IMPLEMENT_INSPECT_SHADER(GIViewerInspectProbe)
        IMPLEMENT_INSPECT_SHADER(GIViewerInspectWorld)
        IMPLEMENT_INSPECT_SHADER(GIViewerInspectVoxel)
        IMPLEMENT_INSPECT_SHADER(GIViewerInspectCard)
        IMPLEMENT_INSPECT_SHADER(GIViewerInspectReflection)
        #undef IMPLEMENT_INSPECT_SHADER

        template<typename Shader, typename Parameters>
        void AddInspectionPass(RenderGraphBuilder& builder, Parameters* params)
        {
            auto* shader = GShaderMap.GetShader<Shader>(0);
            if (!shader)
            {
                return;
            }
            RHIComputePipelineStateDesc desc;
            desc.ComputeShader = static_cast<RHIComputeShader*>(shader->GetRHIShader());
            auto* pipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(desc);
            builder.AddPass("LumenViewer.Inspect", Parameters::GetMetaData(), params, EPassFlag::Compute,
                [=](RHICommandListBase& list)
            {
                auto& cmd = static_cast<RHIComputeCommandList&>(list);
                cmd.SetComputePipelineState(pipeline);
                SetShaderParameters(cmd, shader, params);
                cmd.Dispatch(1, 1, 1);
            });
        }

        RenderGraphBufferSRVRef ReadBuffer(RenderGraphBuilder& builder, RenderGraphBufferRef buffer)
        {
            const auto& desc = buffer->GetDesc();
            RenderGraphBufferSRVDesc srv;
            srv.Buffer = buffer;
            srv.Stride = desc.Stride;
            srv.NumElements = static_cast<uint32_t>(desc.Size / desc.Stride);
            return builder.CreateBufferSRV(buffer->GetName() + ".InspectSRV", srv);
        }

        GIViewerInspectParameters MakeCommon(RenderGraphTextureRef output, RenderGraphBufferUAVRef buffer, Core::UInt2 pixel)
        {
            auto size = Core::UInt2{output->GetDesc().Width, output->GetDesc().Height};
            GIViewerInspectParameters common;
            common.InspectPixel = pixel;
            common.InspectSize = size;
            common.PreviewColor = output;
            common.InspectionOutput = buffer;
            return common;
        }
    }

    void GIViewerInspection::Begin()
    {
        if (!m_bSubmitted || RHI::GRHIApi->GetQueue(m_Fence.QueueType)->GetSyncPoint()->GetCurrentValue() < m_Fence.Value)
        {
            return;
        }

        if (m_Mapped)
        {
            m_Sample = m_Request;
            const auto* words = static_cast<const Core::Float4*>(m_Mapped);
            m_Sample.Display = words[0];
            std::copy_n(words + 1, m_Sample.Details.size(), m_Sample.Details.begin());
            for (uint32_t index = 0; HeaderWords + index * 2 < m_Words; ++index)
            {
                m_Sample.Directions[index] = words[HeaderWords + index * 2];
                m_Sample.Radiance[index] = words[HeaderWords + index * 2 + 1];
            }
            RHI::GRHIApi->Unmap(m_Mapped);
            m_bReady = true;
        }
        m_Mapped = nullptr;
        m_Words = 0;
        m_bSubmitted = false;
    }

    void GIViewerInspection::End()
    {
        if (m_Words != 0 && !m_bSubmitted)
        {
            m_Fence = m_Buffer->GetTracker().GetLastAccessFence();
            m_bSubmitted = true;
        }
    }

    void GIViewerInspection::Reset()
    {
        if (m_bSubmitted && m_Fence.Value != 0 && RHI::GRHIApi)
        {
            RHI::GRHIApi->GetQueue(m_Fence.QueueType)->WaitValue(m_Fence.Value);
        }
        if (m_Mapped && RHI::GRHIApi)
        {
            RHI::GRHIApi->Unmap(m_Mapped);
        }
        m_Mapped = nullptr;
        m_Buffer.reset();
        m_bSubmitted = false;
        m_bReady = false;
        m_Words = 0;
    }

    RenderGraphBufferUAVRef GIViewerInspection::Prepare(RenderGraphBuilder& builder, RenderGraphTextureRef output,
        Core::UInt2 pixel, ELumenViewerMode mode)
    {
        const Core::UInt2 size{output->GetDesc().Width, output->GetDesc().Height};
        if (m_Words || pixel.X >= size.X || pixel.Y >= size.Y)
        {
            return nullptr;
        }
        if (!m_Buffer)
        {
            RHIBufferDesc desc;
            desc.Stride = sizeof(Core::Float4);
            desc.Size = uint64_t(desc.Stride) * MaxWords;
            desc.DebugName = "GIViewer.Inspection";
            desc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::UnorderedAccess | ERHIBufferUsageFlag::TransferSrc;
            m_Buffer = std::make_unique<RenderBuffer>(desc);
            m_Buffer->InitRHIResource();
        }
        m_Request = {};
        m_Request.Mode = mode;
        m_Request.Pixel = pixel;
        m_Request.RenderSize = size;
        auto buffer = builder.RegisterExternalBuffer("GIViewer.Inspection", m_Buffer.get());
        RenderGraphBufferUAVDesc uav;
        uav.Buffer = buffer;
        uav.Stride = sizeof(Core::Float4);
        uav.NumElements = MaxWords;
        return builder.CreateBufferUAV("GIViewer.Inspection.UAV", uav);
    }

    void GIViewerInspection::AddReadback(RenderGraphBuilder& builder, RenderGraphBufferRef buffer, uint32_t words)
    {
        auto* params = builder.AllocateParameter<GIViewerInspectReadbackParameters>();
        params->Source = buffer;
        m_Words = words;
        builder.AddPass("LumenViewer.InspectReadback", GIViewerInspectReadbackParameters::GetMetaData(), params, EPassFlag::Graphic,
            [this, params, words](RHICommandListBase& cmd)
        {
            RHIReadBufferInfo range{};
            range.Size = uint64_t(words) * sizeof(Core::Float4);
            m_Mapped = GRHIApi->MapReadBuffer(cmd, params->Source->GetRHIBuffer(), range);
        });
    }

    void GIViewerInspection::Capture(RenderGraphBuilder& builder, RenderGraphTextureRef output, RenderGraphTextureRef depth,
        Core::UInt2 pixel, ELumenViewerMode mode, const ScreenProbeGatherOutput* probes, uint32_t tileSize,
        const ScreenProbeFilterOutput* filter)
    {
        if (probes ? !GShaderMap.GetShader<GIViewerInspectProbeCS>(0) : !GShaderMap.GetShader<GIViewerInspectPixelCS>(0))
        {
            return;
        }
        auto uav = Prepare(builder, output, pixel, mode);
        if (!uav)
        {
            return;
        }
        if (probes)
        {
            auto* params = builder.AllocateParameter<GIViewerInspectProbeParameters>();
            params->Common = MakeCommon(output, uav, pixel);
            params->InspectGrid = probes->ProbeGridSize;
            params->InspectTileSize = tileSize;
            params->InspectRayCount = std::min(probes->RayCount, LumenViewerDebugSample::MaxProbeRays);
            params->InspectProbes = ReadBuffer(builder, probes->Probes);
            params->InspectQueries = ReadBuffer(builder, probes->Queries);
            params->InspectRadiance = ReadBuffer(builder, probes->Radiance);
            params->InspectFilter = filter ? (filter->bHistoryValid ? 2u : 1u) : 0u;
            params->InspectRaw = probes->IndirectDiffuse;
            params->InspectTemporal = filter ? filter->Temporal : probes->IndirectDiffuse;
            params->InspectGeometry = filter ? filter->Geometry : probes->IndirectDiffuse;
            params->InspectMoments = filter ? filter->Moments : probes->IndirectDiffuse;
            AddInspectionPass<GIViewerInspectProbeCS>(builder, params);
            AddReadback(builder, uav->GetDesc().Buffer, HeaderWords + params->InspectRayCount * 2);
        }
        else
        {
            auto* params = builder.AllocateParameter<GIViewerInspectPixelParameters>();
            params->Common = MakeCommon(output, uav, pixel);
            params->PreviewDepth = depth;
            AddInspectionPass<GIViewerInspectPixelCS>(builder, params);
            AddReadback(builder, uav->GetDesc().Buffer, HeaderWords);
        }
    }

    void GIViewerInspection::CaptureReflection(RenderGraphBuilder& builder, RenderGraphTextureRef output,
        Core::UInt2 pixel, ELumenViewerMode mode, const ReflectionsOutput& reflections, const GBufferInputParameters& gbuffer)
    {
        if (!GShaderMap.GetShader<GIViewerInspectReflectionCS>(0))
        {
            return;
        }
        auto uav = Prepare(builder, output, pixel, mode);
        if (!uav)
        {
            return;
        }
        auto* params = builder.AllocateParameter<GIViewerInspectReflectionParameters>();
        params->Common = MakeCommon(output, uav, pixel);
        params->GBuffer = gbuffer;
        params->InspectScreenHit = reflections.ScreenHit;
        params->InspectReflectionQueries = reflections.Queries;
        params->InspectReflectionHits = reflections.GeometryHits;
        params->InspectHitLighting = reflections.HitLighting;
        AddInspectionPass<GIViewerInspectReflectionCS>(builder, params);
        AddReadback(builder, uav->GetDesc().Buffer, HeaderWords);
    }

    void GIViewerInspection::CaptureWorld(RenderGraphBuilder& builder, RenderGraphTextureRef output, Core::UInt2 pixel,
        const WorldRadianceCacheParameters& world, const VoxelLightingParameters* voxels, uint32_t slice)
    {
        if (voxels ? !GShaderMap.GetShader<GIViewerInspectVoxelCS>(0) : !GShaderMap.GetShader<GIViewerInspectWorldCS>(0))
        {
            return;
        }
        auto uav = Prepare(builder, output, pixel, voxels ? ELumenViewerMode::VoxelLightingSlice : ELumenViewerMode::WorldProbeAtlas);
        if (!uav)
        {
            return;
        }
        if (voxels)
        {
            auto* params = builder.AllocateParameter<GIViewerInspectVoxelParameters>();
            params->Common = MakeCommon(output, uav, pixel);
            params->World = world;
            params->World.WorldRadianceAtlas = nullptr;
            params->Voxels = *voxels;
            params->InspectSlice = slice;
            AddInspectionPass<GIViewerInspectVoxelCS>(builder, params);
        }
        else
        {
            auto* params = builder.AllocateParameter<GIViewerInspectWorldParameters>();
            params->Common = MakeCommon(output, uav, pixel);
            params->World = world;
            AddInspectionPass<GIViewerInspectWorldCS>(builder, params);
        }
        AddReadback(builder, uav->GetDesc().Buffer, HeaderWords);
    }

    void GIViewerInspection::CaptureCard(RenderGraphBuilder& builder, RenderGraphTextureRef output, const Engine::SceneView& view,
        Core::UInt2 pixel, const SurfaceCacheMaterialParameters& material, const SurfaceCacheLightingParameters& lighting,
        RenderGraphTextureRef previous, ELumenViewerCardView channel, bool bShowData)
    {
        Core::Ray ray;
        float maxDistance = 0.0f;
        if (!GShaderMap.GetShader<GIViewerInspectCardCS>(0) ||
            !view.MakeRay({float(pixel.X) + 0.5f, float(pixel.Y) + 0.5f}, ray, maxDistance))
        {
            return;
        }
        auto uav = Prepare(builder, output, pixel, ELumenViewerMode::MeshCards);
        if (!uav)
        {
            return;
        }
        m_Request.CardView = channel;
        auto* params = builder.AllocateParameter<GIViewerInspectCardParameters>();
        params->Common = MakeCommon(output, uav, pixel);
        params->Material = material;
        params->Lighting = lighting;
        params->InspectOrigin = {ray.Origin, maxDistance};
        params->InspectDirection = {ray.Direction, 0.0f};
        params->InspectCardChannel = static_cast<uint32_t>(channel);
        params->InspectShowCardData = bShowData ? 1u : 0u;
        params->InspectHasDirect = lighting.DirectRadiance ? 1u : 0u;
        params->InspectHasPrevious = previous ? 1u : 0u;
        params->Lighting.DirectRadiance = lighting.DirectRadiance ? lighting.DirectRadiance : material.PositionCoverage;
        params->Lighting.IndirectRadiance = lighting.IndirectRadiance ? lighting.IndirectRadiance : material.PositionCoverage;
        params->InspectPreviousBounce = previous ? previous : params->Lighting.IndirectRadiance;
        AddInspectionPass<GIViewerInspectCardCS>(builder, params);
        AddReadback(builder, uav->GetDesc().Buffer, HeaderWords);
    }
}
