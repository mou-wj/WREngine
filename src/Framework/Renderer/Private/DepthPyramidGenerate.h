#pragma once

#include "GlobalShader.h"
#include "ShaderParameter.h"
#include "RHICommandList.h"
#include "ShaderCore.h"
#include "RenderResource.h"
#include "RenderGraphBuilder.h"

namespace Renderer {

    BEGIN_SHADER_PARAMETER_STRUCT(DepthPyramidGenerateParameters)
        SHADER_PARAMETER(Core::UInt4, DepthMipExtents)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, InputDepthTexture)
        RDG_TEXTURE_ACCESS(DepthMipChain, RHI::ERHIResourceAccess::UAV)
        SHADER_PARAMETER_RHI_UAV(DEPTH_PYRAMID_STORAGE, SrcDepthMipTexture)
        SHADER_PARAMETER_RHI_UAV(DEPTH_PYRAMID_STORAGE, OutDepthMipTexture)
    END_SHADER_PARAMETER_STRUCT(DepthPyramidGenerateParameters)

    class DepthPyramidGenerateCS : public RenderCore::GlobalShader
    {
    public:
        static constexpr char ReductionModeDefine[] = "DEPTH_PYRAMID_MODE";
        using ReductionMode = RenderCore::FPermutationDimensionEnum<ReductionModeDefine, 3>;
        using PermutationDomain = RenderCore::ShaderPermutationDomain<ReductionMode>;

        DECLARE_GLOBAL_SHADER_TYPE(DepthPyramidGenerateCS);

        static bool ShouldCompilePermutation(const RenderCore::ShaderPermutationParameters& parameters)
        {
            return true;
        }

        static void ModifyShaderCompilerEnvironment(const RenderCore::ShaderPermutationParameters& parameters,
            RenderCore::ShaderCompilerEnvironment& environment)
        {
            PermutationDomain domain;
            domain.SetFromId(parameters.PermutationId);
            domain.ModifyCompilationEnvironment(environment);
            environment.bPreserveStorageImageFormats = true;
        }

        static const RenderCore::ShaderParametersMetadata* GetShaderParameterMetadata()
        {
            return DepthPyramidGenerateParameters::GetMetaData();
        }
    };

    struct BuildDepthPyramidPassInput
    {
        RenderCore::RenderGraphTextureRef SceneDepthTexture = nullptr;
        RenderCore::RenderGraphTextureRef DepthPyramidTexture = nullptr;
        bool bReduceFarthestDepth = false;
    };

    RENDERER_API bool AddBuildDepthPyramidPass(RenderCore::RenderGraphBuilder& graphBuilder, const BuildDepthPyramidPassInput& input);

} // namespace Renderer
