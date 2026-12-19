#include "AssetManager.h"
#include "Engine.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include "Log.h"
#include <stdexcept>

namespace Engine {

AssetManager& AssetManager::Get()
{
    static AssetManager instance;
    return instance;
}

AssetManager::AssetManager()
{
    // Registry must outlive this manager's pending tasks and destructor.
    AssetRegistry::Get();
}

AssetManager::~AssetManager() { Shutdown(); }

AssetResourceKey AssetManager::AllocateResourceKey()
{
    static std::atomic<uint64_t> nextKey{1};
    return static_cast<AssetResourceKey>(nextKey.fetch_add(1, std::memory_order_relaxed));
}

std::string AssetManager::NormalizePath(const std::string& path)
{
    if (path.empty()) throw std::invalid_argument("Asset path cannot be empty");
    return std::filesystem::absolute(std::filesystem::path(path)).lexically_normal().generic_string();
}

AssetSP AssetManager::FindLoaded(const std::string& path) const
{
    std::lock_guard lock(m_Mutex);
    const auto it = m_LoadedAssets.find(path);
    return it == m_LoadedAssets.end() ? nullptr : it->second.lock();
}

AssetSP AssetManager::LoadSyncInternal(const std::string& path, std::type_index type, const AssetFactory& factory)
{
    const auto key = NormalizePath(path);
    std::shared_ptr<LoadRequest> request;
    uint64_t generation = 0;
    bool ownsRequest = false;
    {
        std::unique_lock lock(m_Mutex);
        if (m_bStopping) throw std::runtime_error("AssetManager is shutting down");
        if (auto asset = m_LoadedAssets[key].lock())
        {
            if (std::type_index(typeid(*asset)) != type)
                throw std::invalid_argument("Asset type mismatch: " + key);
            if (m_ResidentAssets.emplace(key, asset).second)
            {
                Publish(lock, {{EAssetChange::Added, key}});
            }
            return asset;
        }
        const auto it = m_Loading.find(key);
        if (it != m_Loading.end())
        {
            request = it->second;
            if (request->Type != type) throw std::invalid_argument("Asset type mismatch: " + key);
            if (request->Owner == std::this_thread::get_id())
                throw std::runtime_error("Cyclic asset dependency: " + key);
        }
        else
        {
            request = std::make_shared<LoadRequest>(type);
            request->Owner = std::this_thread::get_id();
            m_Loading.emplace(key, request);
            generation = m_ResidencyGeneration;
            ownsRequest = true;
        }
    }
    if (!ownsRequest) return request->Future.get();

    AssetSP asset;
    bool added = false;
    std::unique_lock<std::mutex> lock;
    try
    {
        asset = factory(key);
        if (!asset->Load())
        {
            LOG_ERROR("Failed to load asset: %s", key.c_str());
            asset.reset();
        }
        if (asset) AssetRegistry::Get().Register({asset->GetName(), key, type});
        lock = std::unique_lock(m_Mutex);
        if (asset)
        {
            m_LoadedAssets[key] = asset;
            if (generation == m_ResidencyGeneration && request->bKeepResident && !m_bStopping)
            {
                added = m_ResidentAssets.emplace(key, asset).second;
            }
        }
        request->Promise.set_value(asset);
        m_Loading.erase(key);
    }
    catch (...)
    {
        if (!lock.owns_lock())
        {
            lock = std::unique_lock(m_Mutex);
        }
        request->Promise.set_exception(std::current_exception());
        m_Loading.erase(key);
        throw;
    }
    if (added)
    {
        Publish(lock, {{EAssetChange::Added, key}});
    }
    return asset;
}

void AssetManager::QueueLoad(std::function<void()> task)
{
    std::vector<std::future<void>> finished;
    {
        std::lock_guard lock(m_Mutex);
        if (m_bStopping) throw std::runtime_error("AssetManager is shutting down");
        for (auto it = m_Tasks.begin(); it != m_Tasks.end();)
        {
            if (it->wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            {
                finished.push_back(std::move(*it));
                it = m_Tasks.erase(it);
            }
            else ++it;
        }
        m_Tasks.push_back(std::async(std::launch::async, std::move(task)));
    }
    for (auto& result : finished)
        try { result.get(); }
        catch (const std::exception& ex) { LOG_ERROR("Asset load task failed: %s", ex.what()); }
        catch (...) { LOG_ERROR("Asset load task failed with an unknown exception"); }
}

void AssetManager::Publish(std::unique_lock<std::mutex>& lock, std::vector<AssetChange> changes)
{
    if (changes.empty())
    {
        return;
    }
    // Transfer completed operations in residency order. Worker threads never
    // touch delegates, and listeners may query the manager without taking its lock twice.
    if (!IsInEngineThread())
    {
        m_WorkerCompletions.push_back(std::move(changes));
        return;
    }
    auto completions = std::move(m_WorkerCompletions);
    lock.unlock();
    for (const auto& batch : completions)
    {
        m_Delegates.OnAssetsChanged.Broadcast(batch);
    }
    m_Delegates.OnAssetsChanged.Broadcast(changes);
}

void AssetManager::DispatchLoadNotifications()
{
    if (!IsInEngineThread())
    {
        return;
    }
    std::vector<std::vector<AssetChange>> completions;
    {
        std::lock_guard lock(m_Mutex);
        completions.swap(m_WorkerCompletions);
    }
    for (const auto& batch : completions)
    {
        m_Delegates.OnAssetsChanged.Broadcast(batch);
    }
}

void AssetManager::Unload(const std::string& path)
{
    UnloadMany({&path, 1});
}

void AssetManager::UnloadMany(std::span<const std::string> paths)
{
    std::vector<std::string> keys;
    keys.reserve(paths.size());
    for (const auto& path : paths)
    {
        keys.push_back(NormalizePath(path));
    }
    std::vector<AssetChange> changes;
    std::vector<AssetSP> removed;
    {
        std::unique_lock lock(m_Mutex);
        for (const auto& key : keys)
        {
            if (auto loading = m_Loading.find(key); loading != m_Loading.end())
            {
                loading->second->bKeepResident = false;
            }
            if (auto it = m_ResidentAssets.find(key); it != m_ResidentAssets.end())
            {
                removed.push_back(std::move(it->second));
                m_ResidentAssets.erase(it);
                changes.push_back({EAssetChange::Removed, key});
            }
        }
        Publish(lock, std::move(changes));
    }
}

std::vector<AssetSP> AssetManager::GetResidentAssets() const
{
    std::lock_guard lock(m_Mutex);
    std::vector<AssetSP> result;
    result.reserve(m_ResidentAssets.size());
    for (const auto& [path,asset] : m_ResidentAssets) result.push_back(asset);
    return result;
}

void AssetManager::Clear()
{
    std::unordered_map<std::string, AssetSP> removed;
    std::unique_lock lock(m_Mutex);
    ++m_ResidencyGeneration;
    removed.swap(m_ResidentAssets);
    std::vector<AssetChange> changes;
    changes.reserve(removed.size());
    for (const auto& [key, asset] : removed)
    {
        changes.push_back({EAssetChange::Removed, key});
    }
    Publish(lock, std::move(changes));
}

void AssetManager::WaitForLoads()
{
    // Called by the controlling thread, never from a load callback.
    for (;;)
    {
        std::vector<std::future<void>> tasks;
        std::vector<std::shared_future<AssetSP>> requests;
        {
            std::lock_guard lock(m_Mutex);
            tasks.swap(m_Tasks);
            for (const auto& [path, request] : m_Loading) requests.push_back(request->Future);
        }
        if (tasks.empty() && requests.empty()) break;
        for (auto& task : tasks)
            try { task.get(); }
            catch (const std::exception& ex) { LOG_ERROR("Asset load task failed: %s", ex.what()); }
            catch (...) { LOG_ERROR("Asset load task failed with an unknown exception"); }
        for (auto& request : requests) request.wait();
    }
    DispatchLoadNotifications();
}

void AssetManager::Shutdown()
{
    {
        std::lock_guard lock(m_Mutex);
        m_bStopping = true;
    }
    WaitForLoads();
    Clear();
}

void AssetManager::UpdateSourcePaths(const std::string& source, const std::string& destination)
{
    const auto oldRoot=NormalizePath(source);
    const auto newRoot=destination.empty() ? std::string{} : NormalizePath(destination);
    if (newRoot == oldRoot)
    {
        return;
    }
    std::vector<AssetChange> changes;
    const auto matches=[&](const std::string& path) {
        return path==oldRoot || (path.starts_with(oldRoot) && path.size()>oldRoot.size() &&
            (path[oldRoot.size()]=='/' || path[oldRoot.size()]=='#'));
    };
    // Drop detached file metadata outside the manager lock.
    std::vector<AssetSP> removed;
    {
        std::unique_lock lock(m_Mutex);
        if (!m_Loading.empty() || !m_Tasks.empty()) throw std::logic_error("WaitForLoads is required before changing source files");
        std::vector<std::pair<std::string,std::weak_ptr<IAsset>>> relocated;
        std::vector<std::pair<std::string,AssetSP>> residents;
        for (auto it=m_LoadedAssets.begin();it!=m_LoadedAssets.end();) {
            if (!matches(it->first)) { ++it; continue; }
            const auto oldKey=it->first;
            const auto newKey=newRoot.empty() ? std::string{} : newRoot+oldKey.substr(oldRoot.size());
            auto info=AssetRegistry::Get().GetByPath(oldKey);
            if (auto asset=it->second.lock()) asset->SetSourcePath(newKey);
            AssetRegistry::Get().Unregister(oldKey);
            if (!newKey.empty()) {
                relocated.emplace_back(newKey,it->second);
                if (info) { info->Path=newKey; AssetRegistry::Get().Register(*info); }
            }
            it=m_LoadedAssets.erase(it);
        }
        for (auto it=m_ResidentAssets.begin();it!=m_ResidentAssets.end();) {
            if (!matches(it->first)) { ++it; continue; }
            if (newRoot.empty())
            {
                changes.push_back({EAssetChange::Removed, it->first});
                removed.push_back(std::move(it->second));
            }
            else
            {
                auto newKey = newRoot + it->first.substr(oldRoot.size());
                changes.push_back({EAssetChange::Moved, it->first, newKey});
                residents.emplace_back(std::move(newKey), std::move(it->second));
            }
            it=m_ResidentAssets.erase(it);
        }
        for (auto& [path,asset]:relocated) m_LoadedAssets.insert_or_assign(path,std::move(asset));
        for (auto& [path,asset]:residents) {
            if (auto found=m_ResidentAssets.find(path);found!=m_ResidentAssets.end()) removed.push_back(std::move(found->second));
            m_ResidentAssets.insert_or_assign(path,std::move(asset));
        }
        Publish(lock, std::move(changes));
    }
}

}
