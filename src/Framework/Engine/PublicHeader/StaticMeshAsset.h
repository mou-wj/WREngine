#pragma once
#include "Asset.h"
#include "AssetResourceMgr.h"

namespace Engine {
class StaticMesh;
enum class EBasicMeshShape;

class ENGINE_API StaticMeshAsset : public IAsset
{
public:
    explicit StaticMeshAsset(const std::string& path);
    ~StaticMeshAsset() override;
    // Creates an in-memory asset using Engine's existing geometry generators.
    static std::shared_ptr<StaticMeshAsset> CreateShape(EBasicMeshShape shape);
    // Adopt a mesh reconstructed from project data, without loading a source file.
    static std::shared_ptr<StaticMeshAsset> Create(const std::string& name, std::shared_ptr<StaticMesh> mesh);
    const std::string& GetName() const override { return m_Name; }
    const std::string& GetPath() const override { return m_Path; }
    bool Load() override;
    AssetResourceKey GetResourceKey() const { return m_ResourceKey; }
    // Borrowed while this asset is held. Use the resource manager for independent ownership.
    StaticMesh* GetMesh() const { return AssetResourceMgr::FindStaticMesh(m_ResourceKey).get(); }

private:
    void SetSourcePath(const std::string& path) override { m_Path=path; }
    std::string m_Name;
    std::string m_Path;
    AssetResourceKey m_ResourceKey = AssetResourceKey::Invalid;
};

}
