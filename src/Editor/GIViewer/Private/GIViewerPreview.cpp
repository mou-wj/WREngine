#include "GIViewerPreview.h"

#include "PrimitiveComponent.h"
#include "RenderGraphBuilder.h"
#include "RenderThread.h"
#include "RHIApi.h"
#include "SceneInterface.h"
#include "Transform.hpp"
#include "BVH.hpp"
#include "imgui.h"
#include <algorithm>
#include <cmath>

namespace Editor
{
    GIViewerPreview::~GIViewerPreview()
    {
        Reset();
    }

    void GIViewerPreview::WaitForLastDraw()
    {
        if (!m_Color || !RHI::GRHIApi)
        {
            return;
        }

        const auto fence = m_Color->GetTracker().GetLastAccessFence();
        if (fence.Value != 0)
        {
            RHI::GRHIApi->GetQueue(fence.QueueType)->WaitValue(fence.Value);
        }
    }

    void GIViewerPreview::Reset()
    {
        RenderCore::ExecuteSync("Release GI preview", [this]
        {
            m_Renderer.Reset(m_Color.get());
            m_Color.reset();
        });
        m_CameraScene = nullptr;
        m_DragButton = -1;
        m_bDragging = false;
        m_bResetCachePending = false;
    }

    void GIViewerPreview::ResetCache()
    {
        m_bResetCachePending = true;
    }

    void GIViewerPreview::ResetCamera(const GIViewerSource& source)
    {
        if (!source.Scene || !source.View)
        {
            return;
        }

        const auto& view = *source.View;
        const auto& matrix = view.ViewMatrix;
        const auto orbit = Core::Normalize(Core::Float3{matrix(2, 0), matrix(2, 1), matrix(2, 2)});
        m_Yaw = std::atan2(orbit.Z, orbit.X);
        m_Pitch = std::clamp(std::asin(std::clamp(orbit.Y, -1.0f, 1.0f)), -1.56f, 1.56f);
        m_MaxDistance = std::max(10.0f, view.FarClip * 0.8f);
        m_FovY = view.ProjectionMatrix(3, 3) == 0.0f ?
            2.0f * std::atan(1.0f / view.ProjectionMatrix(1, 1)) : Core::DegToRad(45.0f);

        Core::Ray ray;
        float maxDistance = 0.0f;
        Engine::ScenePickResult hit;
        const Core::Float2 center{view.Viewport.Width * 0.5f, view.Viewport.Height * 0.5f};
        m_Distance = 5.0f;
        if (view.MakeRay(center, ray, maxDistance) && source.Scene->Raycast(ray, maxDistance, hit))
        {
            auto focusDepthPoint = hit.WorldPosition;
            if (const auto* primitive = dynamic_cast<const Engine::PrimitiveComponent*>(hit.Component))
            {
                const auto& bounds = primitive->GetBounds();
                if (!bounds.Box.IsEmpty())
                {
                    focusDepthPoint = bounds.Box.GetCenter();
                }
            }
            // Keep the host framing while placing the orbit pivot at the mesh's center depth.
            m_Distance = std::clamp(Core::Dot(view.CameraWorldPos - focusDepthPoint, orbit), 0.05f, m_MaxDistance);
        }
        m_Focus = view.CameraWorldPos - OrbitDirection() * m_Distance;
        m_CameraScene = source.Scene;
        m_DragButton = -1;
        m_bDragging = false;
    }

    Core::Float3 GIViewerPreview::OrbitDirection() const
    {
        const float pitchCos = std::cos(m_Pitch);
        return {pitchCos * std::cos(m_Yaw), std::sin(m_Pitch), pitchCos * std::sin(m_Yaw)};
    }

    void GIViewerPreview::UpdateCamera(const GIViewerSource& source)
    {
        if (m_CameraScene != source.Scene)
        {
            ResetCamera(source);
        }

        const auto& input = ImGui::GetIO();
        if (ImGui::IsItemActivated())
        {
            m_bDragging = false;
            m_DragButton = -1;
            for (int button = ImGuiMouseButton_Left; button <= ImGuiMouseButton_Middle; ++button)
            {
                if (ImGui::IsMouseClicked(button))
                {
                    m_DragButton = button;
                    break;
                }
            }
        }

        if (m_DragButton >= 0 && (ImGui::IsItemActive() || ImGui::IsItemDeactivated()))
        {
            // ImGui's drag threshold only accumulates while the button is down.
            const auto delta = m_bDragging ? input.MouseDelta : ImGui::GetMouseDragDelta(m_DragButton, 0.0f);
            const float threshold = m_bDragging ? 0.0f : input.MouseDragThreshold;
            if (delta.x * delta.x + delta.y * delta.y > threshold * threshold)
            {
                m_bDragging = true;
                if (m_DragButton == ImGuiMouseButton_Middle)
                {
                    const auto orbit = OrbitDirection();
                    const auto right = Core::Normalize(Core::Cross(Core::Float3{0, 1, 0}, orbit));
                    const auto up = Core::Cross(orbit, right);
                    m_Focus = m_Focus + (right * -delta.x + up * delta.y) * (0.002f * m_Distance);
                }
                else
                {
                    m_Yaw = std::remainder(m_Yaw - delta.x * 0.008f, 2.0f * Core::Pi<float>());
                    m_Pitch = std::clamp(m_Pitch + delta.y * 0.008f, -1.56f, 1.56f);
                }
            }
        }
        if (!ImGui::IsItemActive())
        {
            m_DragButton = -1;
        }
        if (ImGui::IsItemHovered() && input.MouseWheel != 0.0f)
        {
            m_Distance = std::clamp(m_Distance * std::exp(-input.MouseWheel * 0.16f), 0.05f, m_MaxDistance);
        }
    }

    bool GIViewerPreview::Render(const GIViewerSource& source, Core::Int2 size, ELumenViewerMode mode,
        bool bShowCardData, ELumenViewerCardView cardView, float cardExposureEV,
        const LumenViewerRadiositySettings& radiosity, const LumenViewerWorldCacheSettings& worldCache,
        bool bUseHardwareTracing, const LumenViewerDenoiserSettings& denoiser, std::optional<Core::UInt2> inspectPixel,
        bool bProbeOverlay, bool bProbeOverlayNormal)
    {
        bool hasCache = false;
        RenderCore::ExecuteSync("Draw GI preview", [&]
        {
            if (m_bResetCachePending)
            {
                m_Renderer.Reset(m_Color.get());
                m_bResetCachePending = false;
            }
            hasCache = RenderPreview(source, size, mode, bShowCardData, cardView, cardExposureEV, radiosity,
                worldCache, bUseHardwareTracing, denoiser, inspectPixel, bProbeOverlay, bProbeOverlayNormal);
        });
        return hasCache;
    }

    bool GIViewerPreview::RenderPreview(const GIViewerSource& source, Core::Int2 size, ELumenViewerMode mode,
        bool bShowCardData, ELumenViewerCardView cardView, float cardExposureEV,
        const LumenViewerRadiositySettings& radiosity, const LumenViewerWorldCacheSettings& worldCache,
        bool bUseHardwareTracing, const LumenViewerDenoiserSettings& denoiser, std::optional<Core::UInt2> inspectPixel,
        bool bProbeOverlay, bool bProbeOverlayNormal)
    {
        if (!source.Scene || !source.View || size.X <= 0 || size.Y <= 0)
        {
            return false;
        }
        if (m_CameraScene != source.Scene)
        {
            ResetCamera(source);
        }

        if (!m_Color || m_Color->GetRHI()->GetDesc().Width != static_cast<uint32_t>(size.X) ||
            m_Color->GetRHI()->GetDesc().Height != static_cast<uint32_t>(size.Y))
        {
            WaitForLastDraw();
            RHI::RHITextureDesc desc;
            desc.Width = static_cast<uint32_t>(size.X);
            desc.Height = static_cast<uint32_t>(size.Y);
            desc.Format = RHI::ERHIFormat::R32G32B32A32_Float;
            desc.Usage = RHI::ERHITextureCreateFlag::RenderTarget | RHI::ERHITextureCreateFlag::ShaderResource |
                RHI::ERHITextureCreateFlag::UAV | RHI::ERHITextureCreateFlag::TransferSrc;
            m_Color = std::make_unique<RenderCore::RenderTexture>(desc);
            m_Color->InitRHIResource();
        }

        Engine::SceneView view = *source.View;
        const auto orbit = OrbitDirection();
        view.CameraWorldPos = m_Focus + orbit * m_Distance;
        view.CameraWorldDir = orbit * -1.0f;
        view.ViewMatrix = Core::LookAtRH(view.CameraWorldPos, m_Focus, {0, 1, 0});
        view.Viewport = {0, 0, size.X, size.Y};
        const float aspect = float(size.X) / float(size.Y);
        view.ProjectionMatrix = view.bDepthRangeZeroToOne ? Core::PerspectiveRhZo(m_FovY, aspect, view.NearClip, view.FarClip) :
            Core::PerspectiveRhNo(m_FovY, aspect, view.NearClip, view.FarClip);

        RenderCore::RenderGraphBuilder builder;
        const bool hasCache = m_Renderer.AddPasses(builder, source.Scene, view, m_Color.get(), mode,
            bShowCardData, cardView, cardExposureEV, radiosity, worldCache, bUseHardwareTracing, denoiser, inspectPixel,
            bProbeOverlay, bProbeOverlayNormal);
        builder.Execute();
        m_Renderer.EndDebugFrame();
        return hasCache;
    }
}
