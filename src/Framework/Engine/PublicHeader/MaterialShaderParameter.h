#pragma once
#include "ShaderParameter.h"
#include "RenderGraphResource.h"
#include "EngineExport.h"
#include <vector>

namespace RenderCore {
    class RenderGraphBuilder;
    class VirtualTexture;
}

namespace Engine
{

    // ============================================================================
    // Material Uniform Data
    // Runtime scalar/vector parameters
    // Constant Buffer
    // ============================================================================

    BEGIN_SHADER_PARAMETER_STRUCT(MaterialUniformData)

        // ---------- Surface ----------

        SHADER_PARAMETER(Core::Float4, BaseColor)

        SHADER_PARAMETER(Core::Float3, EmissiveColor)

        SHADER_PARAMETER(float, Opacity)

        SHADER_PARAMETER(float, OpacityMask)

        // ---------- PBR ----------

        SHADER_PARAMETER(float, Metallic)

        SHADER_PARAMETER(float, Roughness)

        SHADER_PARAMETER(float, Specular)

        SHADER_PARAMETER(float, AmbientOcclusion)

        // ---------- Normal ----------

        SHADER_PARAMETER(float, NormalIntensity)

        // ---------- UV ----------

        SHADER_PARAMETER(Core::Float2, UVTiling)

        SHADER_PARAMETER(Core::Float2, UVOffset)

        // ---------- Misc ----------

        SHADER_PARAMETER(float, AlphaCutoff)

        SHADER_PARAMETER(Core::Float4, ShadingModelData)

    END_SHADER_PARAMETER_STRUCT(MaterialUniformData)



        // ============================================================================
        // Material Textures
        // Descriptor bindings
        // ============================================================================

    BEGIN_SHADER_PARAMETER_STRUCT(MaterialTextureParameters)
        // 激活纹理mask
		SHADER_PARAMETER(uint32_t, TextureMask)


        // ---------- Surface ----------

        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, BaseColorTexture)

        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, OpacityTexture)

        // ---------- Normal ----------

        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, NormalTexture)

        // ---------- Packed PBR ----------

        // R = AO
        // G = Roughness
        // B = Metallic
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, ORMTexture)

        // ---------- Emissive ----------

        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, EmissiveTexture)

    END_SHADER_PARAMETER_STRUCT(MaterialTextureParameters)



        // ============================================================================
        // Material Samplers
        // ============================================================================

    BEGIN_SHADER_PARAMETER_STRUCT(MaterialSamplerParameters)

        SHADER_PARAMETER_SAMPLER(LinearWrapSampler)

    END_SHADER_PARAMETER_STRUCT(MaterialSamplerParameters)



        // ============================================================================
        // Material Shader Parameters
        // Final material binding
        // ============================================================================

    BEGIN_SHADER_PARAMETER_STRUCT(MaterialShaderParameters)

        SHADER_PARAMETER_STRUCT_INCLUDE(MaterialUniformData, UniformData)

        SHADER_PARAMETER_STRUCT_INCLUDE(MaterialTextureParameters, TextureData)

        SHADER_PARAMETER_STRUCT_INCLUDE(MaterialSamplerParameters, SamplerData)

    END_SHADER_PARAMETER_STRUCT(MaterialShaderParameters)

    class MaterialRenderProxy;
    using MaterialID = uint32_t;

    BEGIN_SHADER_PARAMETER_STRUCT(MaterialGPUData)
        SHADER_PARAMETER(Core::Float4, BaseColor)
        SHADER_PARAMETER(Core::Float4, EmissiveOpacity)
        SHADER_PARAMETER(Core::Float4, PBRData)
        SHADER_PARAMETER(Core::Float4, UVTransform)
        SHADER_PARAMETER(Core::Float4, SurfaceData)
        SHADER_PARAMETER(Core::Float4, ShadingModelData)
        SHADER_PARAMETER(uint32_t, TextureMask)
        SHADER_PARAMETER(uint32_t, ShadingModelID)
        SHADER_PARAMETER(float, Transmission)
        SHADER_PARAMETER(float, RefractionStrength)
        SHADER_PARAMETER(Core::Float4, AbsorptionThickness)
        // Packed width/height and first resident page/mip count. Zero denotes a direct binding.
        SHADER_PARAMETER(Core::UInt2, BaseColorAddress)
        SHADER_PARAMETER(Core::UInt2, OpacityAddress)
        SHADER_PARAMETER(Core::UInt2, NormalAddress)
        SHADER_PARAMETER(Core::UInt2, ORMAddress)
        SHADER_PARAMETER(Core::UInt2, EmissiveAddress)
        SHADER_PARAMETER(Core::UInt2, TileLayout)
    END_SHADER_PARAMETER_STRUCT(MaterialGPUData)

    static_assert(sizeof(MaterialGPUData) == 176 && alignof(MaterialGPUData) == 16);
    static_assert(offsetof(MaterialGPUData, BaseColor) == 0 && offsetof(MaterialGPUData, EmissiveOpacity) == 16);
    static_assert(offsetof(MaterialGPUData, PBRData) == 32 && offsetof(MaterialGPUData, UVTransform) == 48);
    static_assert(offsetof(MaterialGPUData, SurfaceData) == 64 && offsetof(MaterialGPUData, ShadingModelData) == 80);
    static_assert(offsetof(MaterialGPUData, TextureMask) == 96 && offsetof(MaterialGPUData, ShadingModelID) == 100);
    static_assert(offsetof(MaterialGPUData, Transmission) == 104 && offsetof(MaterialGPUData, RefractionStrength) == 108);
    static_assert(offsetof(MaterialGPUData, AbsorptionThickness) == 112);

    static_assert(offsetof(MaterialGPUData, BaseColorAddress) == 128 && offsetof(MaterialGPUData, TileLayout) == 168);

    BEGIN_SHADER_PARAMETER_STRUCT(MaterialTableParameters)
        SHADER_PARAMETER(uint32_t, MaterialID)
        SHADER_PARAMETER_RDG_STRUCTURED_BUFFER(MaterialGPUData, MaterialBuffer)
        SHADER_PARAMETER_STRUCT_INCLUDE(MaterialTextureParameters, TextureData)
        SHADER_PARAMETER_STRUCT_INCLUDE(MaterialSamplerParameters, SamplerData)
    END_SHADER_PARAMETER_STRUCT(MaterialTableParameters)

    struct MaterialTableStats
    {
        uint32_t RegisteredMaterialCount = 0;
        uint32_t ActiveMaterialCount = 0;
        uint32_t DirtyMaterialCount = 0;
        uint32_t Capacity = 0;
        uint32_t ResizeCount = 0;
        uint32_t PendingReleaseCount = 0;
        uint32_t UploadedMaterialCount = 0;
        uint32_t UploadRanges = 0;
        uint32_t TextureResourceCount = 0;
        uint32_t SamplerResourceCount = 0;
        uint32_t VirtualTextureCount = 0;
        uint32_t VirtualTextureEntries = 0;
        uint64_t VirtualTextureBytes = 0;
        uint64_t UploadedBytes = 0;
        uint64_t BufferBytes = 0;
        uint64_t UsedBytes = 0;
        uint64_t GraphNumber = 0;
    };

    struct MaterialSlotInfo
    {
        MaterialID ID = 0;
        MaterialGPUData Data{};
        uint64_t ParameterRevision = 0;
        uint64_t LastUploadGraph = 0;
        bool bDirty = false;
    };

    // Borrowed for inspection on the render thread only. The manager owns the physical allocation.
    struct MaterialVirtualTextureAtlas
    {
        const char* Name;
        RenderCore::VirtualTexture* Texture;
        uint32_t TextureCount;
        uint32_t PageSize;
    };

    // Render thread only. The first reference in a graph schedules its pending uploads.
    class ENGINE_API MaterialShaderParameterManager
    {
    public:
        static MaterialShaderParameterManager& Get();
        void Release();
        MaterialID RegisterMaterial(const MaterialRenderProxy* proxy, RenderCore::RenderGraphBuilder& builder);
        RenderCore::RenderGraphBufferSRVRef UpdateGPUResources(RenderCore::RenderGraphBuilder& builder,
                                                              RHI::EQueueType reader = RHI::EQueueType::Graphics);
        void Bind(const MaterialRenderProxy* proxy, RenderCore::RenderGraphBuilder& builder, MaterialTableParameters& out,
                  RHI::EQueueType reader = RHI::EQueueType::Graphics);
        MaterialTableStats GetStatistics() const;
        std::vector<MaterialVirtualTextureAtlas> GetVirtualTextureAtlases() const;
        MaterialSlotInfo Inspect(const MaterialRenderProxy* proxy) const;

    private:
        MaterialShaderParameterManager();
        ~MaterialShaderParameterManager();
        struct State;
        std::unique_ptr<State> m_State;
    };

    ENGINE_API void BuildShaderParameters(const MaterialRenderProxy* proxy, RenderCore::RenderGraphBuilder& builder,
                                          MaterialTableParameters& outParams);
    ENGINE_API void BuildShaderParameters(const MaterialRenderProxy* proxy, RenderCore::RenderGraphBuilder& builder,
                                          MaterialShaderParameters& outParams);
}
