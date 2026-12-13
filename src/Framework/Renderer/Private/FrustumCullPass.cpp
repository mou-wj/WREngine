#include "FrustumCullPass.h"

#include "GlobalShader.h"
#include "RHIPipelineStateCache.h"
#include "ShaderCore.h"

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
}
