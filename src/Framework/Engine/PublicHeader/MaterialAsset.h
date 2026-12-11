#pragma once
#include "Asset.h"
#include "AssetResourceMgr.h"

namespace Engine {
class Material;
class TextureAsset;

class ENGINE_API MaterialAsset : public IAsset
{
public:
    explicit MaterialAsset(const std::string& path);
    ~MaterialAsset() override;
    const std::string& GetName() const override { return m_Name; }
    const std::string& GetPath() const override { return m_Path; }
    bool Load() override;
    bool SaveToFile(const std::string& path) const;
    AssetResourceKey GetResourceKey() const { return m_ResourceKey; }
    // Borrowed while this asset is held. Use the resource manager for independent ownership.
    Material* GetMaterial() const { return AssetResourceMgr::FindMaterial(m_ResourceKey).get(); }

    // Embedded and reconstructed materials have metadata but need no separate file.
    static std::shared_ptr<MaterialAsset> Create(
        const std::string& path, const std::string& name, std::unique_ptr<Material> material);

private:
    friend class AssetResourceMgr;
    void SetSourcePath(const std::string& path) override { m_Path=path; }
    std::string m_Name;
    std::string m_Path;
    AssetResourceKey m_ResourceKey = AssetResourceKey::Invalid;
};

}
