#include "SurfaceCacheDebug.h"
#include "GlobalShader.h"
#include "RHIPipelineStateCache.h"
#include <algorithm>
#include <stdexcept>

using namespace RenderCore;
using namespace RHI;
using namespace Renderer;

namespace Test
{
    BEGIN_SHADER_PARAMETER_STRUCT(SurfaceCacheDebugParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(SurfaceCacheMaterialParameters, Cache)
        SHADER_PARAMETER(Core::UInt2, OutputSize)
        SHADER_PARAMETER(uint32_t, Mode)
        SHADER_PARAMETER(uint32_t, SelectedCardIndex)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, Output)
    END_SHADER_PARAMETER_STRUCT(SurfaceCacheDebugParameters)

    class SurfaceCacheDebugCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(SurfaceCacheDebugCS)
        static bool ShouldCompilePermutation(const ShaderPermutationParameters&) { return true; }
        static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment&) {}
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return SurfaceCacheDebugParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(SurfaceCacheDebugCS, "SurfaceCacheDebugCS", "/editor/GIViewer/SurfaceCacheDebugCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    BEGIN_SHADER_PARAMETER_STRUCT(SurfaceCacheQueryDebugParameters)
        SHADER_PARAMETER(Core::UInt2, OutputSize)
        SHADER_PARAMETER(uint32_t, QueryCount)
        SHADER_PARAMETER(uint32_t, Mode)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheQueryResult, Results)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, Output)
    END_SHADER_PARAMETER_STRUCT(SurfaceCacheQueryDebugParameters)

    class SurfaceCacheQueryDebugCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(SurfaceCacheQueryDebugCS)
        static bool ShouldCompilePermutation(const ShaderPermutationParameters&) { return true; }
        static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment&) {}
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return SurfaceCacheQueryDebugParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(SurfaceCacheQueryDebugCS, "SurfaceCacheQueryDebugCS", "/editor/GIViewer/SurfaceCacheQueryDebugCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    namespace
    {
        void Require(bool valid, const char* message)
        {
            if (!valid)
            {
                throw std::invalid_argument(message);
            }
        }

        RenderGraphBufferSRVRef ReadBuffer(RenderGraphBuilder& builder, RenderGraphBufferRef buffer)
        {
            RenderGraphBufferSRVDesc desc;
            desc.Buffer = buffer;
            desc.Stride = buffer->GetDesc().Stride;
            desc.NumElements = static_cast<uint32_t>(buffer->GetDesc().Size / desc.Stride);
            return builder.CreateBufferSRV(buffer->GetName() + ".DebugSRV", desc);
        }

        RenderGraphTextureUAVRef WriteTexture(RenderGraphBuilder& builder, RenderGraphTextureRef texture)
        {
            RenderGraphTextureUAVDesc desc;
            desc.Texture = texture;
            desc.Format = texture->GetDesc().Format;
            return builder.CreateTextureUAV(texture->GetName() + ".DebugUAV", desc);
        }

        template<class Shader, class Parameters>
        void AddCompute(RenderGraphBuilder& builder, const char* name, Parameters* params, Core::UInt2 size, uint32_t permutation = 0)
        {
            const auto shader = GShaderMap.GetShader<Shader>(permutation);
            if (!shader)
            {
                throw std::runtime_error(std::string("Missing visualization shader for ") + name);
            }
            RHIComputePipelineStateDesc desc;
            desc.ComputeShader = static_cast<RHIComputeShader*>(shader->GetRHIShader());
            const auto pipeline = RHIPipelineStateCache::GetOrCreateComputePipelineState(desc);
            builder.AddPass(name, Parameters::GetMetaData(), params, EPassFlag::Compute, [=](RHICommandListBase& list)
            {
                auto& cmd = static_cast<RHIComputeCommandList&>(list);
                cmd.SetComputePipelineState(pipeline);
                SetShaderParameters(cmd, shader, params);
                cmd.Dispatch((size.X + 7) / 8, (size.Y + 7) / 8, 1);
            });
        }
    }

    void AddSurfaceCacheDebugPass(RenderGraphBuilder& builder, const SurfaceCacheMaterialParameters& cache,
        RenderGraphTextureRef output, uint32_t mode, uint32_t selectedCardIndex)
    {
        Require(output && mode <= 4 && output->GetDesc().Format == ERHIFormat::R32G32B32A32_Float, "debug requires float4 UAV target and mode 0..4");
        auto* p = builder.AllocateParameter<SurfaceCacheDebugParameters>();
        p->Cache = cache;
        p->Mode = mode;
        p->SelectedCardIndex = selectedCardIndex;
        p->OutputSize = {output->GetDesc().Width, output->GetDesc().Height};
        p->Output = WriteTexture(builder, output);
        AddCompute<SurfaceCacheDebugCS>(builder, "SurfaceCacheDebug", p, p->OutputSize);
    }

    void AddSurfaceCacheQueryDebugPass(RenderGraphBuilder& builder, RenderGraphBufferRef results,
        uint32_t count, RenderGraphTextureRef output, uint32_t mode)
    {
        Require(results && count > 0 && uint64_t(count) * sizeof(SurfaceCacheQueryResult) <= results->GetDesc().Size &&
                results->GetDesc().Stride == sizeof(SurfaceCacheQueryResult) && output &&
                output->GetDesc().Format == ERHIFormat::R32G32B32A32_Float && mode <= 2, "invalid query debug resources");
        auto* p = builder.AllocateParameter<SurfaceCacheQueryDebugParameters>();
        p->OutputSize = {output->GetDesc().Width, output->GetDesc().Height};
        p->QueryCount = count;
        p->Mode = mode;
        p->Results = ReadBuffer(builder, results);
        p->Output = WriteTexture(builder, output);
        AddCompute<SurfaceCacheQueryDebugCS>(builder, "SurfaceCacheQueryDebug", p, p->OutputSize);
    }

    BEGIN_SHADER_PARAMETER_STRUCT(SurfaceCacheLightingDebugParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(SurfaceCacheLightingParameters, Lighting)
        SHADER_PARAMETER(Core::UInt2, OutputSize)
        SHADER_PARAMETER(uint32_t, QueryCount)
        SHADER_PARAMETER(float, Exposure)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheLightingQueryResult, QueryResults)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, Output)
    END_SHADER_PARAMETER_STRUCT(SurfaceCacheLightingDebugParameters)

    class SurfaceCacheLightingDebugCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(SurfaceCacheLightingDebugCS)
        static bool ShouldCompilePermutation(const ShaderPermutationParameters&) { return true; }
        static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment&) {}
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return SurfaceCacheLightingDebugParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(SurfaceCacheLightingDebugCS, "SurfaceCacheLightingDebugCS", "/editor/GIViewer/SurfaceCacheLightingDebugCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    void AddSurfaceCacheLightingDebugPass(RenderGraphBuilder& builder, const SurfaceCacheLightingParameters& lighting,
        RenderGraphTextureRef output, RenderGraphBufferRef queries, uint32_t count, float exposure)
    {
        Require(output && output->GetDesc().Format == ERHIFormat::R32G32B32A32_Float && std::isfinite(exposure) && exposure >= 0,
            "debug requires float4 UAV and nonnegative exposure");
        Require(!queries || (count > 0 && queries->GetDesc().Stride == sizeof(SurfaceCacheLightingQueryResult) &&
            uint64_t(count) * sizeof(SurfaceCacheLightingQueryResult) <= queries->GetDesc().Size), "invalid lighting query debug buffer");
        auto* p = builder.AllocateParameter<SurfaceCacheLightingDebugParameters>();
        p->Lighting = lighting;
        p->OutputSize = {output->GetDesc().Width, output->GetDesc().Height};
        p->QueryCount = queries ? count : 0;
        p->Exposure = exposure;
        if (!queries)
        {
            // The atlas mode binds a valid SRV but never reads a query.
            RenderGraphBufferDesc desc;
            desc.Size = desc.Stride = sizeof(SurfaceCacheLightingQueryResult);
            desc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource;
            queries = builder.CreateBuffer("SurfaceCache.EmptyDebugQuery", desc);
        }
        p->QueryResults = ReadBuffer(builder, queries);
        p->Output = WriteTexture(builder, output);
        AddCompute<SurfaceCacheLightingDebugCS>(builder, "SurfaceCacheLightingDebug", p, p->OutputSize);
    }
}
