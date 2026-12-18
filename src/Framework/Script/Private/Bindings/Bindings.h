#pragma once

#include <pybind11/embed.h>
#include <pybind11/stl.h>
#include "ProjectArchive.h"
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

        void Remove(uint64_t id);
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

        template<typename T>
        T& Component() const
        {
            auto* component = dynamic_cast<T*>(Get().Component.get());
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

    void ValidateVector(const Float3& vector);
    void RegisterMathBindings(py::module_& module);
    void RegisterAssetBindings(py::module_& module, const WeakState& state);
    void RegisterSceneBindings(py::module_& module, const WeakState& state);
    void RegisterCameraBindings(py::module_& module, const WeakState& state);
    void RegisterMeshBindings(py::class_<ObjectHandle>& object);
    void RegisterObjectBindings(py::class_<ObjectHandle>& object);
    void RegisterMaterialBindings(py::module_& module, py::class_<ObjectHandle>& object);
    void RegisterLightBindings(py::class_<ObjectHandle>& object);
    void RegisterRenderSettingBindings(py::module_& module, py::class_<SceneHandle>& scene);
}
