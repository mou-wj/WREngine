#include "EngineTools.h"

#include "Agent.h"
#include "EditorScene.h"
#include "LightComponent.h"
#include "StaticMesh.h"
#include "StaticMeshAsset.h"
#include "StaticMeshComponent.h"
#include "Math.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace Editor
{
    namespace
    {
        using Registry = AgentToolRegistry;
        using Json = Registry::Json;
        using Type = EEditorSceneObject;

        struct NamedObject
        {
            const char* Name;
            Type Value;
        };

        constexpr NamedObject Shapes[] = {{"Cube", Type::Cube}, {"Sphere", Type::Sphere}, {"Plane", Type::Plane}, {"Cylinder", Type::Cylinder}};
        constexpr NamedObject Lights[] = {{"DirectionalLight", Type::DirectionalLight}, {"PointLight", Type::PointLight},
            {"SpotLight", Type::SpotLight}, {"SkyLight", Type::SkyLight}};

        Json Number(const char* description, float minimum, float maximum)
        {
            return {{"type", "number"}, {"description", description}, {"minimum", minimum}, {"maximum", maximum}};
        }

        Json Vector(const char* description, float minimum, float maximum)
        {
            return {{"type", "array"}, {"description", description}, {"minItems", 3}, {"maxItems", 3},
                {"items", {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}}}};
        }

        Json Names(const auto& entries)
        {
            auto names = Json::array();
            for (const auto& entry : entries)
            {
                names.push_back(entry.Name);
            }
            return names;
        }

        Json TypeSchema(const auto& entries)
        {
            return {{"type", "string"}, {"enum", Names(entries)}};
        }

        Json ObjectSchema(Json properties, std::initializer_list<const char*> required = {})
        {
            return {{"type", "object"}, {"properties", std::move(properties)}, {"required", required}};
        }

        Core::Float3 ToVector(const Json& value)
        {
            return {value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
        }

        Json ToJson(const Core::Float3& value)
        {
            return Json::array({value.X, value.Y, value.Z});
        }

        bool IsOrientedLight(Type type)
        {
            return type == Type::DirectionalLight || type == Type::SpotLight;
        }

        bool IsLocalLight(Type type)
        {
            return type == Type::PointLight || type == Type::SpotLight;
        }

        bool SupportsLightParameter(Type type, std::string_view parameter)
        {
            if (parameter == "LightType" || parameter == "Name")
            {
                return true;
            }
            if (type == Type::SkyLight)
            {
                return false;
            }
            if (parameter == "Rotation")
            {
                return IsOrientedLight(type);
            }
            if (parameter == "Range")
            {
                return IsLocalLight(type);
            }
            if (parameter == "InnerConeAngle" || parameter == "OuterConeAngle")
            {
                return type == Type::SpotLight;
            }
            return true;
        }

        Json GetSceneInfo(const EditorScene& scene, const std::optional<std::string>& project)
        {
            if (!project || !scene.GetSceneInterface())
            {
                return Registry::Failure("NoActiveProject", "Open or create an Editor project first.");
            }
            size_t meshes = 0;
            size_t shapes = 0;
            size_t lights = 0;
            for (const auto& object : scene.GetObjects())
            {
                if (const auto* component = dynamic_cast<const Engine::StaticMeshComponent*>(object.Component.get()))
                {
                    ++meshes;
                    const auto* mesh = component->GetStaticMesh();
                    const auto asset = mesh ? mesh->GetAsset() : nullptr;
                    if (asset && asset->GetPath().starts_with("builtin://shape/"))
                    {
                        ++shapes;
                    }
                }
                else if (dynamic_cast<const Engine::LightComponent*>(object.Component.get()))
                {
                    ++lights;
                }
            }
            return Registry::Success("Active Editor scene.",
                {{"Project", *project}, {"ObjectCount", scene.GetObjects().size()}, {"MeshCount", meshes}, {"ShapeCount", shapes},
                    {"ShapeCountScope", "Live assets with built-in provenance; archived meshes count under MeshCount."}, {"LightCount", lights},
                    {"CoordinateSystem", "Right-handed Editor world; +X right, +Y up, +Z front; light local forward +X."},
                    {"PositionUnit", "meter"}, {"RotationUnit", "degree"}, {"RotationOrder", "Rz * Ry * Rx"}});
        }

        void ApplyTransform(Engine::SceneComponent& component, const Json& args)
        {
            if (args.contains("Position"))
            {
                component.SetLocalLocation(ToVector(args["Position"]));
            }
            if (args.contains("Rotation"))
            {
                component.SetLocalRotation(ToVector(args["Rotation"]));
            }
        }

        Json AddShape(EditorScene& scene, const std::optional<std::string>& project, const Json& args)
        {
            if (!project || !scene.GetSceneInterface())
            {
                return Registry::Failure("NoActiveProject", "Open or create an Editor project first.");
            }
            const auto& shape = args["ShapeType"].get_ref<const std::string&>();
            const auto entry = std::ranges::find(Shapes, shape, &NamedObject::Name);
            if (entry == std::end(Shapes))
            {
                return Registry::Failure("InvalidShapeType", "This built-in shape is unavailable.");
            }
            if (args.contains("Scale"))
            {
                const auto scale = ToVector(args["Scale"]);
                if (std::abs(scale.X) < 0.01f || std::abs(scale.Y) < 0.01f || std::abs(scale.Z) < 0.01f)
                {
                    return Registry::Failure("InvalidScale", "Each scale component must have magnitude at least 0.01.");
                }
            }
            const auto& object = scene.AddObject(entry->Value, args.value("Name", ""), [&](Engine::SceneComponent& component)
            {
                ApplyTransform(component, args);
                if (args.contains("Scale"))
                {
                    component.SetLocalScale(ToVector(args["Scale"]));
                }
            });
            const auto& component = *object.Component;
            return Registry::Success("Shape created.",
                {{"ObjectID", object.Id}, {"Name", object.Name}, {"ShapeType", shape}, {"Position", ToJson(component.GetLocalLocation())},
                    {"Rotation", ToJson(component.GetLocalRotation())}, {"Scale", ToJson(component.GetLocalScale())}});
        }

        Json GetLightProperties()
        {
            constexpr float positionLimit = 1e6f;
            constexpr float rotationLimit = 3600;
            return {{"LightType", TypeSchema(Lights)}, {"Name", {{"type", "string"}, {"maxLength", 160}}},
                {"Position", Vector("World [X,Y,Z] in meters. For DirectionalLight this moves only its Editor icon.", -positionLimit, positionLimit)},
                {"Rotation", Vector("Spot or Directional Euler [X,Y,Z] degrees. Light points along its rotated local +X.", -rotationLimit, rotationLimit)},
                {"Color", Vector("Light color in linear RGB, e.g. red=[1,0,0].", 0, 1)}, {"Intensity", Number("Engine intensity multiplier.", 0, 10000)},
                {"CastShadow", {{"type", "boolean"}, {"description", "Enables light shadows."}}},
                {"Range", Number("Point or Spot attenuation radius in meters.", 0.01f, 10000)},
                {"InnerConeAngle", Number("Spot inner half angle in degrees.", 0, 89)},
                {"OuterConeAngle", Number("Spot outer half angle in degrees.", 1, 89)}};
        }

        Json GetSupportedLightTypes()
        {
            auto types = Json::array();
            const auto definitions = GetLightProperties();
            for (const auto& type : Lights)
            {
                auto parameters = Json::object();
                for (const auto& [name, definition] : definitions.items())
                {
                    if (name != "LightType" && SupportsLightParameter(type.Value, name))
                    {
                        parameters[name] = definition;
                    }
                }
                types.push_back({{"LightType", type.Name}, {"Parameters", std::move(parameters)}});
            }
            return Registry::Success("Supported Editor lights. One SkyLight per scene; the default sky uses the standard Environment resource.",
                {{"Types", std::move(types)}});
        }

        void ConfigureLight(Engine::SceneComponent& component, const Json& args)
        {
            auto& light = static_cast<Engine::LightComponent&>(component);
            ApplyTransform(light, args);
            if (args.contains("Color"))
            {
                light.SetColor(ToVector(args["Color"]));
            }
            if (args.contains("Intensity"))
            {
                light.SetIntensity(args["Intensity"].get<float>());
            }
            if (args.contains("CastShadow"))
            {
                light.SetCastShadow(args["CastShadow"].get<bool>());
            }
            if (args.contains("Range"))
            {
                static_cast<Engine::LocalLightComponent&>(light).SetAttenuationRadius(args["Range"].get<float>());
            }
            if (auto* spot = dynamic_cast<Engine::SpotLightComponent*>(&light); spot && (args.contains("InnerConeAngle") || args.contains("OuterConeAngle")))
            {
                const auto outer = args.value("OuterConeAngle", Core::RadToDeg(spot->GetOuterConeAngle()));
                const auto inner = args.value("InnerConeAngle", std::min(outer, Core::RadToDeg(spot->GetInnerConeAngle())));
                if (inner > outer)
                {
                    throw std::invalid_argument("Spot light inner cone angle cannot exceed its outer cone angle.");
                }
                spot->SetOuterConeAngle(outer);
                spot->SetInnerConeAngle(inner);
            }
        }

        Json AddLight(EditorScene& scene, const std::optional<std::string>& project, const Json& args)
        {
            if (!project || !scene.GetSceneInterface())
            {
                return Registry::Failure("NoActiveProject", "Open or create an Editor project first.");
            }
            const auto& requested = args["LightType"].get_ref<const std::string&>();
            const auto entry = std::ranges::find(Lights, requested, &NamedObject::Name);
            if (entry == std::end(Lights))
            {
                return Registry::Failure("InvalidLightType", "This light type is unavailable.");
            }
            const auto type = entry->Value;
            for (const auto& [name, value] : args.items())
            {
                if (!SupportsLightParameter(type, name))
                {
                    return Registry::Failure("UnsupportedLightParameter", name + " is not supported by " + requested + ".");
                }
            }
            if (!scene.CanAddObject(type))
            {
                return Registry::Failure("SkyLightAlreadyExists", "The scene already has a SkyLight.");
            }
            const auto& object = scene.AddObject(type, args.value("Name", ""),
                [&](Engine::SceneComponent& component) { ConfigureLight(component, args); });
            const auto& light = static_cast<const Engine::LightComponent&>(*object.Component);
            Json data{{"ObjectID", object.Id}, {"Name", object.Name}, {"LightType", requested}, {"Enabled", light.IsEnabled()}};
            if (type != Type::SkyLight)
            {
                data.update({{"Position", ToJson(light.GetLocalLocation())}, {"Color", ToJson(light.GetColor())},
                    {"Intensity", light.GetIntensity()}, {"CastShadow", light.IsCastShadow()}});
            }
            if (IsOrientedLight(type))
            {
                data["Rotation"] = ToJson(light.GetLocalRotation());
                data["Direction"] = ToJson(light.GetForwardVector());
            }
            if (IsLocalLight(type))
            {
                data["Range"] = static_cast<const Engine::LocalLightComponent&>(light).GetAttenuationRadius();
            }
            if (type == Type::SpotLight)
            {
                const auto& spot = static_cast<const Engine::SpotLightComponent&>(light);
                data["InnerConeAngle"] = Core::RadToDeg(spot.GetInnerConeAngle());
                data["OuterConeAngle"] = Core::RadToDeg(spot.GetOuterConeAngle());
            }
            return Registry::Success("Light created.", std::move(data));
        }
    }

    void RegisterEngineTools(Agent& agent, EditorScene& scene, const std::optional<std::string>& project)
    {
        agent.ToolInstructions =
            "You assist in the RenderingLearn Editor. Use the registered tools for scene operations and report the actual tool results. "
            "Use only listed types and arguments. Do not invent objects or IDs or claim success after an error. "
            "For each requested new object call AddShape or AddLight once, including identical objects. "
            "If tool results already cover the requested objects, reply instead of creating them again. "
            "Use GetSceneInfo or type queries when needed. Omit unspecified attributes to use Editor defaults. "
            "World coordinates are right-handed, +X right, +Y up, +Z front; positions are meters. "
            "For a light above a new object with no stated offset, use 2 meters along +Y. "
            "Rotation is Euler [X,Y,Z] in degrees (Rz*Ry*Rx). Spot and directional lights point along their local +X. "
            "Scale is an XYZ multiplier; twice as large means [2,2,2]. Reply in the user's language.";
        auto& tools = agent.GetToolRegistry();
        tools.Register("GetSceneInfo", "Read the active project and its scene object counts.", ObjectSchema(Json::object()),
            [&scene, &project](const Json&) { return GetSceneInfo(scene, project); });
        tools.Register("GetSupportedShapeTypes", "List the available Editor built-in shape types.", ObjectSchema(Json::object()),
            [](const Json&) { return Registry::Success("Supported built-in Editor shapes.", {{"Types", Names(Shapes)}}); });
        tools.Register("GetSupportedLightTypes", "List the available light types and their supported parameters and ranges.", ObjectSchema(Json::object()),
            [](const Json&) { return GetSupportedLightTypes(); });
        tools.Register("AddShape", "Create one basic mesh in the active project: Cube, Sphere, Plane or Cylinder. Unspecified properties use Editor defaults.",
            ObjectSchema({{"ShapeType", TypeSchema(Shapes)}, {"Name", {{"type", "string"}, {"maxLength", 160}}},
                {"Position", Vector("World [X,Y,Z] in meters.", -1e6f, 1e6f)},
                {"Rotation", Vector("Euler [X,Y,Z] degrees.", -3600, 3600)},
                {"Scale", Vector("Scale factors [X,Y,Z]; each magnitude must be >=0.01.", -1e4f, 1e4f)}}, {"ShapeType"}),
            [&scene, &project](const Json& args) { return AddShape(scene, project, args); });
        tools.Register("AddLight", "Create one Editor light. Point: position/color/intensity/range/shadows. Spot also has rotation and cone angles. "
            "Directional: position moves its icon, rotation sets direction; use color/intensity/shadows. Sky: no light arguments except type/name.",
            ObjectSchema(GetLightProperties(), {"LightType"}),
            [&scene, &project](const Json& args) { return AddLight(scene, project, args); });
    }
}
