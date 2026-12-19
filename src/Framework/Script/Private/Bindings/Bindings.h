#pragma once

#include <pybind11/embed.h>
#include <pybind11/stl.h>
#include "ProjectArchive.h"
#include "EngineScript.h"
#include "SceneInterface.h"
#include <map>
#include <thread>

namespace Engine
{
    class Camera;
    class StaticMesh;
    class StaticMeshAsset;
    enum class EBasicMeshShape;
}

namespace Script
{
    namespace py = pybind11;
    using namespace pybind11::literals;
    using Core::Float3;

    struct Transform
    {
        Float3 Position{0, 0, 0};
        Float3 Rotation{0, 0, 0};
        Float3 Scale{1, 1, 1};

        void Validate() const;
        void Apply(Engine::SceneComponent& component) const;
    };

    struct Node : Engine::ProjectNode
    {
        uint64_t MaterialRevision = 0;
    };

    struct BindingState
    {
        const std::thread::id Owner = std::this_thread::get_id();
        std::shared_ptr<Engine::SceneInterface> Scene;
        std::shared_ptr<Engine::Camera> Camera;
        std::string Name;
        std::map<uint64_t, Node> Nodes;
        std::map<Engine::EBasicMeshShape, std::shared_ptr<Engine::StaticMeshAsset>> Shapes;
        uint64_t NextId = 1;
        uint64_t SceneRevision = 0;
        nlohmann::json Descriptions = nlohmann::json::object();
        const SceneHost* Host = nullptr;

        void Remove(std::span<const uint64_t> ids);
        void Clear();
    };

    using WeakState = std::weak_ptr<BindingState>;
    BindingState& CheckState(const WeakState& state, bool requireEngine = true);

    struct SceneHandle
    {
        WeakState State;
        uint64_t Revision;
        BindingState& Get() const;
    };

    struct ObjectHandle
    {
        SceneHandle Scene;
        uint64_t Id;
        Node& Get() const;
        // A host may pass a not-yet-registered component during AddObject configuration.
        std::weak_ptr<std::reference_wrapper<Engine::SceneComponent>> Pending;
        Engine::SceneComponent& GetComponent() const;

        template<typename T>
        T& Component() const
        {
            auto* component = dynamic_cast<T*>(&GetComponent());
            if (!component)
            {
                throw py::type_error("Operation is not supported by this component type");
            }
            return *component;
        }
    };

    struct AssetHandle
    {
        WeakState State;
        std::weak_ptr<Engine::IAsset> Asset;
        std::shared_ptr<Engine::IAsset> Get() const;
        Engine::StaticMesh* Mesh() const;
    };

    struct BindingInfo
    {
        const char* Name;
        const char* Summary;
        const char* Rules;
        const char* Example;
    };

    void RegisterHostBindings(py::module_& module, const WeakState& state);
    void ValidateVector(const Float3& vector);
    BindingInfo RegisterMathBindings(py::module_& module);
    BindingInfo RegisterAssetBindings(py::module_& module, const WeakState& state);
    BindingInfo RegisterSceneBindings(py::module_& module, const WeakState& state, py::class_<SceneHandle>& scene);
    BindingInfo RegisterCameraBindings(py::module_& module, const WeakState& state);
    BindingInfo RegisterMeshBindings(py::class_<ObjectHandle>& object);
    BindingInfo RegisterObjectBindings(py::class_<ObjectHandle>& object);
    BindingInfo RegisterMaterialBindings(py::module_& module, py::class_<ObjectHandle>& object);
    BindingInfo RegisterLightBindings(py::class_<ObjectHandle>& object);
    BindingInfo RegisterRenderSettingBindings(py::module_& module, py::class_<SceneHandle>& scene);
}
