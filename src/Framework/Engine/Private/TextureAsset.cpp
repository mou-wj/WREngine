#include "TextureAsset.h"
#include "AssetManager.h"
#include "PathInfo.h"

namespace Engine {
TextureAsset::TextureAsset(const std::string& path) : m_Name(Core::GetFileName(path)), m_Path(path) {}
bool TextureAsset::Load()
{
    if (m_ResourceKey != AssetResourceKey::Invalid)
    {
        return GetTexture() != nullptr;
    }
    const auto key = AssetManager::AllocateResourceKey();
    if (!AssetResourceMgr::LoadTexture(key, std::static_pointer_cast<TextureAsset>(shared_from_this())))
    {
        return false;
    }
    m_ResourceKey = key;
    return true;
}
std::shared_ptr<TextureAsset> TextureAsset::Create(const std::string& name, std::shared_ptr<RenderCore::RenderTexture> texture)
{
    auto asset = std::make_shared<TextureAsset>(name);
    asset->m_Path.clear();
    const auto key = AssetManager::AllocateResourceKey();
    AssetResourceMgr::RegisterTexture(key, asset, std::move(texture));
    asset->m_ResourceKey = key;
    return asset;
}
}
