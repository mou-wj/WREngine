#include "AssetResourceMgr.h"
#include "Log.h"
#include "Asset.h"
#include "Material.h"
#include "MaterialAsset.h"
#include "RenderResource.h"
#include "RenderThread.h"
#include "StaticMesh.h"
#include "StaticMeshAsset.h"
#include "TextureAsset.h"
#include "stb_image.h"
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace Engine
{
    namespace
    {
        template<typename Resource>
        class ResourceTable
        {
        public:
            static ResourceTable& Get()
            {
                static ResourceTable table;
                return table;
            }

            std::shared_ptr<Resource> Find(AssetResourceKey key) const
            {
                std::lock_guard lock(m_Mutex);
                const auto found = m_Entries.find(key);
                return found != m_Entries.end() ? found->second.ResourceRef.lock() : nullptr;
            }

            void Register(AssetResourceKey key, const std::shared_ptr<IAsset>& asset, std::shared_ptr<Resource> resource)
            {
                if (key == AssetResourceKey::Invalid || !resource)
                {
                    throw std::invalid_argument("Asset resource registration requires a valid key and resource");
                }
                const Entry entry{asset, resource, std::move(resource)};
                bool inserted;
                {
                    std::lock_guard lock(m_Mutex);
                    inserted = m_Entries.try_emplace(key, entry).second;
                }
                if (!inserted)
                {
                    throw std::logic_error("An asset resource key was registered twice");
                }
            }

            void ReleaseUnused()
            {
                std::vector<std::shared_ptr<Resource>> retired;
                {
                    std::lock_guard lock(m_Mutex);
                    for (auto it = m_Entries.begin(); it != m_Entries.end();)
                    {
                        auto& entry = it->second;
                        if (entry.Asset.expired() && entry.ResidentResource)
                        {
                            // Keep weak lookup available for callers that retained the resource directly.
                            retired.push_back(std::move(entry.ResidentResource));
                        }
                        if (entry.ResourceRef.expired())
                        {
                            it = m_Entries.erase(it);
                        }
                        else
                        {
                            ++it;
                        }
                    }
                }
                // Destruction of dependent assets and RHI resources happens outside the table lock.
                if (!retired.empty())
                {
                    RenderCore::ExecuteSync("Release unused asset resources", [&] { retired.clear(); });
                }
            }

            void Clear()
            {
                decltype(m_Entries) retired;
                {
                    std::lock_guard lock(m_Mutex);
                    retired.swap(m_Entries);
                }
            }

        private:
            struct Entry
            {
                std::weak_ptr<IAsset> Asset;
                std::weak_ptr<Resource> ResourceRef;
                std::shared_ptr<Resource> ResidentResource;
            };

            mutable std::mutex m_Mutex;
            std::unordered_map<AssetResourceKey, Entry> m_Entries;
        };
    }

    std::shared_ptr<RenderCore::RenderTexture> AssetResourceMgr::FindTexture(AssetResourceKey key)
    {
        return ResourceTable<RenderCore::RenderTexture>::Get().Find(key);
    }

    bool AssetResourceMgr::LoadTexture(AssetResourceKey key, const std::shared_ptr<TextureAsset>& asset)
    {
        const auto& path = asset->GetPath();
        int width, height;
        std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
            stbi_load(path.c_str(), &width, &height, nullptr, STBI_rgb_alpha), stbi_image_free);
        if (!pixels)
        {
            LOG_ERROR("Cannot decode texture %s", path.c_str());
            return false;
        }

        RenderCore::RenderTextureSP texture;
        RenderCore::ExecuteSync("Upload asset texture", [&]
        {
            texture = RenderCore::CreateTextureRGBA8(path, width, height, pixels.get());
        });
        if (!texture)
        {
            return false;
        }
        RegisterTexture(key, asset, std::move(texture));
        return true;
    }

    void AssetResourceMgr::RegisterTexture(AssetResourceKey key, const std::shared_ptr<TextureAsset>& asset,
                                          std::shared_ptr<RenderCore::RenderTexture> texture)
    {
        ResourceTable<RenderCore::RenderTexture>::Get().Register(key, asset, std::move(texture));
    }

    std::shared_ptr<StaticMesh> AssetResourceMgr::FindStaticMesh(AssetResourceKey key)
    {
        return ResourceTable<StaticMesh>::Get().Find(key);
    }

    void AssetResourceMgr::RegisterStaticMesh(AssetResourceKey key, const std::shared_ptr<StaticMeshAsset>& asset,
                                             std::shared_ptr<StaticMesh> mesh)
    {
        if (!mesh || mesh->GetAsset())
        {
            throw std::invalid_argument("Mesh must be valid and have no existing asset association");
        }
        mesh->SetAsset(asset);
        ResourceTable<StaticMesh>::Get().Register(key, asset, std::move(mesh));
    }

    std::shared_ptr<Material> AssetResourceMgr::FindMaterial(AssetResourceKey key)
    {
        return ResourceTable<Material>::Get().Find(key);
    }

    void AssetResourceMgr::RegisterMaterial(AssetResourceKey key, const std::shared_ptr<MaterialAsset>& asset,
                                           std::shared_ptr<Material> material)
    {
        if (!material)
        {
            throw std::invalid_argument("Cannot register a null material");
        }
        material->m_OwnerAsset = asset;
        ResourceTable<Material>::Get().Register(key, asset, std::move(material));
    }

    void AssetResourceMgr::ReleaseUnused()
    {
        ResourceTable<StaticMesh>::Get().ReleaseUnused();
        ResourceTable<Material>::Get().ReleaseUnused();
        ResourceTable<RenderCore::RenderTexture>::Get().ReleaseUnused();
    }

    void AssetResourceMgr::Clear()
    {
        ResourceTable<StaticMesh>::Get().Clear();
        ResourceTable<Material>::Get().Clear();
        ResourceTable<RenderCore::RenderTexture>::Get().Clear();
    }
}
