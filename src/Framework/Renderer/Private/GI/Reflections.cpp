#include "Reflections.h"

#include "RHIPipelineStateCache.h"
#include <stdexcept>

namespace Renderer
{
    using namespace RenderCore;
    using namespace RHI;

    BEGIN_SHADER_PARAMETER_STRUCT(ReflectionTraceParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(ReflectionViewParameters, View)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, ScreenHit)
        SHADER_PARAMETER_RDG_RWSTRUCTURED_BUFFER(SurfaceCacheQuery, TraceQueries)
    END_SHADER_PARAMETER_STRUCT(ReflectionTraceParameters)

    class ReflectionTraceCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(ReflectionTraceCS)
        static bool ShouldCompilePermutation(const ShaderPermutationParameters&) { return true; }
        static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment&) {}
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return ReflectionTraceParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(ReflectionTraceCS, "ReflectionTraceCS", "/GI/ReflectionTraceCS.sf", "MainCS", ERHIShaderFrequency::Compute);
    IMPLEMENT_GLOBAL_SHADER_TYPE(ReflectionResolveCS, "ReflectionResolveCS", "/GI/ReflectionResolveCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    namespace
    {
        RenderGraphTextureUAVRef CreateOutputUAV(RenderGraphBuilder& builder, RenderGraphTextureRef texture)
        {
            RenderGraphTextureUAVDesc desc;
            desc.Texture = texture;
            desc.Format = texture->GetDesc().Format;
            return builder.CreateTextureUAV(texture->GetName() + ".ReflectionUAV", desc);
        }

        RenderGraphBufferSRVRef ReadBuffer(RenderGraphBuilder& builder, RenderGraphBufferRef buffer, uint32_t count)
        {
            RenderGraphBufferSRVDesc desc;
            desc.Buffer = buffer;
            desc.Stride = buffer->GetDesc().Stride;
            desc.NumElements = count;
            return builder.CreateBufferSRV(buffer->GetName() + ".ReflectionSRV", desc);
        }

        template<class ShaderType, class Parameters>
        void AddCompute(RenderGraphBuilder& builder, const char* name, Parameters* params, Core::UInt2 size, uint32_t permutation = 0)
        {
            const auto shader = GShaderMap.GetShader<ShaderType>(permutation);
            if (!shader)
            {
                throw std::runtime_error(std::string("Reflections: missing shader for ") + name);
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

    ReflectionsOutput AddReflectionTracePasses(RenderGraphBuilder& builder, const ReflectionsInput& input,
        const SurfaceCacheMaterialParameters& material, const SurfaceCacheLightingParameters& lighting, ReflectionResolveParameters& resolve)
    {
        if (!input.Output || input.Output == input.DeferredColor || input.Output->GetDesc().Format != ERHIFormat::R32G32B32A32_Float)
        {
            throw std::invalid_argument("Reflections: a separate RGBA32F output is required");
        }
        const auto& output = input.Output->GetDesc();
        const Core::UInt2 size{output.Width, output.Height};
        const uint64_t pixelCount = uint64_t(size.X) * size.Y;
        if (pixelCount == 0 || pixelCount > ReflectionsInput::MaxPixels)
        {
            throw std::invalid_argument("Reflections: viewport exceeds the Surface Cache query capacity");
        }
        for (const auto* texture : {input.DeferredColor, input.GBuffer.GBufferA, input.GBuffer.GBufferB,
            input.GBuffer.GBufferC, input.GBuffer.Depth})
        {
            if (!texture || texture->GetDesc().Width != size.X || texture->GetDesc().Height != size.Y)
            {
                throw std::invalid_argument("Reflections: GBuffer, depth, lighting and output dimensions must match");
            }
        }
        const uint32_t count = static_cast<uint32_t>(pixelCount);
        RenderGraphTextureDesc hitDesc;
        hitDesc.Width = size.X;
        hitDesc.Height = size.Y;
        hitDesc.Format = ERHIFormat::R32G32B32A32_Float;
        hitDesc.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::UAV;
        auto screenHit = builder.CreateTexture("Reflections.ScreenHit", hitDesc);

        RenderGraphBufferDesc queryDesc;
        queryDesc.Stride = sizeof(SurfaceCacheQuery);
        queryDesc.Size = pixelCount * queryDesc.Stride;
        queryDesc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource | ERHIBufferUsageFlag::UnorderedAccess;
        auto queries = builder.CreateBuffer("Reflections.Queries", queryDesc);
        RenderGraphBufferUAVDesc queryUAV;
        queryUAV.Buffer = queries;
        queryUAV.Stride = queryDesc.Stride;
        queryUAV.NumElements = count;

        auto* trace = builder.AllocateParameter<ReflectionTraceParameters>();
        trace->View = {input.ViewProjection, input.InverseViewProjection, input.CameraPosition, size, input.GBuffer};
        trace->ScreenHit = CreateOutputUAV(builder, screenHit);
        trace->TraceQueries = builder.CreateBufferUAV("Reflections.QueriesUAV", queryUAV);
        AddCompute<ReflectionTraceCS>(builder, "ReflectionScreenTrace", trace, size);

        const auto hits = AddGITracePasses(builder, material, queries, count, input.HardwareScene);
        const bool bUseHardwareLighting = input.HardwareScene && input.HardwareLights;
        const auto hitLighting = AddSurfaceCacheLightingLookupPass(builder, material, lighting, hits, count, bUseHardwareLighting);

        resolve.View = trace->View;
        resolve.Environment = input.Environment;
        if (input.WorldCache)
        {
            resolve.WorldCache = *input.WorldCache;
        }
        if (bUseHardwareLighting)
        {
            resolve.Punctual = *input.HardwareLights;
        }
        resolve.bHasEnvironment = input.bHasEnvironment ? 1u : 0u;
        resolve.DeferredColor = input.DeferredColor;
        resolve.ScreenHit = screenHit;
        resolve.TraceQueries = ReadBuffer(builder, queries, count);
        resolve.GeometryHits = ReadBuffer(builder, hits, count);
        resolve.HitLighting = ReadBuffer(builder, hitLighting, count);
        resolve.ReflectionOutput = CreateOutputUAV(builder, input.Output);
        return {screenHit, resolve.TraceQueries, resolve.GeometryHits, resolve.HitLighting};
    }

    ReflectionsOutput AddReflectionsPasses(RenderGraphBuilder& builder, const ReflectionsInput& input,
        const SurfaceCacheMaterialParameters& material, const SurfaceCacheLightingParameters& lighting)
    {
        auto* resolve = builder.AllocateParameter<ReflectionResolveParameters>();
        const auto result = AddReflectionTracePasses(builder, input, material, lighting, *resolve);
        AddCompute<ReflectionResolveCS>(builder, "ReflectionResolve", resolve, resolve->View.ReflectionSize,
            ReflectionResolveCS::GetResolvePermutation(input));
        return result;
    }
}
