#include "Bindings.h"
#include "StaticMesh.h"
#include "StaticMeshComponent.h"
#include "LightComponent.h"
#include "Engine.h"

namespace Script
{
    static std::string ComponentType(const ObjectHandle& obj)
    {
        auto* light = dynamic_cast<Engine::LightComponent*>(obj.Get().Component.get());
        if (!light)
        {
            return "StaticMesh";
        }
        switch (light->GetLightType())
        {
        case Engine::ELightType::Point: return "PointLight";
        case Engine::ELightType::Directional: return "DirectionalLight";
        case Engine::ELightType::Spot: return "SpotLight";
        default: return "Light";
        }
    }

    void RegisterObjectBindings(py::class_<ObjectHandle>& object)
    {
        object.def("get_id", [](const ObjectHandle& obj) { return obj.Get().Id; }, "Read the session node ID.")
            .def("get_name", [](const ObjectHandle& obj) { return obj.Get().Name; }, "Read node name.")
            .def("set_name", [](const ObjectHandle& obj, const std::string& name) { obj.Get().Name = name; }, "name"_a, "Rename node.")
            .def("get_type", &ComponentType, "Read component type.")
            .def("is_valid", [](const ObjectHandle& obj)
            {
                auto& state = CheckState(obj.Scene.State, false);
                auto it = state.Nodes.find(obj.Id);
                return Engine::GetEngineInstance() && state.SceneRevision == obj.Scene.Revision &&
                    it != state.Nodes.end() && it->second.Component->GetSceneOwner() == state.Scene.get();
            }, "Check attachment and node identity.")
            .def("is_visible", [](const ObjectHandle& obj) { return obj.Get().Component->IsVisible(); }, "Read mesh or light hint visibility.")
            .def("set_visible", [](const ObjectHandle& obj, bool visible) { obj.Get().Component->SetVisible(visible); },
                "visible"_a, "Change mesh or light hint visibility.")
            .def("get_transform", [](const ObjectHandle& obj)
            {
                auto& c = *obj.Get().Component;
                return Transform{c.GetLocalLocation(), c.GetLocalRotation(), c.GetLocalScale()};
            }, "Read a local transform copy.")
            .def("set_transform", [](const ObjectHandle& obj, const Transform& transform) { transform.Apply(*obj.Get().Component); },
                "transform"_a, "Apply a local transform.")
            .def("get_position", [](const ObjectHandle& obj) { return obj.Get().Component->GetLocalLocation(); }, "Read local position.")
            .def("get_rotation", [](const ObjectHandle& obj) { return obj.Get().Component->GetLocalRotation(); }, "Read XYZ degrees.")
            .def("get_scale", [](const ObjectHandle& obj) { return obj.Get().Component->GetLocalScale(); }, "Read local scale.")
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
                (obj.Get().Component.get()->*setter)(value);
            };
            object.def(name, set, "value"_a, "Set local XYZ. Rotation uses degrees.")
                .def(name, [set](const ObjectHandle& obj, float x, float y, float z) { set(obj, {x, y, z}); },
                    "x"_a, "y"_a, "z"_a);
        };
        bind("set_position", &Component::SetLocalLocation);
        bind("set_rotation", &Component::SetLocalRotation);
        bind("set_scale", &Component::SetLocalScale);
    }
}
