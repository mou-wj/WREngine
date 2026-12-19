#include "Bindings.h"
#include "Shape.h"
#include "Engine.h"
#include "StaticMeshAsset.h"
#include "StaticMeshComponent.h"
#include "LightComponent.h"

namespace Script
{
    BindingState& SceneHandle::Get() const
    {
        auto& state = CheckState(State);
        if (!state.Scene || state.SceneRevision != Revision)
        {
            throw std::runtime_error("Scene has been detached or replaced");
        }
        return state;
    }

    Node& ObjectHandle::Get() const
    {
        auto& state = Scene.Get();
        auto it = state.Nodes.find(Id);
        if (it == state.Nodes.end() || !it->second.Component->GetSceneObjectId() || it->second.Component->GetSceneOwner() != state.Scene.get())
        {
            throw std::runtime_error("Scene object no longer exists");
        }
        return it->second;
    }

    void BindingState::Remove(std::span<const uint64_t> ids)
    {
        if (ids.empty())
        {
            return;
        }
        std::vector<Engine::SceneComponent*> components;
        components.reserve(ids.size());
        for (auto id : ids)
        {
            components.push_back(Nodes.at(id).Component.get());
        }
        // Consume the borrowed component pointers before releasing their owners.
        Scene->FlushPendingUpdates();
        Scene->RemoveObjects(components);
        Scene->FlushPendingUpdates();
        for (auto id : ids)
        {
            Nodes.erase(id);
        }
    }

    void BindingState::Clear()
    {
        std::vector<uint64_t> ids;
        ids.reserve(Nodes.size());
        for (const auto& [id, node] : Nodes)
        {
            ids.push_back(id);
        }
        Remove(ids);
    }

    static void RemoveObjects(const SceneHandle& scene, std::span<const ObjectHandle> objects)
    {
        auto& state = scene.Get();
        std::vector<uint64_t> ids;
        ids.reserve(objects.size());
        for (const auto& object : objects)
        {
            if (&object.Scene.Get() != &state)
            {
                throw py::value_error("Scene mismatch");
            }
            ids.push_back(object.Get().Id);
        }
        state.Remove(ids);
    }

    static ObjectHandle Store(const SceneHandle& scene, std::unique_ptr<Engine::SceneComponent> component, const std::string& name)
    {
        auto& state = scene.Get();
        const auto id = state.NextId++;
        auto& node = state.Nodes[id];
        node.Id = id;
        component->SetName(name);
        node.Component = std::move(component);
        return {scene, id};
    }

    static void RegisterObjects(BindingState& state, const std::vector<ObjectHandle>& objects)
    {
        std::vector<Engine::SceneComponent*> components;
        components.reserve(objects.size());
        for (const auto& object : objects)
        {
            components.push_back(state.Nodes.at(object.Id).Component.get());
        }
        if (state.Scene->AddObjects(components) != components.size())
        {
            std::vector<uint64_t> ids;
            for (const auto& object : objects)
            {
                ids.push_back(object.Id);
            }
            state.Remove(ids);
            throw std::runtime_error("Scene registration failed");
        }
        state.Scene->FlushPendingUpdates();
    }

    static Engine::StaticMesh* Shape(const SceneHandle& scene, Engine::EBasicMeshShape shape)
    {
        // CreateShape builds a fresh distance field. Share one asset of each kind per attached scene.
        auto& asset = scene.Get().Shapes[shape];
        if (!asset)
        {
            asset = Engine::StaticMeshAsset::CreateShape(shape);
        }
        return asset->GetMesh();
    }

    static std::vector<ObjectHandle> AddMeshes(const SceneHandle& scene, Engine::StaticMesh* mesh,
        const std::vector<Transform>& transforms, const std::string& name)
    {
        if (!mesh)
        {
            throw py::value_error("Missing static mesh resource");
        }
        for (const auto& transform : transforms)
        {
            transform.Validate();
        }
        std::vector<ObjectHandle> objects;
        objects.reserve(transforms.size());
        for (const auto& transform : transforms)
        {
            auto component = std::make_unique<Engine::StaticMeshComponent>();
            component->SetStaticMesh(mesh);
            transform.Apply(*component);
            objects.push_back(Store(scene, std::move(component), name));
        }
        RegisterObjects(scene.Get(), objects);
        return objects;
    }

    static std::vector<ObjectHandle> AddPoints(const SceneHandle& scene, const std::vector<py::dict>& descriptions)
    {
        auto& state = scene.Get();
        std::vector<std::unique_ptr<Engine::PointLightComponent>> lights;
        for (const auto& desc : descriptions)
        {
            auto light = std::make_unique<Engine::PointLightComponent>();
            for (auto entry : desc)
            {
                auto key = entry.first.cast<std::string>();
                if (key == "position" || key == "color")
                {
                    auto value = entry.second.cast<Float3>();
                    ValidateVector(value);
                    if (key == "position")
                    {
                        light->SetLocalLocation(value);
                    }
                    else
                    {
                        light->SetColor(value);
                    }
                }
                else if (key == "radius" || key == "intensity")
                {
                    float value = entry.second.cast<float>();
                    if (!std::isfinite(value) || value < 0 || (key == "radius" && value == 0))
                    {
                        throw py::value_error("Expected non-negative intensity or positive radius");
                    }
                    if (key == "radius")
                    {
                        light->SetAttenuationRadius(value);
                    }
                    else
                    {
                        light->SetIntensity(value);
                    }
                }
                else
                {
                    throw py::key_error(key);
                }
            }
            lights.push_back(std::move(light));
        }
        std::vector<ObjectHandle> objects;
        for (auto& light : lights)
        {
            objects.push_back(Store(scene, std::move(light), "Point light"));
        }
        RegisterObjects(state, objects);
        return objects;
    }

    static void SetTransforms(const SceneHandle& scene, const std::vector<ObjectHandle>& objects,
        const std::vector<Transform>& transforms)
    {
        if (objects.size() != transforms.size())
        {
            throw py::value_error("Object and transform counts differ");
        }
        auto& state = scene.Get();
        std::vector<Engine::SceneTransformUpdate> updates;
        updates.reserve(objects.size());
        for (size_t i = 0; i < objects.size(); ++i)
        {
            if (&objects[i].Scene.Get() != &state)
            {
                throw py::value_error("Object belongs to another scene");
            }
            const auto& transform = transforms[i];
            transform.Validate();
            updates.push_back({objects[i].Get().Component.get(), transform.Position, transform.Rotation, transform.Scale});
        }
        state.Scene->SetTransforms(updates);
        state.Scene->FlushPendingUpdates();
    }

    BindingInfo RegisterSceneBindings(py::module_& module, const WeakState& state, py::class_<SceneHandle>& scene)
    {
        scene.def("get_name", [](const SceneHandle& s) { return s.Get().Name; }, "Read the scene name.")
            .def("get_object_count", [](const SceneHandle& s) { return s.Get().Nodes.size(); }, "Count script nodes.")
            .def("get_objects", [](const SceneHandle& s)
            {
                std::vector<ObjectHandle> result;
                for (auto& [id, node] : s.Get().Nodes)
                {
                    result.push_back({s, id});
                }
                return result;
            }, "List script nodes in creation order.")
            .def("find_by_name", [](const SceneHandle& s, const std::string& name) -> py::object
            {
                for (auto& [id, node] : s.Get().Nodes)
                {
                    if (node.Component->GetName() == name)
                    {
                        return py::cast(ObjectHandle{s, id});
                    }
                }
                return py::none();
            }, "name"_a, "Find the first matching node or None.")
            .def("find_by_id", [](const SceneHandle& s, uint64_t id)
            {
                return s.Get().Nodes.contains(id) ? py::cast(ObjectHandle{s, id}) : py::none();
            }, "id"_a, "Find a node or None.")
            .def("clear", [](const SceneHandle& s) { s.Get().Clear(); }, "Destructive. Remove all script nodes.")
            .def("remove_object", [](const SceneHandle& s, const ObjectHandle& obj)
            {
                RemoveObjects(s, {&obj, 1});
            }, "object"_a, "Destructive. Remove a node and invalidate its handles.")
            .def("remove_objects", [](const SceneHandle& s, const std::vector<ObjectHandle>& objects)
            {
                RemoveObjects(s, objects);
            }, "objects"_a, "Destructive. Validate all handles, then remove the nodes in one batch.")
            .def("add_static_mesh", [](const SceneHandle& s, const AssetHandle& asset, const Transform& t)
            {
                return AddMeshes(s, asset.Mesh(), {t}, asset.Get()->GetName()).front();
            }, "mesh"_a, py::arg_v("transform", Transform{}, "Transform()"), "Create a mesh component.")
            .def("add_static_mesh_batch", [](const SceneHandle& s, const AssetHandle& asset, const std::vector<Transform>& ts)
            {
                return AddMeshes(s, asset.Mesh(), ts, asset.Get()->GetName());
            }, "mesh"_a, "transforms"_a, "Add components sharing one mesh.")
            .def("add_cubes_batch", [](const SceneHandle& s, const std::vector<Transform>& ts)
            {
                return AddMeshes(s, Shape(s, Engine::EBasicMeshShape::Cube), ts, "Cube");
            }, "transforms"_a, "Add cubes sharing one mesh.")
            .def("add_point_lights_batch", &AddPoints, "descriptions"_a, "Add lights from position, color, intensity and radius dictionaries.")
            .def("set_transforms_batch", &SetTransforms, "objects"_a, "transforms"_a, "Update matching lists of nodes and transforms.");

        auto bindShape = [&scene](const char* method, Engine::EBasicMeshShape shape, const char* name)
        {
            scene.def(method, [shape, name](const SceneHandle& s, const Transform& t)
            {
                return AddMeshes(s, Shape(s, shape), {t}, name).front();
            }, py::arg_v("transform", Transform{}, "Transform()"), "Create a built-in shape with a local transform.");
        };
        bindShape("add_cube", Engine::EBasicMeshShape::Cube, "Cube");
        bindShape("add_sphere", Engine::EBasicMeshShape::Sphere, "Sphere");
        bindShape("add_plane", Engine::EBasicMeshShape::Plane, "Plane");
        bindShape("add_cylinder", Engine::EBasicMeshShape::Cylinder, "Cylinder");

        auto bindLight = [&scene]<class T>(const char* method, const char* name)
        {
            scene.def(method, [name](const SceneHandle& s)
            {
                auto& state = s.Get();
                auto result = Store(s, std::make_unique<T>(), name);
                RegisterObjects(state, {result});
                return result;
            }, "Create a light.");
        };
        bindLight.operator()<Engine::PointLightComponent>("add_point_light", "Point light");
        bindLight.operator()<Engine::SpotLightComponent>("add_spot_light", "Spot light");
        bindLight.operator()<Engine::DirectionalLightComponent>("add_directional_light", "Directional light");

        module.def("get_current_scene", [state]
        {
            auto& current = CheckState(state, false);
            return current.Scene && Engine::GetEngineInstance() ? py::cast(SceneHandle{state, current.SceneRevision}) : py::none();
        }, "Read the host scene handle or None.");
        return {"Scene", "Query and create scene nodes, including batch creation.",
            "For local Python use scene = engine.get_current_scene() after host attachment. Removing nodes or clearing the scene invalidates handles. Batch counts must match.",
            "scene = engine.get_current_scene(); scene.add_cube(engine.Transform(position=(0, 1, 0)))"};
    }
}
