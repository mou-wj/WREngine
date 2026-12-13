#include "InstanceCullingManager.h"

#include "GlobalShader.h"
#include "Log.h"
#include "RHIApi.h"
#include "RHIPipelineStateCache.h"
#include "RenderGraphBuilder.h"
#include "Scene.h"
#include "SceneView.h"
#include "ShaderCore.h"
#include "StaticMeshProxy.h"

#include <span>

using namespace RenderCore;
using namespace RHI;

namespace Renderer
{
    BEGIN_SHADER_PARAMETER_STRUCT(FrustumCullParameters)
        SHADER_PARAMETER(Core::Float4x4, ViewProjection)
        SHADER_PARAMETER(uint32_t, PrimitiveCount)
        SHADER_PARAMETER(float, NearClipZ)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(InstanceCullBounds, AABBs)
        SHADER_PARAMETER_RDG_RWSTRUCTURED_BUFFER(InstanceCullWord, VisibilityFlags)
    END_SHADER_PARAMETER_STRUCT(FrustumCullParameters)

    class FrustumCullCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(FrustumCullCS);
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return FrustumCullParameters::GetMetaData(); }
    };
    IMPLEMENT_GLOBAL_SHADER_TYPE(FrustumCullCS, "FrustumCullCS", "/tools/FrustumCullCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    RenderGraphBufferRef AddFrustumCullPass(RenderGraphBuilder& builder, RenderGraphBufferRef bounds,
        const Core::Float4x4& viewProjection, bool bDepthRangeZeroToOne)
    {
        auto* shader = GShaderMap.GetShader<FrustumCullCS>(0);
        if (!shader || !bounds || !bounds->GetDesc().Size)
        {
            return nullptr;
        }

        auto* params = builder.AllocateParameter<FrustumCullParameters>();
        params->ViewProjection = viewProjection;
        params->NearClipZ = bDepthRangeZeroToOne ? 0.0f : -1.0f;
        params->PrimitiveCount = static_cast<uint32_t>(bounds->GetDesc().Size / sizeof(InstanceCullBounds));
        const auto prefix = "InstanceCulling.Frustum." + std::to_string(reinterpret_cast<uintptr_t>(params));
        RenderGraphBufferDesc flagsDesc;
        flagsDesc.Size = uint64_t(params->PrimitiveCount) * sizeof(uint32_t);
        flagsDesc.Stride = sizeof(uint32_t);
        flagsDesc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource |
            ERHIBufferUsageFlag::UnorderedAccess | ERHIBufferUsageFlag::TransferSrc;
        auto* flags = builder.CreateBuffer(prefix, flagsDesc);

        RenderGraphBufferSRVDesc boundsView;
        boundsView.Buffer = bounds;
        boundsView.Stride = sizeof(InstanceCullBounds);
        boundsView.NumElements = params->PrimitiveCount;
        params->AABBs = builder.CreateBufferSRV(prefix + ".Bounds", boundsView);
        RenderGraphBufferUAVDesc flagsView;
        flagsView.Buffer = flags;
        flagsView.Stride = sizeof(uint32_t);
        flagsView.NumElements = params->PrimitiveCount;
        params->VisibilityFlags = builder.CreateBufferUAV(prefix + ".UAV", flagsView);

        RHIComputePipelineStateDesc desc;
        desc.ComputeShader = static_cast<RHIComputeShader*>(shader->GetRHIShader());
        auto* pipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(desc);
        builder.AddPass("InstanceCulling.Frustum", FrustumCullParameters::GetMetaData(), params, EPassFlag::Compute,
            [=](RHICommandListBase& list)
            {
                auto& cmd = static_cast<RHIComputeCommandList&>(list);
                cmd.SetComputePipelineState(pipeline);
                SetShaderParameters(cmd, shader, params);
                const uint32_t groups = (params->PrimitiveCount + 63u) / 64u;
                cmd.Dispatch(std::min(65535u, groups), (groups + 65534u) / 65535u, 1);
            });
        return flags;
    }

    BEGIN_SHADER_PARAMETER_STRUCT(HZBOcclusionTestParameters)
        SHADER_PARAMETER(Core::Float4x4, ViewProjection)
        SHADER_PARAMETER(Core::Float2, DepthScaleBias)
        SHADER_PARAMETER(float, ScreenYSign)
        SHADER_PARAMETER(float, NearClipZ)
        SHADER_PARAMETER(uint32_t, PrimitiveCount)
        SHADER_PARAMETER(uint32_t, MipCount)
        RDG_TEXTURE_ACCESS(DepthPyramid, ERHIResourceAccess::SRV)
        SHADER_PARAMETER_RHI_SRV(Texture2D<float>, DepthPyramidTexture)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(InstanceCullBounds, AABBs)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(InstanceCullWord, FrustumFlags)
        SHADER_PARAMETER_RDG_RWSTRUCTURED_BUFFER(InstanceCullWord, VisibilityFlags)
    END_SHADER_PARAMETER_STRUCT(HZBOcclusionTestParameters)

    class HZBOcclusionTestCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(HZBOcclusionTestCS);
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return HZBOcclusionTestParameters::GetMetaData(); }
    };
    IMPLEMENT_GLOBAL_SHADER_TYPE(HZBOcclusionTestCS, "HZBOcclusionTestCS", "/tools/HZBOcclusionTestCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    RenderGraphBufferRef AddHZBOcclusionTestPass(RenderGraphBuilder& builder, RenderGraphBufferRef bounds,
        RenderGraphBufferRef frustumFlags, RenderGraphTextureRef depthPyramid,
        const Core::Float4x4& viewProjection, bool bDepthRangeZeroToOne)
    {
        auto* shader = GShaderMap.GetShader<HZBOcclusionTestCS>(0);
        if (!shader || !bounds || !frustumFlags || !depthPyramid)
        {
            return nullptr;
        }

        auto* params = builder.AllocateParameter<HZBOcclusionTestParameters>();
        const bool bOpenGL = GShaderPlatform == ERHIShaderPlatform::OpenGL;
        params->ViewProjection = viewProjection;
        params->DepthScaleBias = bOpenGL ? Core::Float2{0.5f, 0.5f} : Core::Float2{1.0f, 0.0f};
        params->ScreenYSign = bOpenGL ? 1.0f : -1.0f;
        params->NearClipZ = bDepthRangeZeroToOne ? 0.0f : -1.0f;
        params->PrimitiveCount = static_cast<uint32_t>(bounds->GetDesc().Size / sizeof(InstanceCullBounds));
        params->MipCount = depthPyramid->GetDesc().MipLevels;
        params->DepthPyramid = depthPyramid;
        RenderGraphTextureSRVDesc pyramidView;
        pyramidView.Texture = depthPyramid;
        pyramidView.Format = depthPyramid->GetDesc().Format;
        pyramidView.MipCount = params->MipCount;
        pyramidView.ArraySize = 1;
        pyramidView.ViewType = ERHITextureViewType::TextureView2D;
        const auto prefix = "InstanceCulling.HZB." + std::to_string(reinterpret_cast<uintptr_t>(params));
        auto* pyramidSRV = builder.CreateTextureSRV(prefix + ".Depth", pyramidView);
        RenderGraphBufferDesc flagsDesc;
        flagsDesc.Size = uint64_t(params->PrimitiveCount) * sizeof(uint32_t);
        flagsDesc.Stride = sizeof(uint32_t);
        flagsDesc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource |
            ERHIBufferUsageFlag::UnorderedAccess | ERHIBufferUsageFlag::TransferSrc;
        auto* flags = builder.CreateBuffer(prefix, flagsDesc);

        RenderGraphBufferSRVDesc boundsView;
        boundsView.Buffer = bounds;
        boundsView.Stride = sizeof(InstanceCullBounds);
        boundsView.NumElements = params->PrimitiveCount;
        params->AABBs = builder.CreateBufferSRV(prefix + ".Bounds", boundsView);
        RenderGraphBufferSRVDesc frustumView;
        frustumView.Buffer = frustumFlags;
        frustumView.Stride = sizeof(uint32_t);
        frustumView.NumElements = params->PrimitiveCount;
        params->FrustumFlags = builder.CreateBufferSRV(prefix + ".Frustum", frustumView);
        RenderGraphBufferUAVDesc flagsView;
        flagsView.Buffer = flags;
        flagsView.Stride = sizeof(uint32_t);
        flagsView.NumElements = params->PrimitiveCount;
        params->VisibilityFlags = builder.CreateBufferUAV(prefix + ".UAV", flagsView);

        RHIComputePipelineStateDesc desc;
        desc.ComputeShader = static_cast<RHIComputeShader*>(shader->GetRHIShader());
        auto* pipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(desc);
        builder.AddPass("InstanceCulling.HZB", HZBOcclusionTestParameters::GetMetaData(), params, EPassFlag::Compute,
            [=](RHICommandListBase& list)
            {
                auto& cmd = static_cast<RHIComputeCommandList&>(list);
                cmd.SetComputePipelineState(pipeline);
                params->DepthPyramidTexture = pyramidSRV->GetRHIShaderResourceView();
                SetShaderParameters(cmd, shader, params);
                const uint32_t groups = (params->PrimitiveCount + 63u) / 64u;
                cmd.Dispatch(std::min(65535u, groups), (groups + 65534u) / 65535u, 1);
            });
        return flags;
    }

    namespace
    {
        BEGIN_SHADER_PARAMETER_STRUCT(VisibilityReadbackParameters)
            RDG_BUFFER_ACCESS(Visibility, ERHIResourceAccess::TransferSrc)
        END_SHADER_PARAMETER_STRUCT(VisibilityReadbackParameters)

        template<typename T>
        RenderGraphBufferRef UploadCullingData(RenderGraphBuilder& builder, const std::string& name, std::span<const T> data)
        {
            RenderGraphBufferDesc desc;
            desc.Size = data.size_bytes();
            desc.Stride = sizeof(T);
            desc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource | ERHIBufferUsageFlag::TransferDst;
            auto* buffer = builder.CreateBuffer(name, desc);
            builder.AddUploadBuffer(buffer, data.data(), desc.Size);
            return buffer;
        }

        RenderGraphBufferRef UploadInstanceBounds(RenderGraphBuilder& builder, const std::string& name,
            std::span<const StaticMeshInstance> instances)
        {
            std::vector<InstanceCullBounds> bounds;
            bounds.reserve(instances.size());
            for (const auto& instance : instances)
            {
                const auto& box = instance.Mesh->GetBounds().Box;
                auto& entry = bounds.emplace_back();
                entry.Min = Core::Float4(box.Min, 0.0f);
                entry.Max = Core::Float4(box.Max, 0.0f);
            }
            return UploadCullingData(builder, name, std::span<const InstanceCullBounds>(bounds));
        }

        bool MatchesView(const RHITextureDesc& depth, const Engine::SceneView& view)
        {
            return depth.Type == ERHITextureType::Texture2D && depth.Format == ERHIFormat::R32_Float &&
                depth.SampleCount == 1 && depth.MipLevels != 0 &&
                view.Viewport.X == 0 && view.Viewport.Y == 0 &&
                view.Viewport.Width > 0 && view.Viewport.Height > 0 &&
                depth.Width == static_cast<uint32_t>(view.Viewport.Width) &&
                depth.Height == static_cast<uint32_t>(view.Viewport.Height);
        }
    }

    InstanceCullingManager::InstanceCullingManager(RenderGraphBuilder& builder, RenderGraphTextureRef depthPyramid)
        : m_Builder(&builder), m_DepthPyramid(depthPyramid)
    {
    }

    InstanceCullingManager::InstanceCullingManager(RenderTexture& completedDepthPyramid)
        : m_CompletedDepthPyramid(&completedDepthPyramid)
    {
    }

    std::vector<StaticMeshInstance> InstanceCullingManager::CullInstancesCPU(const Scene& scene, const Engine::SceneView& view) const
    {
        const auto& meshes = scene.GetStaticMeshInstances();
        std::vector<StaticMeshInstance> visible;
        for (auto* primitive : scene.GatherVisiblePrimitives(view))
        {
            if (auto* mesh = primitive->Cast<Engine::StaticMeshProxy>())
            {
                const auto id = meshes.IDs.find(mesh);
                if (id != meshes.IDs.end())
                {
                    visible.push_back({mesh, id->second});
                }
            }
        }
        if (visible.empty() || !m_CompletedDepthPyramid || !m_CompletedDepthPyramid->GetRHI() ||
            !MatchesView(m_CompletedDepthPyramid->GetRHI()->GetDesc(), view))
        {
            return visible;
        }

        // The CPU frustum query already reduced the input. These flags correspond to the candidate slots.
        RenderGraphBuilder graph;
        auto* depth = graph.RegisterExternalTexture("InstanceCulling.CPU.FarDepth", m_CompletedDepthPyramid);
        auto* bounds = UploadInstanceBounds(graph, "InstanceCulling.CPU.Bounds", visible);
        std::vector<uint32_t> ones(visible.size(), 1);
        auto* frustum = UploadCullingData(graph, "InstanceCulling.CPU.Candidates", std::span<const uint32_t>(ones));
        auto* flags = AddHZBOcclusionTestPass(graph, bounds, frustum, depth, view.ViewProjectionMatrix, view.bDepthRangeZeroToOne);
        if (!flags)
        {
            return visible;
        }

        auto* params = graph.AllocateParameter<VisibilityReadbackParameters>();
        params->Visibility = flags;
        graph.AddPass("InstanceCulling.CPU.PrepareReadback", VisibilityReadbackParameters::GetMetaData(), params, EPassFlag::Graphic,
            [](RHICommandListBase&) {});
        graph.Execute();

        // This graphics submission follows the graph's compute-to-graphics transition.
        // Wait for the copy's own fence before consuming CPU data or releasing the graph.
        auto* queue = GRHIApi->GetQueue(EQueueType::Graphics);
        auto* context = queue->AcquireCommandContext();
        RHICommandListBase cmd(context);
        cmd.SetImmediate(true);
        cmd.Begin();
        void* mapped = GRHIApi->MapReadBuffer(cmd, flags->GetRHIBuffer(), {});
        cmd.End();
        queue->WaitValue(queue->ExecuteContext(context));
        if (!mapped)
        {
            LOG_WARN("Instance visibility readback failed. Keeping the CPU frustum candidates.");
            return visible;
        }

        const auto* visibility = static_cast<const uint32_t*>(mapped);
        size_t write = 0;
        for (size_t read = 0; read < visible.size(); ++read)
        {
            if (visibility[read] != 0)
            {
                visible[write++] = visible[read];
            }
        }
        GRHIApi->Unmap(mapped);
        visible.resize(write);
        return visible;
    }

    GPUInstanceCullingResult InstanceCullingManager::CullInstancesGPU(const Scene& scene, const Engine::SceneView& view) const
    {
        const auto& instances = scene.GetStaticMeshInstances().Instances;
        if (!m_Builder || instances.empty())
        {
            return {};
        }

        auto& graph = *m_Builder;
        auto* query = graph.AllocateParameter<GPUInstanceCullingResult>();
        const auto prefix = "InstanceCulling.GPU." + std::to_string(reinterpret_cast<uintptr_t>(query));
        auto* bounds = UploadInstanceBounds(graph, prefix + ".Bounds", instances);
        auto* frustum = AddFrustumCullPass(graph, bounds, view.ViewProjectionMatrix, view.bDepthRangeZeroToOne);
        if (!frustum)
        {
            return {};
        }

        query->VisibilityFlags = frustum;
        query->InstanceCount = static_cast<uint32_t>(instances.size());
        if (m_DepthPyramid && MatchesView(m_DepthPyramid->GetDesc(), view))
        {
            if (auto* flags = AddHZBOcclusionTestPass(graph, bounds, frustum, m_DepthPyramid, view.ViewProjectionMatrix,
                view.bDepthRangeZeroToOne))
            {
                query->VisibilityFlags = flags;
            }
        }
        return *query;
    }
}
