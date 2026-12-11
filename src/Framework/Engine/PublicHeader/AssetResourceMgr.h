#pragma once

#include "EngineExport.h"
#include <cstdint>
#include <memory>

namespace RenderCore { class RenderTexture; }

namespace Engine
{
    class TextureAsset;
    class StaticMeshAsset;
    class MaterialAsset;
    class StaticMesh;
    class Material;

    // Runtime identity. File moves do not change it and project archives do not serialize it.
    enum class AssetResourceKey : uint64_t { Invalid };

    class ENGINE_API AssetResourceMgr
    {
    public:
        // Return a shared resource, or nullptr if the key is expired or belongs to another resource type.
        static std::shared_ptr<RenderCore::RenderTexture> FindTexture(AssetResourceKey key);
        static std::shared_ptr<StaticMesh> FindStaticMesh(AssetResourceKey key);
        static std::shared_ptr<Material> FindMaterial(AssetResourceKey key);

        // Control thread, after the owning scene has finished using retired resources on the GPU.
        static void ReleaseUnused();

    private:
        friend class TextureAsset;
        friend class StaticMeshAsset;
        friend class MaterialAsset;
        friend class EngineModule;

        static bool LoadTexture(AssetResourceKey key, const std::shared_ptr<TextureAsset>& asset);
        static bool LoadStaticMesh(AssetResourceKey key, const std::shared_ptr<StaticMeshAsset>& asset);
        static bool LoadMaterial(AssetResourceKey key, const std::shared_ptr<MaterialAsset>& asset);
        static void RegisterTexture(AssetResourceKey key, const std::shared_ptr<TextureAsset>& asset,
                                    std::shared_ptr<RenderCore::RenderTexture> texture);
        static void RegisterStaticMesh(AssetResourceKey key, const std::shared_ptr<StaticMeshAsset>& asset,
                                       std::shared_ptr<StaticMesh> mesh);
        static void RegisterMaterial(AssetResourceKey key, const std::shared_ptr<MaterialAsset>& asset,
                                     std::shared_ptr<Material> material);
        static void Clear();
    };
}
