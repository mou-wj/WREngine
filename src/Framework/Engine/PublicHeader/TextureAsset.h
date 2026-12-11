#pragma once
#include "Asset.h"
#include "AssetResourceMgr.h"

namespace RenderCore { class RenderTexture; }
namespace Engine {

class ENGINE_API TextureAsset : public IAsset
{
public:
    explicit TextureAsset(const std::string& path);
    const std::string& GetName() const override { return m_Name; }
    const std::string& GetPath() const override { return m_Path; }
    bool Load() override;
    AssetResourceKey GetResourceKey() const { return m_ResourceKey; }
    // Borrowed while this asset is held. Use the resource manager for independent ownership.
    RenderCore::RenderTexture* GetTexture() const { return AssetResourceMgr::FindTexture(m_ResourceKey).get(); }
    static std::shared_ptr<TextureAsset> Create(const std::string& name, std::shared_ptr<RenderCore::RenderTexture> texture);

private:
    void SetSourcePath(const std::string& path) override { m_Path=path; }
    std::string m_Name;
    std::string m_Path;
    AssetResourceKey m_ResourceKey = AssetResourceKey::Invalid;
};

}
