#pragma once

#include "ScreenProbeGather.h"
#include <array>

namespace Renderer
{
    BEGIN_SHADER_PARAMETER_STRUCT(ScreenProbeTemporalParameters)
        SHADER_PARAMETER_STRUCT_REFERENCE(GBufferInputParameters, GBuffer)
        SHADER_PARAMETER(Core::Float4x4, CurrentInverseViewProjection)
        SHADER_PARAMETER(Core::Float4x4, PreviousViewProjection)
        SHADER_PARAMETER(Core::Float4x4, PreviousInverseViewProjection)
        SHADER_PARAMETER(Core::UInt2, FilterSize)
        SHADER_PARAMETER(Core::UInt2, GeometrySize)
        SHADER_PARAMETER(uint32_t, bHistoryValid)
        SHADER_PARAMETER(float, HistoryWeightLimit)
        SHADER_PARAMETER(uint32_t, bUseVariance)
        // Keep storage images in low automatic binding slots on GL 4.3.
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, CurrentLighting)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, CurrentGeometry)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, CurrentMoments)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, RawGI)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, PreviousLighting)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, PreviousGeometry)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, PreviousMoments)
    END_SHADER_PARAMETER_STRUCT(ScreenProbeTemporalParameters)

    struct ScreenProbeFilterInput
    {
        RenderCore::RenderGraphTextureRef RawGI = nullptr;
        RenderCore::RenderGraphTextureRef Output = nullptr;
        RenderCore::RenderGraphTextureRef SceneColor = nullptr;
        GBufferInputParameters GBuffer{};
        Core::Float4x4 ViewProjection = Core::Float4x4::Identity();
        Core::Float4x4 InverseViewProjection = Core::Float4x4::Identity();
        Core::Float3 CameraPosition{};
        float HistoryWeightLimit = 0.90f;
        uint32_t SpatialIterations = 1;
        bool bUseVariance = false;
    };

    struct ScreenProbeFilterOutput
    {
        RenderCore::RenderGraphTextureRef Temporal = nullptr;
        RenderCore::RenderGraphTextureRef Geometry = nullptr;
        RenderCore::RenderGraphTextureRef Moments = nullptr;
        bool bHistoryValid = false;
    };

    // One update per submitted graph. Retire its last output access before destruction or resizing.
    class RENDERER_API ScreenProbeFilter
    {
    public:
        ScreenProbeFilter() = default;
        ScreenProbeFilter(const ScreenProbeFilter&) = delete;
        ScreenProbeFilter& operator=(const ScreenProbeFilter&) = delete;

        void Invalidate();
        uint32_t GetSamplePhase() const { return m_SamplePhase; }
        // Reserves one history slot. The caller must dispatch the temporal kernel once in the same graph.
        ScreenProbeFilterOutput PrepareTemporalPass(RenderCore::RenderGraphBuilder& builder, const ScreenProbeFilterInput& input,
            ScreenProbeTemporalParameters& temporal);
        ScreenProbeFilterOutput AddPasses(RenderCore::RenderGraphBuilder& builder, const ScreenProbeFilterInput& input);

    private:
        struct History
        {
            RenderCore::RenderTextureSP Lighting;
            RenderCore::RenderTextureSP Geometry;
            RenderCore::RenderTextureSP Moments;
        };

        std::array<History, 2> m_History{};
        Core::UInt2 m_Size{};
        Core::UInt2 m_GeometrySize{};
        Core::Float3 m_PreviousCamera{};
        Core::Float4x4 m_PreviousViewProjection = Core::Float4x4::Identity();
        Core::Float4x4 m_PreviousInverseViewProjection = Core::Float4x4::Identity();
        uint32_t m_NextHistorySlot = 0;
        uint32_t m_SamplePhase = 1;
        bool m_bHistoryValid = false;
        bool m_bUseVariance = false;
    };
}
