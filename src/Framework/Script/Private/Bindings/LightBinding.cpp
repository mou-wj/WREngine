#include "Bindings.h"
#include "LightComponent.h"

namespace Script
{
    using Light = Engine::LightComponent;
    using Spot = Engine::SpotLightComponent;
    using Directional = Engine::DirectionalLightComponent;

    static void SetColor(const ObjectHandle& obj, Float3 color)
    {
        ValidateVector(color);
        if (color.X < 0 || color.Y < 0 || color.Z < 0)
        {
            throw py::value_error("Expected non-negative RGB");
        }
        obj.Component<Light>().SetColor(color);
    }

    static void SetDirection(const ObjectHandle& obj, Float3 value)
    {
        ValidateVector(value);
        if (value.Length() < 1e-6f)
        {
            throw py::value_error("Direction must be non-zero");
        }
        if (auto* light = dynamic_cast<Directional*>(&obj.GetComponent()))
        {
            light->SetDirection(value);
        }
        else
        {
            obj.Component<Spot>().SetDirection(value);
        }
    }

    BindingInfo RegisterLightBindings(py::class_<ObjectHandle>& object)
    {
        object.def("set_color", &SetColor, "color"_a, "Set linear RGB.")
            .def("set_color", [](const ObjectHandle& obj, float r, float g, float b) { SetColor(obj, {r, g, b}); },
                "r"_a, "g"_a, "b"_a)
            .def("get_color", [](const ObjectHandle& obj) { return obj.Component<Light>().GetColor(); }, "Read linear RGB.")
            .def("is_enabled", [](const ObjectHandle& obj) { return obj.Component<Light>().IsEnabled(); }, "Read illumination state.")
            .def("set_enabled", [](const ObjectHandle& obj, bool enabled) { obj.Component<Light>().SetEnabled(enabled); },
                "enabled"_a, "Toggle illumination.")
            .def("casts_shadow", [](const ObjectHandle& obj) { return obj.Component<Light>().IsCastShadow(); }, "Read shadow flag.")
            .def("set_cast_shadow", [](const ObjectHandle& obj, bool enabled) { obj.Component<Light>().SetCastShadow(enabled); },
                "enabled"_a, "Toggle shadow casting.")
            .def("get_intensity", [](const ObjectHandle& obj) { return obj.Component<Light>().GetIntensity(); }, "Read intensity.")
            .def("set_intensity", [](const ObjectHandle& obj, float value)
            {
                if (!std::isfinite(value) || value < 0)
                {
                    throw py::value_error("Expected non-negative intensity");
                }
                obj.Component<Light>().SetIntensity(value);
            }, "value"_a, "Set intensity.")
            .def("get_radius", [](const ObjectHandle& obj) { return obj.Component<Engine::LocalLightComponent>().GetAttenuationRadius(); },
                "Read local light radius.")
            .def("set_radius", [](const ObjectHandle& obj, float radius)
            {
                if (!std::isfinite(radius) || radius <= 0)
                {
                    throw py::value_error("Expected positive radius");
                }
                obj.Component<Engine::LocalLightComponent>().SetAttenuationRadius(radius);
            }, "radius"_a, "Set point or spot light radius.")
            .def("set_direction", &SetDirection, "direction"_a, "Set spot or directional light direction.")
            .def("set_direction", [](const ObjectHandle& obj, float x, float y, float z) { SetDirection(obj, {x, y, z}); },
                "x"_a, "y"_a, "z"_a)
            .def("get_direction", [](const ObjectHandle& obj)
            {
                auto* directional = dynamic_cast<Directional*>(&obj.GetComponent());
                return directional ? directional->GetDirection() : obj.Component<Spot>().GetDirection();
            }, "Read spot or directional light direction.")
            .def("set_cone_angles", [](const ObjectHandle& obj, float inner, float outer)
            {
                if (!(inner >= 0 && inner <= outer && outer > 0 && outer < 90))
                {
                    throw py::value_error("Expected 0 <= inner <= outer < 90 degrees with positive outer");
                }
                auto& light = obj.Component<Spot>();
                light.SetOuterConeAngle(outer);
                light.SetInnerConeAngle(inner);
            }, "inner"_a, "outer"_a, "Set cone half-angles in degrees.")
            .def("get_cone_angles", [](const ObjectHandle& obj)
            {
                auto& light = obj.Component<Spot>();
                return py::make_tuple(Core::RadToDeg(light.GetInnerConeAngle()), Core::RadToDeg(light.GetOuterConeAngle()));
            }, "Read inner and outer cone half-angles in degrees.");
        return {"Light", "Read and configure point, spot and directional lights.",
            "Use linear non-negative RGB and intensity. Point/spot radius must be positive. Spot angles in degrees satisfy 0 <= inner <= outer < 90 with outer > 0. Only spot/directional lights have direction.",
            "light = scene.add_spot_light(); light.set_cone_angles(15, 35)"};
    }
}
