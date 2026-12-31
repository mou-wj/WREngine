#include "LandManager.h"
#include "HintRender.h"
#include "Material.h"
#include "MaterialAsset.h"
#include "SceneInterface.h"
#include "SceneView.h"
#include "Shape.h"
#include "StaticMeshAsset.h"
#include "StaticMeshComponent.h"
#include "StaticMeshProxy.h"
#include <algorithm>
#include <cmath>

namespace Renderer
{
    LandManager::LandManager() = default;
    LandManager::~LandManager() = default;

    bool LandManager::Update(const Engine::SceneSetting& settings, const Engine::SceneViewFamily& views)
    {
        m_bDrawGrid = settings.bDrawGrid;
        m_Height = settings.LandHeight;
        if (!settings.bDrawLand || !Engine::GStaticMesh_Plane)
        {
            const bool bRemove = m_Proxy != nullptr;
            m_Proxy.reset();
            return bRemove;
        }

        if (!m_Surface)
        {
            // Share only the built-in XZ plane geometry. Each scene owns its material.
            auto mesh = std::make_shared<Engine::StaticMesh>(Engine::GStaticMesh_Plane->GetRenderData());
            auto material = std::make_unique<Engine::Material>();
            material->SetShadingModel(Engine::EShadingModel::Lit);
            material->SetTwoSided(true);
            mesh->AddMaterial(Engine::MaterialAsset::Create("", "Land", std::move(material)));
            auto asset = Engine::StaticMeshAsset::Create("Land", std::move(mesh));
            m_Surface = std::make_unique<Engine::StaticMeshComponent>();
            m_Surface->SetStaticMesh(asset->GetMesh());
        }

        if (!m_Proxy || m_BaseColor != settings.LandBaseColor || m_Roughness != settings.LandRoughness ||
            m_Metallic != settings.LandMetallic)
        {
            m_BaseColor = settings.LandBaseColor;
            m_Roughness = settings.LandRoughness;
            m_Metallic = settings.LandMetallic;
            auto* material = m_Surface->GetMaterial(0);
            material->SetParameter("BaseColor", std::array<float, 4>{m_BaseColor.X, m_BaseColor.Y, m_BaseColor.Z, 1});
            material->SetParameter("Roughness", m_Roughness);
            material->SetParameter("Metallic", m_Metallic);
        }

        // Cover all views with one world-anchored plane. Grow in powers of two
        // so orbiting the camera does not invalidate local shadows every frame.
        float extent = m_HalfExtent;
        for (const auto& view : views.GetViews())
        {
            const Core::Float2 corners[] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
            for (float z : {view.bDepthRangeZeroToOne ? 0.0f : -1.0f, 1.0f})
            {
                for (const auto& corner : corners)
                {
                    const auto p = view.InvViewProjectionMatrix * std::array<float, 4>{corner.X, corner.Y, z, 1};
                    if (std::abs(p[3]) > 1e-7f)
                    {
                        extent = std::max(extent, std::max(std::abs(p[0]), std::abs(p[2])) / std::abs(p[3]));
                    }
                }
            }
        }
        if (m_Proxy && extent == m_HalfExtent && m_Surface->GetWorldLocation().Y == m_Height)
        {
            return false;
        }
        while (m_HalfExtent < extent)
        {
            m_HalfExtent *= 2;
        }
        m_Surface->SetWorldLocation({0, m_Height, 0});
        m_Surface->SetWorldScale({m_HalfExtent, 1, m_HalfExtent});
        m_Proxy = std::make_unique<Engine::StaticMeshProxy>(m_Surface.get());
        return true;
    }

    void LandManager::AddGridPass(RenderCore::RenderGraphBuilder& builder, const Engine::SceneViewFamily& views,
        RenderCore::RenderGraphTextureRef color, RenderCore::RenderGraphTextureRef depth) const
    {
        if (!m_bDrawGrid)
        {
            return;
        }
        for (const auto& view : views.GetViews())
        {
            HintRender::AddGridPass(builder, view, color, depth, m_Height, m_Proxy != nullptr);
        }
    }
}
