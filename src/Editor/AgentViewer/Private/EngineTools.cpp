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
#include <random>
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
        constexpr size_t MaxBatchObjects = 128;
        constexpr size_t MaxResultExamples = 4;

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
            return {{"type", "object"}, {"properties", std::move(properties)}, {"required", required}, {"additionalProperties", false}};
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

        Json GetShapeProperties()
        {
            return {{"ShapeType", TypeSchema(Shapes)}, {"Name", {{"type", "string"}, {"maxLength", 160}}},
                {"Position", Vector("World [X,Y,Z] in meters.", -1e6f, 1e6f)},
                {"Rotation", Vector("Euler [X,Y,Z] degrees.", -3600, 3600)},
                {"Scale", Vector("Scale factors [X,Y,Z]; each magnitude must be >=0.01.", -1e4f, 1e4f)}};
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
            const auto configure = [&](Engine::SceneComponent& component)
            {
                ApplyTransform(component, args);
                if (args.contains("Scale"))
                {
                    component.SetLocalScale(ToVector(args["Scale"]));
                }
            };
            const auto& object = scene.AddObject(entry->Value, args.value("Name", ""), configure);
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

        Json GetBatchSchema()
        {
            auto types = Names(Shapes);
            for (const auto& light : Lights)
            {
                types.push_back(light.Name);
            }
            auto modes = types;
            for (const auto* mode : {"RandomShape", "RandomLight", "Random"})
            {
                modes.push_back(mode);
            }
            auto item = GetShapeProperties();
            item.update(GetLightProperties());
            item["Type"] = {{"type", "string"}, {"enum", std::move(modes)},
                {"description", "Object type or random type selector. A named type can also be supplied in ShapeType or LightType."}};
            item["Count"] = {{"type", "integer"}, {"minimum", 1}, {"maximum", MaxBatchObjects}, {"default", 1}};
            item["Choices"] = {{"type", "array"}, {"minItems", 1}, {"maxItems", types.size()},
                {"items", {{"type", "string"}, {"enum", std::move(types)}}},
                {"description", "Optional type pool for RandomShape, RandomLight or Random."}};
            item["RandomPosition"] = {{"type", "boolean"},
                {"description", "Use the default scatter area. Repeated objects without a position scatter unless this is false."}};
            item["PositionMin"] = Vector("Lower XYZ bounds for random placement. Supply PositionMax as well.", -1e6f, 1e6f);
            item["PositionMax"] = Vector("Upper XYZ bounds for random placement. Omit Position when using bounds.", -1e6f, 1e6f);
            return ObjectSchema({{"Items", {{"type", "array"}, {"minItems", 1}, {"maxItems", MaxBatchObjects},
                {"items", ObjectSchema(std::move(item))}}},
                {"Seed", {{"type", "integer"}, {"minimum", 0}, {"maximum", std::numeric_limits<uint32_t>::max()},
                    {"description", "Optional reproducible random seed."}}}}, {"Items"});
        }

        struct BatchObject
        {
            const NamedObject* Type;
            const char* Tool;
            Json Arguments;
        };

        struct BatchResult
        {
            uint32_t Seed = 0;
            size_t Next = 0;
            size_t Failed = 0;
            Json ObjectIDs = Json::array();
            Json TypeCounts = Json::object();
            Json Examples = Json::array();
            Json Failures = Json::array();

            void Add(const BatchObject& object, Json result)
            {
                if (result.value("Success", false))
                {
                    ObjectIDs.push_back(result["Data"]["ObjectID"]);
                    auto& count = TypeCounts[object.Type->Name];
                    count = count.is_null() ? size_t{1} : count.get<size_t>() + 1;
                    if (Examples.size() < MaxResultExamples)
                    {
                        Examples.push_back(std::move(result["Data"]));
                    }
                }
                else
                {
                    ++Failed;
                    if (Failures.size() < MaxResultExamples)
                    {
                        result["Index"] = Next;
                        result["Type"] = object.Type->Name;
                        Failures.push_back(std::move(result));
                    }
                }
                ++Next;
            }

            Json Finish(size_t requested, bool bCancel)
            {
                const size_t created = ObjectIDs.size();
                const size_t remaining = requested - Next;
                Json data{{"RequestedCount", requested}, {"CreatedCount", created}, {"FailedCount", Failed},
                    {"CancelledCount", remaining}, {"Seed", Seed}, {"ObjectIDs", std::move(ObjectIDs)},
                    {"TypeCounts", std::move(TypeCounts)}, {"Examples", std::move(Examples)}, {"Failures", std::move(Failures)}};
                if (!bCancel && Failed == 0)
                {
                    return Registry::Success("Scene batch completed. Use CreatedCount and ObjectIDs to report the result.", std::move(data));
                }
                auto result = Registry::Failure(bCancel ? "Cancelled" : "BatchIncomplete",
                    "Some objects were not created. Previously created objects remain in the scene.");
                result["Data"] = std::move(data);
                return result;
            }
        };

        Registry::Step BatchError(const char* code, std::string message)
        {
            return [result = Registry::Failure(code, std::move(message))](bool) { return result; };
        }

        Registry::Step PrepareBatch(EditorScene& scene, const std::optional<std::string>& project, const Registry& tools, const Json& args)
        {
            if (!project || !scene.GetSceneInterface())
            {
                return BatchError("NoActiveProject", "Open or create an Editor project first.");
            }
            const uint32_t seed = args.contains("Seed") ? args["Seed"].get<uint32_t>() : std::random_device{}();
            std::mt19937 random(seed);
            std::vector<BatchObject> plan;
            const auto shapeProperties = GetShapeProperties();
            bool bSkyAvailable = scene.CanAddObject(Type::SkyLight);
            for (auto item : args["Items"])
            {
                auto type = item.value("Type", "");
                const auto shape = item.value("ShapeType", "");
                const auto light = item.value("LightType", "");
                const bool bScatterRequested = item.value("RandomPosition", false);
                const bool bRandomSelector = type == "Random" || type == "RandomShape" || type == "RandomLight";
                if (!shape.empty() && !light.empty())
                {
                    return BatchError("InvalidArguments", "Each item describes a shape or a light. Use two items for a mixed batch.");
                }
                const auto& namedType = shape.empty() ? light : shape;
                if (!namedType.empty())
                {
                    const auto randomType = shape.empty() ? "RandomLight" : "RandomShape";
                    if (!type.empty() && type != "Random" && type != randomType && type != namedType)
                    {
                        return BatchError("InvalidArguments", "Type does not match the named ShapeType or LightType.");
                    }
                    // Models may add a random selector for placement and keep the requested kind in its single-object field.
                    type = namedType;
                }
                if (type.empty())
                {
                    return BatchError("InvalidArguments", "Each item needs Type, ShapeType, or LightType.");
                }
                const size_t count = item["Count"].get<size_t>();
                if (count > MaxBatchObjects - plan.size())
                {
                    return BatchError("BatchTooLarge", "The total Count must not exceed " + std::to_string(MaxBatchObjects) + ".");
                }
                const bool bRandom = type == "Random" || type == "RandomShape" || type == "RandomLight";
                const auto choices = item.value("Choices", Json::array());
                if (!bRandom && !choices.empty())
                {
                    return BatchError("InvalidArguments", "Choices requires a random Type.");
                }
                const bool bHasBounds = item.contains("PositionMin") || item.contains("PositionMax");
                const bool bHasPosition = item.contains("Position");
                const bool bDefaultScatter = !bHasPosition && item.value("RandomPosition", bRandomSelector || count > 1);
                if ((bHasBounds && (!item.contains("PositionMin") || !item.contains("PositionMax"))) ||
                    (bHasPosition && (bHasBounds || bScatterRequested)))
                {
                    return BatchError("InvalidArguments", "Random placement requires PositionMin and PositionMax and omits Position.");
                }
                const auto minimum = bHasBounds ? ToVector(item["PositionMin"]) : Core::Float3{-5, 0, -5};
                const auto maximum = bHasBounds ? ToVector(item["PositionMax"]) : Core::Float3{5, 0, 5};
                if (minimum.X > maximum.X || minimum.Y > maximum.Y || minimum.Z > maximum.Z)
                {
                    return BatchError("InvalidArguments", "Each PositionMin coordinate must be <= PositionMax.");
                }
                for (const auto* key : {"Type", "ShapeType", "LightType", "Count", "Choices", "RandomPosition", "PositionMin", "PositionMax"})
                {
                    item.erase(key);
                }

                std::vector<BatchObject> candidates;
                const auto appendCandidates = [&](const auto& entries, const char* tool, bool bShape)
                {
                    for (const auto& entry : entries)
                    {
                        if (!bRandom)
                        {
                            if (type == entry.Name)
                            {
                                candidates.push_back({&entry, tool, item});
                            }
                            continue;
                        }
                        if ((bShape && type == "RandomLight") || (!bShape && type == "RandomShape") ||
                            (!choices.empty() && std::ranges::find(choices, Json(entry.Name)) == choices.end()) ||
                            (entry.Value == Type::SkyLight && (choices.empty() || bHasBounds || bScatterRequested)))
                        {
                            continue;
                        }
                        bool bCompatible = true;
                        for (const auto& [name, value] : item.items())
                        {
                            if (!(bShape ? shapeProperties.contains(name) : SupportsLightParameter(entry.Value, name)))
                            {
                                bCompatible = false;
                                break;
                            }
                        }
                        if (bCompatible)
                        {
                            candidates.push_back({&entry, tool, item});
                        }
                    }
                };
                appendCandidates(Shapes, "AddShape", true);
                appendCandidates(Lights, "AddLight", false);
                const auto isSky = [](const BatchObject& entry) { return entry.Type->Value == Type::SkyLight; };
                if (bRandom && !bSkyAvailable && candidates.size() > 1)
                {
                    std::erase_if(candidates, isSky);
                }
                for (size_t index = 0; index < count; ++index)
                {
                    if (candidates.empty())
                    {
                        return BatchError("InvalidArguments", "No eligible types for the requested pool and attributes.");
                    }
                    auto object = candidates[std::uniform_int_distribution<size_t>(0, candidates.size() - 1)(random)];
                    const bool bShape = std::string_view(object.Tool) == "AddShape";
                    object.Arguments[bShape ? "ShapeType" : "LightType"] = object.Type->Name;
                    if (object.Type->Value == Type::SkyLight)
                    {
                        bSkyAvailable = false;
                        if (bRandom && candidates.size() > 1)
                        {
                            std::erase_if(candidates, isSky);
                        }
                    }
                    if (bHasBounds || bScatterRequested || (bDefaultScatter && object.Type->Value != Type::SkyLight))
                    {
                        const auto sample = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(random); };
                        const float y = !bHasBounds && !bShape ? sample(1.f, 5.f) : sample(minimum.Y, maximum.Y);
                        object.Arguments["Position"] = Json::array({sample(minimum.X, maximum.X), y, sample(minimum.Z, maximum.Z)});
                    }
                    plan.push_back(std::move(object));
                }
            }
            return [&tools, plan = std::move(plan), result = BatchResult{seed}](bool bCancel) mutable -> std::optional<Json>
            {
                if (!bCancel)
                {
                    const auto& object = plan[result.Next];
                    result.Add(object, tools.Invoke(object.Tool, object.Arguments));
                    if (result.Next < plan.size())
                    {
                        return std::nullopt;
                    }
                }
                return result.Finish(plan.size(), bCancel);
            };
        }
    }

    void RegisterEngineTools(Agent& agent, EditorScene& scene, const std::optional<std::string>& project)
    {
        agent.ToolInstructions =
            "You assist in the RenderingLearn Editor. Use the registered tools for scene operations and report the actual tool results. "
            "Use only listed types and arguments. Do not invent objects or IDs or claim success after an error. "
            "For a single explicit object call AddShape or AddLight. For multiple objects, repetition, or random placement/types use AddSceneObjects. "
            "Use Items=[{ShapeType:Sphere,Count:12},{LightType:PointLight,Count:3}] for repeats or mixed groups. "
            "Random position and random type are independent. Preserve a named type even when the user says random or 随机. "
            "For '随机添加12个球体和6盏点光源', use ShapeType=Sphere with Count=12 and LightType=PointLight with Count=6, plus the requested position bounds. "
            "Use RandomShape, RandomLight, or Random only if the kinds themselves should vary, and use Choices to restrict those kinds. "
            "For random positions use PositionMin and PositionMax, or RandomPosition=true when no bounds are given. "
            "For example, scatter four spheres using ShapeType=Sphere, Count=4, RandomPosition=true. Repeats without positions scatter by default. "
            "Use Position explicitly to place repeats at the same point. "
            "For a ground rectangle use equal Y values. "
            "For example, for 20 random shapes on the ground from -10 to 10 meters, send one item with "
            "Type=RandomShape, Count=20, PositionMin=[-10,0,-10], PositionMax=[10,0,10]. "
            "Give every requested group in Items and preserve requested counts. If the user asks for a batch without a count, use 4 per category. "
            "For a total above 128, split the request into multiple batches of at most 128 objects. "
            "Report CreatedCount and FailedCount from AddSceneObjects. Do not retry already created objects. "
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
            ObjectSchema(GetShapeProperties(), {"ShapeType"}),
            [&scene, &project](const Json& args) { return AddShape(scene, project, args); });
        tools.Register("AddLight", "Create one Editor light. Point: position/color/intensity/range/shadows. Spot also has rotation and cone angles. "
            "Directional: position moves its icon, rotation sets direction; use color/intensity/shadows. Sky: no light arguments except type/name.",
            ObjectSchema(GetLightProperties(), {"LightType"}),
            [&scene, &project](const Json& args) { return AddLight(scene, project, args); });
        tools.RegisterIncremental("AddSceneObjects", "Create a batch of shapes and lights. Items contain Type, Count, and optional "
            "per-type creation properties. Type can be RandomShape, RandomLight or Random. PositionMin/PositionMax specify "
            "random position bounds. Use this for multiple requested objects instead of individual calls. Maximum 128 objects per batch.",
            GetBatchSchema(), [&scene, &project, &tools](const Json& args) { return PrepareBatch(scene, project, tools, args); });
    }
}
