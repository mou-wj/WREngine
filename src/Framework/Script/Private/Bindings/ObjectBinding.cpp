#include "Bindings.h"
#include "StaticMesh.h"
#include "StaticMeshComponent.h"
#include "LightComponent.h"
#include "Engine.h"

namespace Script
{
    Engine::SceneComponent& ObjectHandle::GetComponent() const
    {
        if (Id != 0)
        {
            return *Get().Component;
        }
        CheckState(Scene.State);
        auto pending = Pending.lock();
        if (!pending)
        {
            throw std::runtime_error("Host component configuration has ended");
        }
        return pending->get();
    }

    static std::string ComponentType(const ObjectHandle& obj)
    {
        auto* light = dynamic_cast<Engine::LightComponent*>(&obj.GetComponent());
        if (!light)
        {
            return "StaticMesh";
        }
        switch (light->GetLightType())
        {
        case Engine::ELightType::Point: return "PointLight";
        case Engine::ELightType::Directional: return "DirectionalLight";
        case Engine::ELightType::Spot: return "SpotLight";
        case Engine::ELightType::Sky: return "SkyLight";
        default: return "Light";
        }
    }

    BindingInfo RegisterObjectBindings(py::class_<ObjectHandle>& object)
    {
        object.def("get_id", [](const ObjectHandle& obj) { return obj.Get().Id; }, "Read the session node ID.")
            .def("get_name", [](const ObjectHandle& obj) { return obj.Get().Component->GetName(); }, "Read node name.")
            .def("set_name", [](const ObjectHandle& obj, const std::string& name) { obj.Get().Component->SetName(name); }, "name"_a, "Rename node.")
            .def("get_type", &ComponentType, "Read component type.")
            .def("is_valid", [](const ObjectHandle& obj)
            {
                auto& state = CheckState(obj.Scene.State, false);
                if (obj.Id == 0)
                {
                    return Engine::GetEngineInstance() && !obj.Pending.expired();
                }
                auto it = state.Nodes.find(obj.Id);
                return Engine::GetEngineInstance() && state.SceneRevision == obj.Scene.Revision &&
                    it != state.Nodes.end() && it->second.Component->GetSceneObjectId() &&
                    it->second.Component->GetSceneOwner() == state.Scene.get();
            }, "Check attachment and node identity.")
            .def("is_visible", [](const ObjectHandle& obj) { return obj.GetComponent().IsVisible(); }, "Read mesh or light hint visibility.")
            .def("set_visible", [](const ObjectHandle& obj, bool visible) { obj.GetComponent().SetVisible(visible); },
                "visible"_a, "Change mesh or light hint visibility.")
            .def("get_transform", [](const ObjectHandle& obj)
            {
                auto& c = obj.GetComponent();
                return Transform{c.GetLocalLocation(), c.GetLocalRotation(), c.GetLocalScale()};
            }, "Read a local transform copy.")
            .def("set_transform", [](const ObjectHandle& obj, const Transform& transform) { transform.Apply(obj.GetComponent()); },
                "transform"_a, "Apply a local transform.")
            .def("get_position", [](const ObjectHandle& obj) { return obj.GetComponent().GetLocalLocation(); }, "Read local position.")
            .def("get_rotation", [](const ObjectHandle& obj) { return obj.GetComponent().GetLocalRotation(); }, "Read XYZ degrees.")
            .def("get_scale", [](const ObjectHandle& obj) { return obj.GetComponent().GetLocalScale(); }, "Read local scale.")
            .def("get_bounds", [](const ObjectHandle& obj)
            {
                auto& mesh = obj.Component<Engine::StaticMeshComponent>();
                auto bounds = mesh.GetStaticMesh()->GetBounds();
                bounds.Transform(mesh.GetComponentTransform());
                return py::make_tuple(bounds.Box.Min, bounds.Box.Max);
            }, "Read the mesh world-space AABB.");

        using Component = Engine::SceneComponent;
        auto bind = [&object](const char* name, void (Component::*setter)(const Float3&))
        {
            auto set = [setter](const ObjectHandle& obj, Float3 value)
            {
                ValidateVector(value);
                if (setter == &Component::SetLocalScale && (value.X == 0 || value.Y == 0 || value.Z == 0))
                {
                    throw py::value_error("Scale cannot be zero");
                }
                (obj.GetComponent().*setter)(value);
            };
            object.def(name, set, "value"_a, "Set local XYZ. Rotation uses degrees.")
                .def(name, [set](const ObjectHandle& obj, float x, float y, float z) { set(obj, {x, y, z}); },
                    "x"_a, "y"_a, "z"_a);
        };
        bind("set_position", &Component::SetLocalLocation);
        bind("set_rotation", &Component::SetLocalRotation);
        bind("set_scale", &Component::SetLocalScale);
        return {"Object", "Node identity, local transform, visibility and mesh world bounds.",
            "Use live nodes. XYZ in meters, +Y up. Euler degrees applied X then Y then Z. Scale components must be finite and nonzero.",
            "obj = scene.add_cube(); obj.set_position(0, 1, 0)"};
    }
}
