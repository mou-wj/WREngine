#include "GIViewerDebugPasses.h"
#include "GlobalShader.h"
#include "RHIPipelineStateCache.h"
#include <algorithm>
#include <stdexcept>

using namespace RenderCore;
using namespace RHI;
using namespace Renderer;

namespace Editor
{
    namespace
    {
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

    BEGIN_SHADER_PARAMETER_STRUCT(WorldRadianceDebugParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(WorldRadianceCacheParameters, Cache)
        SHADER_PARAMETER(Core::UInt2, OutputSize)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, DebugOutput)
    END_SHADER_PARAMETER_STRUCT(WorldRadianceDebugParameters)

    class WorldRadianceDebugCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(WorldRadianceDebugCS)
        static bool ShouldCompilePermutation(const ShaderPermutationParameters&) { return true; }
        static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters&, ShaderCompilerEnvironment&) {}
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return WorldRadianceDebugParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(WorldRadianceDebugCS, "WorldRadianceDebugCS", "/editor/GIViewer/WorldRadianceDebugCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    void AddWorldRadianceDebugPass(RenderGraphBuilder& builder, const WorldRadianceCacheParameters& cache,
        RenderGraphTextureRef output)
    {
        auto* params = builder.AllocateParameter<WorldRadianceDebugParameters>();
        params->Cache = cache;
        params->OutputSize = {output->GetDesc().Width, output->GetDesc().Height};
        params->DebugOutput = WriteTexture(builder, output);
        AddCompute<WorldRadianceDebugCS>(builder, "WorldRadianceCacheDebug", params, params->OutputSize);
    }

    BEGIN_SHADER_PARAMETER_STRUCT(VoxelLightingDebugParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(WorldRadianceCacheParameters, Source)
        SHADER_PARAMETER_STRUCT_REFERENCE(VoxelLightingParameters, Voxels)
        SHADER_PARAMETER(Core::UInt2, OutputSize)
        SHADER_PARAMETER(uint32_t, Slice)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, DebugOutput)
    END_SHADER_PARAMETER_STRUCT(VoxelLightingDebugParameters)

    class VoxelLightingDebugCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(VoxelLightingDebugCS)
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return VoxelLightingDebugParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(VoxelLightingDebugCS, "VoxelLightingDebugCS", "/editor/GIViewer/VoxelLightingDebugCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    void AddVoxelLightingDebugPass(RenderGraphBuilder& builder, const WorldRadianceCacheParameters& source,
        const VoxelLightingParameters& voxels, RenderGraphTextureRef output, uint32_t slice)
    {
        auto* params = builder.AllocateParameter<VoxelLightingDebugParameters>();
        params->Source = source;
        // The debug pass needs probe initialization and update marks, but never samples the direction atlas.
        params->Source.WorldRadianceAtlas = nullptr;
        params->Voxels = voxels;
        params->OutputSize = {output->GetDesc().Width, output->GetDesc().Height};
        params->Slice = std::min(slice, voxels.VoxelGridSize - 1u);
        params->DebugOutput = WriteTexture(builder, output);
        AddCompute<VoxelLightingDebugCS>(builder, "VoxelLightingDebug", params, params->OutputSize);
    }

    BEGIN_SHADER_PARAMETER_STRUCT(GIViewerProbeDebugParameters)
        SHADER_PARAMETER(Core::UInt2, ScreenSize)
        SHADER_PARAMETER(Core::UInt2, ProbeGridSize)
        SHADER_PARAMETER(uint32_t, TileSize)
        SHADER_PARAMETER(uint32_t, RayCount)
        SHADER_PARAMETER(uint32_t, ProbeView)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(ScreenProbeRecord, Probes)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(ScreenProbeRadianceRecord, Radiance)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, DebugOutput)
    END_SHADER_PARAMETER_STRUCT(GIViewerProbeDebugParameters)

    class GIViewerProbeDebugCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(GIViewerProbeDebugCS)
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return GIViewerProbeDebugParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(GIViewerProbeDebugCS, "GIViewerProbeDebugCS", "/editor/GIViewer/GIViewerProbeDebugCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    void AddProbeDebugPass(RenderGraphBuilder& builder, const ScreenProbeGatherOutput& probes, uint32_t tileSize,
        RenderGraphTextureRef output, EProbeDebugView view)
    {
        const auto read = [&](RenderGraphBufferRef buffer)
        {
            RenderGraphBufferSRVDesc desc;
            desc.Buffer = buffer;
            desc.Stride = buffer->GetDesc().Stride;
            desc.NumElements = static_cast<uint32_t>(buffer->GetDesc().Size / desc.Stride);
            return builder.CreateBufferSRV(buffer->GetName() + ".ProbeDebugSRV", desc);
        };
        auto* params = builder.AllocateParameter<GIViewerProbeDebugParameters>();
        params->ScreenSize = {output->GetDesc().Width, output->GetDesc().Height};
        params->ProbeGridSize = probes.ProbeGridSize;
        params->TileSize = tileSize;
        params->RayCount = probes.RayCount;
        params->ProbeView = static_cast<uint32_t>(view);
        params->Probes = read(probes.Probes);
        params->Radiance = read(probes.Radiance);
        params->DebugOutput = WriteTexture(builder, output);
        AddCompute<GIViewerProbeDebugCS>(builder, "GIViewer.ProbeDebug", params, params->ScreenSize);
    }

    BEGIN_SHADER_PARAMETER_STRUCT(GIViewerFilterParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(ScreenProbeTemporalParameters, Temporal)
        SHADER_PARAMETER(uint32_t, FilterView)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, FilterOutput)
    END_SHADER_PARAMETER_STRUCT(GIViewerFilterParameters)

    class GIViewerFilterCS : public GlobalShader
    {
    public:
        DECLARE_GLOBAL_SHADER_TYPE(GIViewerFilterCS)
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return GIViewerFilterParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(GIViewerFilterCS, "GIViewerFilterCS", "/editor/GIViewer/GIViewerFilterCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    ScreenProbeFilterOutput AddProbeFilterView(RenderGraphBuilder& builder, ScreenProbeFilter& filter,
        const ScreenProbeFilterInput& input, EScreenProbeFilterView view)
    {
        if (view == EScreenProbeFilterView::Spatial)
        {
            return filter.AddPasses(builder, input);
        }

        auto* params = builder.AllocateParameter<GIViewerFilterParameters>();
        const auto history = filter.PrepareTemporalPass(builder, input, params->Temporal);
        params->FilterView = static_cast<uint32_t>(view);
        params->FilterOutput = WriteTexture(builder, input.Output);
        AddCompute<GIViewerFilterCS>(builder, "GIViewer.Filter", params, params->Temporal.FilterSize);
        return history;
    }

    BEGIN_SHADER_PARAMETER_STRUCT(GIViewerReflectionParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(ReflectionResolveParameters, Resolve)
        SHADER_PARAMETER(uint32_t, ReflectionView)
    END_SHADER_PARAMETER_STRUCT(GIViewerReflectionParameters)

    class GIViewerReflectionCS : public GlobalShader
    {
    public:
        using PermutationDomain = ReflectionResolveCS::PermutationDomain;
        DECLARE_GLOBAL_SHADER_TYPE(GIViewerReflectionCS)
        static bool ShouldCompilePermutation(const ShaderPermutationParameters& parameters)
        {
            return ReflectionResolveCS::ShouldCompilePermutation(parameters);
        }
        static void ModifyShaderCompilerEnvironment(const ShaderPermutationParameters& parameters, ShaderCompilerEnvironment& environment)
        {
            ReflectionResolveCS::ModifyShaderCompilerEnvironment(parameters, environment);
        }
        static const ShaderParametersMetadata* GetShaderParameterMetadata() { return GIViewerReflectionParameters::GetMetaData(); }
    };

    IMPLEMENT_GLOBAL_SHADER_TYPE(GIViewerReflectionCS, "GIViewerReflectionCS", "/editor/GIViewer/GIViewerReflectionCS.sf", "MainCS", ERHIShaderFrequency::Compute);

    ReflectionsOutput AddReflectionView(RenderGraphBuilder& builder, const ReflectionsInput& input,
        const SurfaceCacheMaterialParameters& material, const SurfaceCacheLightingParameters& lighting, EReflectionView view)
    {
        if (view == EReflectionView::Composite)
        {
            return AddReflectionsPasses(builder, input, material, lighting);
        }

        auto* params = builder.AllocateParameter<GIViewerReflectionParameters>();
        const auto result = AddReflectionTracePasses(builder, input, material, lighting, params->Resolve);
        params->ReflectionView = static_cast<uint32_t>(view);
        AddCompute<GIViewerReflectionCS>(builder, "GIViewer.Reflection", params, params->Resolve.View.ReflectionSize,
            ReflectionResolveCS::GetResolvePermutation(input));
        return result;
    }
}
