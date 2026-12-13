#include "HZBOcclusionTest.h"

#include "GlobalShader.h"
#include "RHIApi.h"
#include "RHIPipelineStateCache.h"
#include "ShaderCore.h"

using namespace RenderCore;
using namespace RHI;

namespace Renderer
{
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
}
