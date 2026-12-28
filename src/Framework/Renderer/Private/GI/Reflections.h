#pragma once

#include "WorldRadianceCache.h"
#include "GlobalShader.h"
#include "GIRayTracing.h"
#include "../GBufferInfo.h"

namespace Renderer
{
    BEGIN_SHADER_PARAMETER_STRUCT(ReflectionViewParameters)
        SHADER_PARAMETER(Core::Float4x4, ViewProjection)
        SHADER_PARAMETER(Core::Float4x4, InverseViewProjection)
        SHADER_PARAMETER(Core::Float3, CameraPosition)
        SHADER_PARAMETER(Core::UInt2, ReflectionSize)
        SHADER_PARAMETER_STRUCT_REFERENCE(GBufferInputParameters, GBuffer)
    END_SHADER_PARAMETER_STRUCT(ReflectionViewParameters)

    BEGIN_SHADER_PARAMETER_STRUCT(ReflectionResolveParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(ReflectionViewParameters, View)
        SHADER_PARAMETER_STRUCT_REFERENCE(SceneEvnIBLLightParameters, Environment)
        SHADER_PARAMETER_STRUCT_REFERENCE(WorldRadianceCacheParameters, WorldCache)
        SHADER_PARAMETER_STRUCT_REFERENCE(SurfaceCachePunctualLightParameters, Punctual)
        SHADER_PARAMETER(uint32_t, bHasEnvironment)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, DeferredColor)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ScreenHit)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheQuery, TraceQueries)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheQueryResult, GeometryHits)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(SurfaceCacheLightingQueryResult, HitLighting)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, ReflectionOutput)
    END_SHADER_PARAMETER_STRUCT(ReflectionResolveParameters)

    struct ReflectionsInput
    {
        static constexpr uint64_t MaxPixels = 65535ull * 64ull;

        GBufferInputParameters GBuffer{};
        // Base lighting may include diffuse GI. Exclude receiver specular IBL and legacy SSR.
        RenderCore::RenderGraphTextureRef DeferredColor = nullptr;
        RenderCore::RenderGraphTextureRef Output = nullptr;
        Core::Float4x4 ViewProjection = Core::Float4x4::Identity();
        Core::Float4x4 InverseViewProjection = Core::Float4x4::Identity();
        Core::Float3 CameraPosition{};
        SceneEvnIBLLightParameters Environment{};
        bool bHasEnvironment = false;
        const WorldRadianceCacheParameters* WorldCache = nullptr;
        GIRayTracingScene* HardwareScene = nullptr;
        const SurfaceCachePunctualLightParameters* HardwareLights = nullptr;
    };

    struct ReflectionsOutput
    {
        RenderCore::RenderGraphTextureRef ScreenHit = nullptr;
        RenderCore::RenderGraphBufferSRVRef Queries = nullptr;
        RenderCore::RenderGraphBufferSRVRef GeometryHits = nullptr;
        RenderCore::RenderGraphBufferSRVRef HitLighting = nullptr;
    };

    class ReflectionResolveCS : public RenderCore::GlobalShader
    {
    public:
        static constexpr char USE_WORLD_CACHE[] = "REFLECTION_WORLD_CACHE";
        static constexpr char USE_HARDWARE_LIGHTS[] = "REFLECTION_HARDWARE_LIGHTS";
        using WorldCacheDimension = RenderCore::FPermutationDimensionBool<USE_WORLD_CACHE>;
        using HardwareLightsDimension = RenderCore::FPermutationDimensionBool<USE_HARDWARE_LIGHTS>;
        using PermutationDomain = RenderCore::ShaderPermutationDomain<WorldCacheDimension, HardwareLightsDimension>;
        DECLARE_GLOBAL_SHADER_TYPE(ReflectionResolveCS)
        static uint32_t GetResolvePermutation(const ReflectionsInput& input)
        {
            PermutationDomain domain;
            domain.SetFieldValue<WorldCacheDimension>(input.WorldCache != nullptr);
            domain.SetFieldValue<HardwareLightsDimension>(input.HardwareScene && input.HardwareLights);
            return domain.GetPermutationId();
        }
        static bool ShouldCompilePermutation(const RenderCore::ShaderPermutationParameters& parameters)
        {
            PermutationDomain domain;
            domain.SetFromId(parameters.PermutationId);
            return !domain.GetFieldValue<HardwareLightsDimension>() || GIRayTracingScene::IsSupported();
        }
        static void ModifyShaderCompilerEnvironment(const RenderCore::ShaderPermutationParameters& parameters, RenderCore::ShaderCompilerEnvironment& environment)
        {
            PermutationDomain domain;
            domain.SetFromId(parameters.PermutationId);
            domain.ModifyCompilationEnvironment(environment);
        }
        static const RenderCore::ShaderParametersMetadata* GetShaderParameterMetadata() { return ReflectionResolveParameters::GetMetaData(); }
    };

    RENDERER_API ReflectionsOutput AddReflectionTracePasses(RenderCore::RenderGraphBuilder& builder, const ReflectionsInput& input,
        const SurfaceCacheMaterialParameters& material, const SurfaceCacheLightingParameters& lighting, ReflectionResolveParameters& resolve);
    RENDERER_API ReflectionsOutput AddReflectionsPasses(RenderCore::RenderGraphBuilder& builder, const ReflectionsInput& input,
        const SurfaceCacheMaterialParameters& material, const SurfaceCacheLightingParameters& lighting);
}
