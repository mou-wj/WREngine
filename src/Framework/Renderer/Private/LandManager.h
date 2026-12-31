#pragma once

#include "RenderGraphResource.h"
#include "Vector.hpp"
#include <memory>

namespace Engine
{
    struct SceneSetting;
    class SceneViewFamily;
    class StaticMeshComponent;
    class StaticMeshProxy;
}

namespace RenderCore { class RenderGraphBuilder; }

namespace Renderer
{
    class LandManager
    {
    public:
        LandManager();
        ~LandManager();

        // Returns true when the instance table and cached shadow maps need updating.
        bool Update(const Engine::SceneSetting& settings, const Engine::SceneViewFamily& views);
        Engine::StaticMeshProxy* GetSurface() const { return m_Proxy.get(); }
        void AddGridPass(RenderCore::RenderGraphBuilder& builder, const Engine::SceneViewFamily& views,
            RenderCore::RenderGraphTextureRef color, RenderCore::RenderGraphTextureRef depth) const;

    private:
        std::unique_ptr<Engine::StaticMeshComponent> m_Surface;
        std::unique_ptr<Engine::StaticMeshProxy> m_Proxy;
        Core::Float3 m_BaseColor{};
        float m_Roughness = 0;
        float m_Metallic = 0;
        float m_Height = 0;
        float m_HalfExtent = 64;
        bool m_bDrawGrid = false;
    };
}
