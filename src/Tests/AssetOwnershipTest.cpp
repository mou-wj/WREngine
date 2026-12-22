#include "TestBase.h"
#include "AssetManager.h"
#include "AssetResourceMgr.h"
#include "Material.h"
#include "RenderResource.h"
#include "StaticMeshComponent.h"
#include "PathInfo.h"
#include <atomic>
#include <algorithm>
#include <latch>
#include <set>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace Test {
namespace {
void Require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

float Roughness(Engine::MaterialInterface* material)
{
    float result = 0;
    Require(material->GetRenderProxy()->GetValue<Engine::EMaterialParameterSemantic::Roughness, Engine::FScalarType>(
        "Roughness", result), "Missing roughness parameter");
    return result;
}

struct LoadGate
{
    std::promise<void> Started;
    std::promise<void> Release;
    std::shared_future<void> Ready = Release.get_future().share();
    std::atomic<int> Loads = 0;
};
LoadGate Gate;

class CountingAsset : public Engine::IAsset
{
public:
    explicit CountingAsset(const std::string& path) : m_Path(path) {}
    const std::string& GetPath() const override { return m_Path; }
    const std::string& GetName() const override { return m_Name; }
    bool Load() override
    {
        if (++Gate.Loads == 1) Gate.Started.set_value();
        Gate.Ready.wait();
        return true;
    }
private:
    std::string m_Path;
    std::string m_Name = "CountingAsset";
};

const unsigned workerCount = std::clamp(std::thread::hardware_concurrency(), 1u, 4u);
std::latch parentsReady(workerCount);
std::latch dependenciesQueued(1);

class NestedAsset : public CountingAsset
{
public:
    using CountingAsset::CountingAsset;
    bool Load() override
    {
        if (GetPath().ends_with(".parent"))
        {
            parentsReady.count_down();
            dependenciesQueued.wait();
            return Engine::AssetManager::Get().LoadSync<CountingAsset>(GetPath() + ".child") != nullptr;
        }
        return true;
    }
};

class WrongTypeAsset : public CountingAsset
{
public:
    using CountingAsset::CountingAsset;
};

void TestResourceLifetime(Engine::AssetManager& manager, const std::string& path)
{
    using namespace Engine;
    namespace fs = std::filesystem;
    const std::string moved = path + ".moved.json";
    auto asset = manager.LoadSync<MaterialAsset>(path);
    const auto key = asset->GetResourceKey();
    auto resource = AssetResourceMgr::FindMaterial(key);
    Require(resource && resource.get() == asset->GetMaterial(), "Material key did not resolve the loaded resource");

    manager.WaitForLoads();
    fs::rename(path, moved);
    manager.UpdateSourcePaths(path, moved);
    Require(manager.LoadSync<MaterialAsset>(moved) == asset && asset->GetResourceKey() == key,
        "Moving the file changed the resource identity");

    fs::copy_file(moved, path, fs::copy_options::overwrite_existing);
    auto replacement = manager.LoadSync<MaterialAsset>(path);
    Require(replacement && replacement->GetResourceKey() != key && replacement->GetMaterial() != resource.get(),
        "Reimport at the same path reused a different generation's resource");

    std::weak_ptr<MaterialAsset> removedAsset = asset;
    fs::remove(moved);
    manager.UpdateSourcePaths(moved, {});
    Require(asset->GetPath().empty() && !manager.GetAssetShared<MaterialAsset>(moved),
        "Deleted material remained discoverable by its file path");
    asset.reset();
    Require(removedAsset.expired() && AssetResourceMgr::FindMaterial(key) == resource &&
        std::abs(Roughness(resource.get()) - 0.5f) < 0.0001f, "Deleting the file or its asset destroyed the runtime material");

    auto mesh = StaticMeshAsset::Create("Runtime mesh", std::make_shared<StaticMesh>(std::make_shared<StaticMeshRenderData>()));
    auto texture = TextureAsset::Create("Runtime texture", std::make_shared<RenderCore::RenderTexture>(RHI::RHITextureDesc{}));
    const auto meshKey = mesh->GetResourceKey();
    const auto textureKey = texture->GetResourceKey();
    Require(meshKey != textureKey && meshKey != key && textureKey != key, "Resource keys collided across managers");
    Require(!AssetResourceMgr::FindTexture(meshKey) && !AssetResourceMgr::FindStaticMesh(key) &&
        !AssetResourceMgr::FindMaterial(textureKey), "A resource key resolved to the wrong type");
    mesh.reset();
    texture.reset();
    Require(AssetResourceMgr::FindStaticMesh(meshKey) && AssetResourceMgr::FindTexture(textureKey),
        "Destroying asset metadata removed its runtime resource");
    AssetResourceMgr::ReleaseUnused();
    Require(!AssetResourceMgr::FindStaticMesh(meshKey) && !AssetResourceMgr::FindTexture(textureKey),
        "Unused runtime mesh or texture leaked after collection");
    Require(AssetResourceMgr::FindMaterial(key) == resource, "Collection invalidated a retained runtime material");
    resource.reset();
    Require(!AssetResourceMgr::FindMaterial(key), "Material leaked after the final runtime reference was released");
}
}

class AssetOwnershipTest : public TestBase
{
public:
    void Setup() override
    {
        const auto directory = std::filesystem::path(Core::GetProjectDir()) /
            "out/diagnostics/asset-ownership-fixture";
        std::filesystem::create_directories(directory);
        std::ofstream file(directory / "material.json");
        file << R"({
            "version": 1,
            "name": "AssetOwnershipFixture",
            "blendMode": "Opaque",
            "shadingModel": "Lit",
            "scalarParameters": { "roughness": 0.5, "metallic": 0.0 },
            "vectorParameters": { "baseColor": [1.0, 1.0, 1.0, 1.0] }
        })";
        if (!file) throw std::runtime_error("Cannot write asset ownership fixture");
    }
    void Teardown() override
    {
        Engine::AssetManager::Get().Clear();
        Engine::AssetResourceMgr::ReleaseUnused();
    }

    void Run() override
    {
        using namespace Engine;
        auto& manager = AssetManager::Get();
        const auto path = Core::GetProjectDir() + "/out/diagnostics/asset-ownership-fixture/material.json";
        auto asset = manager.LoadSync<MaterialAsset>(path);
        auto* base = asset->GetMaterial();
        Require(std::abs(Roughness(base) - 0.5f) < 0.0001f, "Grouped material JSON was not applied");
        Require(manager.LoadSync<MaterialAsset>(path + "/../material.json") == asset,
                "Normalized paths did not share an asset");
        Require(manager.GetByName<MaterialAsset>("AssetOwnershipFixture") == asset.get(), "Asset name index is incorrect");

        StaticMeshComponent first;
        StaticMeshComponent second;
        first.SetMaterial(0, base);
        second.SetMaterial(0, base);
        Require(first.GetMaterial(0) == base && second.GetMaterial(0) == base,
                "Components should initially share the base material");
        Require(!first.GetMaterialInstance(0) && !second.GetMaterialInstance(0),
                "Material instances must be lazy");

        first.SetMaterialParameterValue<EMaterialParameterSemantic::Roughness, FScalarType>(0, "Roughness", 0.9f);
        auto* instance = first.GetMaterialInstance(0);
        Require(instance && first.GetOrCreateMaterialInstance(0) == instance, "Instance was not reused");
        Require(!second.GetMaterialInstance(0) && std::abs(Roughness(second.GetMaterial(0)) - 0.5f) < 0.0001f,
                "An instance edit changed another component");
        Require(std::abs(Roughness(first.GetMaterial(0)) - 0.9f) < 0.0001f, "Instance override was not applied");
        base->SetParameterValue<EMaterialParameterSemantic::Metallic, FScalarType>("Metallic", 0.25f);
        float metallic = 0;
        Require(instance->GetRenderProxy()->GetValue<EMaterialParameterSemantic::Metallic, FScalarType>("Metallic", metallic)
                && std::abs(metallic - 0.25f) < 0.0001f, "Parent changes did not invalidate the instance proxy");
        Require(std::abs(Roughness(instance) - 0.9f) < 0.0001f, "Parent update lost the instance override");
        first.ResetMaterialInstance(0);
        Require(!first.GetMaterialInstance(0) && first.GetMaterial(0) == base, "Reset did not restore the base material");

        std::weak_ptr<MaterialAsset> lifetime = asset;
        first.SetMaterialParameterValue<EMaterialParameterSemantic::Roughness, FScalarType>(0, "Roughness", 0.7f);
        manager.Clear();
        asset.reset();
        Require(!lifetime.expired() && std::abs(Roughness(first.GetMaterial(0)) - 0.7f) < 0.0001f,
                "Clear destroyed a material still in use");
        asset = manager.LoadSync<MaterialAsset>(path);
        Require(asset.get() == lifetime.lock().get(), "A live asset was duplicated after Clear");
        manager.Unload(path);
        asset.reset();
        first.SetMaterial(0, nullptr);
        Require(!lifetime.expired(), "Second component lost its material owner");
        second.SetMaterial(0, nullptr);
        Require(lifetime.expired(), "Material dependency leaked after the last component released it");
        TestResourceLifetime(manager, path);

        auto started = Gate.Started.get_future();
        std::shared_ptr<CountingAsset> results[2];
        std::atomic<int> callbacks = 0;
        const auto countingPath = Core::GetProjectDir() + "/out/diagnostics/counting.asset";
        for (int i = 0; i < 2; ++i)
        {
            manager.LoadAsync<CountingAsset>(countingPath, [&, i](std::shared_ptr<CountingAsset> value) {
                results[i] = value;
                Require(manager.GetAssetShared<CountingAsset>(countingPath) == value,
                        "Load callback cannot reenter the manager");
                ++callbacks;
            });
            if (i == 0) started.wait();
        }
        Gate.Release.set_value();
        manager.WaitForLoads();
        Require(callbacks == 2 && Gate.Loads == 1 && results[0] == results[1],
                "Concurrent requests were not coalesced or a callback was lost");
        // Occupy all workers, then enqueue their dependencies behind them.
        std::mutex workerMutex;
        std::set<std::thread::id> workers;
        std::atomic<unsigned> delivered = 0;
        const auto record = [&](const auto& value)
        {
            if (value)
            {
                std::lock_guard lock(workerMutex);
                workers.insert(std::this_thread::get_id());
                ++delivered;
            }
        };
        for (unsigned i = 0; i < workerCount; ++i)
        {
            manager.LoadAsync<NestedAsset>(countingPath + std::to_string(i) + ".parent", record);
        }
        parentsReady.wait();
        for (unsigned i = 0; i < workerCount; ++i)
        {
            const auto path = countingPath + std::to_string(i) + ".parent.child";
            for (int j = 0; j < 16; ++j)
            {
                manager.LoadAsync<CountingAsset>(path, record);
            }
        }
        const auto unloadedPath = countingPath + ".unloaded";
        std::shared_ptr<CountingAsset> unloaded;
        manager.LoadAsync<CountingAsset>(unloadedPath, [&](auto value) { unloaded = std::move(value); });
        manager.Unload(unloadedPath);
        dependenciesQueued.count_down();
        manager.WaitForLoads();
        const auto resident = manager.GetResidentAssets();
        Require(unloaded && std::find(resident.begin(), resident.end(), unloaded) == resident.end(),
            "An unloaded queued request restored asset residency");
        Require(delivered == workerCount * 17 && Gate.Loads == 2 + workerCount && workers.size() <= workerCount,
            "Nested requests lost callbacks, repeated work or exceeded the worker budget");
        std::cout << "ASSET_POOL_OK workers=" << workers.size() << " callbacks=" << delivered << std::endl;

        bool rejected = false;
        try { manager.LoadSync<WrongTypeAsset>(countingPath); }
        catch (const std::invalid_argument&) { rejected = true; }
        Require(rejected, "A cached asset was returned as the wrong type");
        std::cout << "Asset and runtime resource lifetimes, material instances, indexing and request coalescing passed" << std::endl;
    }
};

REGISTER_RENDER_TEST("AssetOwnershipTest", AssetOwnershipTest);
}
