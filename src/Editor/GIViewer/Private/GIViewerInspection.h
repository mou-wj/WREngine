#pragma once

#include "GIViewerRenderer.h"

namespace Renderer
{
    struct ScreenProbeGatherOutput;
    struct ScreenProbeFilterOutput;
    struct ReflectionsOutput;
    struct GBufferInputParameters;
    struct SurfaceCacheMaterialParameters;
    struct SurfaceCacheLightingParameters;
    struct WorldRadianceCacheParameters;
    struct VoxelLightingParameters;
}

namespace Editor
{
    class GIViewerInspection
    {
    public:
        void Begin();
        void End();
        void Reset();
        void Capture(RenderCore::RenderGraphBuilder& builder, RenderCore::RenderGraphTextureRef output,
            RenderCore::RenderGraphTextureRef depth, Core::UInt2 pixel, ELumenViewerMode mode,
            const Renderer::ScreenProbeGatherOutput* probes = nullptr, uint32_t tileSize = 0,
            const Renderer::ScreenProbeFilterOutput* filter = nullptr);
        void CaptureReflection(RenderCore::RenderGraphBuilder& builder, RenderCore::RenderGraphTextureRef output,
            Core::UInt2 pixel, ELumenViewerMode mode, const Renderer::ReflectionsOutput& reflections,
            const Renderer::GBufferInputParameters& gbuffer);
        void CaptureWorld(RenderCore::RenderGraphBuilder& builder, RenderCore::RenderGraphTextureRef output,
            Core::UInt2 pixel, const Renderer::WorldRadianceCacheParameters& world, const Renderer::VoxelLightingParameters* voxels, uint32_t slice);
        void CaptureCard(RenderCore::RenderGraphBuilder& builder, RenderCore::RenderGraphTextureRef output,
            const Engine::SceneView& view, Core::UInt2 pixel, const Renderer::SurfaceCacheMaterialParameters& material,
            const Renderer::SurfaceCacheLightingParameters& lighting, RenderCore::RenderGraphTextureRef previous,
            ELumenViewerCardView channel, bool bShowData);
        const LumenViewerDebugSample* GetSample() const { return m_bReady ? &m_Sample : nullptr; }

    private:
        RenderCore::RenderGraphBufferUAVRef Prepare(RenderCore::RenderGraphBuilder& builder,
            RenderCore::RenderGraphTextureRef output, Core::UInt2 pixel, ELumenViewerMode mode);
        void AddReadback(RenderCore::RenderGraphBuilder& builder, RenderCore::RenderGraphBufferRef buffer, uint32_t words);

        std::unique_ptr<RenderCore::RenderBuffer> m_Buffer;
        LumenViewerDebugSample m_Request;
        LumenViewerDebugSample m_Sample;
        RHI::RHIFence m_Fence{};
        void* m_Mapped = nullptr;
        uint32_t m_Words = 0;
        bool m_bSubmitted = false;
        bool m_bReady = false;
    };
}
