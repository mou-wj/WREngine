#pragma once

#include "Asset.h"
#include "Delegates/AssetDelegates.h"
#include "AssetRegistry.h"
// Compatibility includes: existing callers may still include only AssetManager.h.
#include "TextureAsset.h"
#include "MaterialAsset.h"
#include "StaticMeshAsset.h"
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace Core { class TaskPool; }

namespace Engine {

class ENGINE_API AssetManager
{
public:
    using LoadCallback = std::function<void(AssetSP)>;
    static AssetManager& Get();
    static std::string NormalizePath(const std::string& path);

    template<typename AssetType>
    std::shared_ptr<AssetType> LoadSync(const std::string& path)
    {
        return std::dynamic_pointer_cast<AssetType>(LoadSyncInternal(path, typeid(AssetType),
            [](const std::string& normalized) { return std::make_shared<AssetType>(normalized); }));
    }

    // Completion runs outside manager locks on the load worker, including cache hits.
    template<typename AssetType>
    void LoadAsync(const std::string& path, std::function<void(std::shared_ptr<AssetType>)> callback)
    {
        QueueLoad(path, typeid(AssetType),
            [](const std::string& key) { return std::make_shared<AssetType>(key); },
            [callback = std::move(callback)](AssetSP asset)
            {
                if (callback)
                {
                    callback(std::dynamic_pointer_cast<AssetType>(std::move(asset)));
                }
            });
    }

    template<typename AssetType>
    std::shared_ptr<AssetType> GetAssetShared(const std::string& path) const
    {
        return std::dynamic_pointer_cast<AssetType>(FindLoaded(NormalizePath(path)));
    }

    // Borrowed access for compatibility; retain GetAssetShared when storing a reference.
    template<typename AssetType>
    const AssetType* GetAsset(const std::string& path) const
    {
        return GetAssetShared<AssetType>(path).get();
    }

    template<typename AssetType>
    const AssetType* GetByName(const std::string& name) const
    {
        for (const auto& info : AssetRegistry::Get().GetByName(name))
            if (info.Type == typeid(AssetType))
                if (auto asset = GetAsset<AssetType>(info.Path)) return asset;
        return nullptr;
    }

    // Release file asset residency. Runtime resource retirement is independent.
    AssetDelegates& GetDelegates() { return m_Delegates; }
    void DispatchLoadNotifications();
    void Unload(const std::string& path);
    void UnloadMany(std::span<const std::string> paths);
    void Clear();
    std::vector<AssetSP> GetResidentAssets() const;
    void WaitForLoads();
    // Control thread: WaitForLoads before editing files, then update these tables.
    // Empty destination means deletion.
    // Retargets metadata/cache keys, preserving live resource objects and owners.
    void UpdateSourcePaths(const std::string& source, const std::string& destination);
    void Shutdown();

private:
    friend class TextureAsset;
    friend class StaticMeshAsset;
    friend class MaterialAsset;
    static AssetResourceKey AllocateResourceKey();
    using AssetFactory = std::function<AssetSP(const std::string&)>;
    struct LoadRequest
    {
        explicit LoadRequest(std::type_index type) : Type(type), Future(Promise.get_future().share()) {}
        std::type_index Type;
        std::thread::id Owner;
        std::promise<AssetSP> Promise;
        std::shared_future<AssetSP> Future;
        uint64_t Generation = 0;
        std::vector<LoadCallback> Callbacks;
        bool bKeepResident = true;
    };

    AssetManager();
    ~AssetManager();
    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;
    AssetSP LoadSyncInternal(const std::string& path, std::type_index type, const AssetFactory& factory,
        std::shared_ptr<LoadRequest> queued = nullptr);
    AssetSP FindLoaded(const std::string& path) const;
    void QueueLoad(const std::string& path, std::type_index type, AssetFactory factory, LoadCallback callback);

    void Publish(std::unique_lock<std::mutex>& lock, std::vector<AssetChange> changes);
    AssetDelegates m_Delegates;
    std::vector<std::vector<AssetChange>> m_WorkerCompletions;
    mutable std::mutex m_Mutex;
    std::unordered_map<std::string, AssetSP> m_ResidentAssets;
    std::unordered_map<std::string, std::weak_ptr<IAsset>> m_LoadedAssets;
    std::unordered_map<std::string, std::shared_ptr<LoadRequest>> m_Loading;
    std::unique_ptr<Core::TaskPool> m_LoadPool;
    std::deque<std::shared_future<void>> m_Tasks;
    uint64_t m_ResidencyGeneration = 0;
    bool m_bStopping = false;
};

}
