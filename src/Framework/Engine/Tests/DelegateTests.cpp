#include "Delegates/MulticastDelegate.h"
#include "SceneInterface.h"
#include "SceneComponent.h"
#include "LightComponent.h"
#include "Material.h"
#include "AssetManager.h"
#include <iostream>
#include <thread>

namespace
{
    int Failures = 0;
    void Check(bool passed, const char* message)
    {
        if (!passed)
        {
            ++Failures;
            std::cerr << "FAILED " << message << std::endl;
        }
    }

    struct Listener
    {
        std::string Text;
        void Receive(std::string text) { Text = std::move(text); }
    };

    void TestDelegate()
    {
        using Delegate = Engine::MulticastDelegate<std::string>;
        static_assert(!std::is_copy_constructible_v<Delegate>);
        Delegate first, other;
        Engine::DelegateHandle handle;
        Check(!handle.IsValid() && !first.Add({}).IsValid(), "empty handles");
        {
            Listener listener;
            handle = first.AddRaw(&listener, &Listener::Receive);
            auto copy = handle;
            copy.Reset();
            Check(copy != handle && !other.Remove(handle), "independent tokens");
            std::string received;
            auto second = first.AddLambda([&](std::string value) { received = std::move(value); });
            first.Broadcast("both");
            Check(listener.Text == "both" && received == "both", "value delivered to both listeners");
            Check(first.Remove(handle) && !first.Remove(handle) && first.Remove(second), "remove before listener destruction");
        }
        first.Broadcast("expired");
        Check(!handle.IsValid() && !first.IsBound(), "expired subscription");
        std::string calls;
        Engine::DelegateHandle self, skipped;
        self = first.Add([&](std::string value)
        {
            calls += value;
            first.Remove(self);
            first.Remove(skipped);
            first.Add([&](std::string text) { calls += "new" + text; });
            first.Broadcast("2");
            calls += "end";
        });
        skipped = first.Add([&](std::string) { calls += "skipped"; });
        first.Add([&](std::string value) { calls += "last" + value; });
        first.Broadcast("1");
        Check(calls == "1last2new2endlast1" && first.GetListenerCount() == 2, "nested mutation order");
        first.Clear();
        first.Add([&](std::string) { first.Clear(); first.Add([](std::string) {}); });
        first.Add([](std::string) { Check(false, "removed during clear"); });
        first.Broadcast("clear");
        Check(!first.Remove(handle) && first.GetListenerCount() == 1, "clear and stale handles");
    }

    // Exercise the actual Engine registration path without creating 10,000 GPU lights.
    class TestScene final : public Engine::SceneInterface
    {
    public:
        bool Raycast(const Core::Ray&, float, Engine::ScenePickResult&, Engine::EScenePickFilter) const override { return false; }
        void FlushPendingUpdates() override {}
        void NotifyComponentChanged(Engine::SceneComponent*) override {}
        bool UpdateGlobalDistanceFieldIfNeeded() override { return false; }
    private:
        bool AddPrimitiveInternal(Engine::PrimitiveComponent*) override { return false; }
        bool AddLightInternal(Engine::LightComponent*, bool) override { return true; }
        void RemovePrimitiveInternal(Engine::PrimitiveComponent*) override {}
        void RemoveLightInternal(Engine::LightComponent*) override {}
    };

    void TestSceneChanges()
    {
        TestScene scene, other;
        auto& events = scene.GetDelegates();
        size_t adds = 0, removes = 0, count = 0;
        events.OnObjectsAdded.Add([&](Engine::SceneObjectIds ids)
        {
            ++adds;
            count = ids.size();
            for (auto id : ids)
            {
                Check(scene.FindObject(id) != nullptr, "registered before notification");
            }
        });
        events.OnObjectsRemoved.Add([&](Engine::SceneObjectIds ids)
        {
            ++removes;
            count = ids.size();
            for (auto id : ids)
            {
                Check(!scene.FindObject(id), "removed before notification");
            }
        });
        std::vector<Engine::PointLightComponent> lights(10000);
        std::vector<Engine::SceneComponent*> components;
        for (auto& light : lights)
        {
            components.push_back(&light);
        }
        components.push_back(nullptr);
        components.push_back(&lights.front());
        scene.AddObjects({});
        scene.AddObjects(components);
        scene.AddObjects(components);
        Check(adds == 1 && count == 10000 && !other.AddObjects(components), "one partial batch, no duplicates");
        std::vector<Engine::EObjectChange> changes;
        events.OnObjectsChanged.Add([&](auto ids, auto change)
        {
            count = ids.size();
            changes.push_back(change);
        });
        auto& light = lights[0];
        light.SetName("Light");
        light.SetName("Light");
        light.SetLocalLocation({1, 2, 3});
        light.SetLocalLocation({1, 2, 3});
        light.SetVisible(false);
        light.SetVisible(false);
        light.SetIntensity(123);
        light.SetIntensity(123);
        light.AttachTo(&lights[1]);
        light.AttachTo(&lights[2]);
        light.Detach();
        using Change = Engine::EObjectChange;
        Check(changes == std::vector{Change::Name, Change::Transform, Change::Visibility, Change::Properties,
            Change::Hierarchy, Change::Hierarchy, Change::Hierarchy}, "effective property changes only");
        const Engine::SceneTransformUpdate updates[] = {
            {&lights[0], {2, 3, 4}, {0, 45, 0}, {2, 2, 2}},
            {&lights[1], {3, 2, 1}, {0, 30, 0}, {1, 1, 1}}
        };
        Check(scene.SetTransforms(updates) == 2 && !scene.SetTransforms(updates) && count == 2 && changes.size() == 8,
            "one batch transform event");
        const auto id = light.GetSceneObjectId();
        scene.RemoveObjects(components);
        scene.RemoveObjects(components);
        Check(removes == 1 && count == 10000, "one removal batch");
        for (auto& entry : lights)
        {
            scene.AddLight(&entry);
        }
        Check(adds == 10001 && count == 1 && !scene.FindObject(id), "10000 individual broadcasts and fresh IDs");
        scene.RemoveObjects(components);
        other.AddLight(&light);
        other.RemoveLight(&light);
        Check(adds == 10001 && removes == 2, "scene isolation");
    }

    class TestAsset final : public Engine::IAsset
    {
    public:
        explicit TestAsset(std::string path) : m_Path(std::move(path)) {}
        const std::string& GetName() const override { return m_Path; }
        const std::string& GetPath() const override { return m_Path; }
        bool Load() override { return true; }
    private:
        std::string m_Path;
    };

    void TestResources()
    {
        Engine::Material material;
        int changes = 0;
        material.GetDelegates().OnMaterialChanged.Add([&](const auto&, auto) { ++changes; });
        material.SetTwoSided(!material.IsTwoSided());
        material.SetTwoSided(material.IsTwoSided());
        material.SetParameter("Roughness", 0.333f);
        material.SetParameter("Roughness", 0.333f);
        Check(changes == 2, "material revisions");

        auto& assets = Engine::AssetManager::Get();
        auto& event = assets.GetDelegates().OnAssetsChanged;
        auto thread = std::this_thread::get_id();
        std::vector<size_t> counts;
        auto handle = event.Add([&](auto items)
        {
            Check(thread == std::this_thread::get_id(), "asset thread");
            assets.GetResidentAssets();
            counts.push_back(items.size());
        });
        assets.LoadSync<TestAsset>("one");
        assets.LoadSync<TestAsset>("one");
        assets.LoadAsync<TestAsset>("two", {});
        assets.WaitForLoads();
        const std::string paths[] = {"one", "two", "one", "missing"};
        assets.UnloadMany(paths);
        event.Remove(handle);
        Check(counts == std::vector<size_t>{1, 1, 2}, "asset residency notifications");
    }
}

int main()
{
    TestDelegate();
    TestSceneChanges();
    TestResources();
    std::cout << "Delegate failures: " << Failures << std::endl;
    return Failures ? 1 : 0;
}
