#include "EngineTools.h"

#include "Agent.h"
#include "EditorScene.h"
#include "ScriptModule.h"
#include "Math.hpp"
#include <algorithm>
#include <span>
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

        Json ObjectSchema(Json properties, std::initializer_list<const char*> required = {})
        {
            return {{"type", "object"}, {"properties", std::move(properties)}, {"required", required}, {"additionalProperties", false}};
        }

        Core::Float3 ToVector(const Json& value)
        {
            return {value[0].get<float>(), value[1].get<float>(), value[2].get<float>()};
        }

        Json DescribeBinding(const Script::EngineScript& script, const Json& args)
        {
            const auto* group = script.GetBindingDescription(args.at("Binding"));
            if (!group)
            {
                return Registry::Failure("UnknownBinding", "Unknown binding group.");
            }
            const auto& members = group->at("Members");
            const auto member = args.value("Member", "");
            if (!member.empty())
            {
                if (!members.contains(member))
                {
                    return Registry::Failure("UnknownMember", "Use the qualified member name from this binding.");
                }
                return Registry::Success(member, members.at(member));
            }
            Json data = {{"Summary", group->at("Summary")}, {"Rules", group->at("Rules")}, {"Example", group->at("Example")},
                {"Members", Json::array()}, {"Tools", Json::object()}};
            for (const auto& [path, info] : members.items())
            {
                data["Members"].push_back(path);
            }
            for (const auto& [name, operation] : group->at("Operations").items())
            {
                data["Tools"][name] = operation.at("Example");
            }
            return Registry::Success("Python API reference. Only registered tools are callable by the agent.", std::move(data));
        }

        Json InvokeOperation(Script::EngineScript& script, EditorScene& scene, const std::optional<std::string>& project,
            const std::string& operation, const Json& args, std::vector<EditorScene::Object>* batch = nullptr)
        {
            if (!project || !scene.GetSceneInterface())
            {
                return Registry::Failure("NoActiveProject", "Open or create an Editor project first.");
            }
            if (args.value("LightType", "") == "SkyLight" && !scene.CanAddObject(Type::SkyLight))
            {
                return Registry::Failure("SkyLightAlreadyExists", "The scene already has a SkyLight.");
            }

            // EditorScene remains responsible for registration, selection and project persistence.
            Script::SceneHost host{*project, scene.GetObjects(),
                [&scene, batch](const std::string& kind, const std::string& name, const Script::SceneHost::Configure& configure)
                    -> const Engine::ProjectNode&
                {
                    for (const auto& entries : {std::span<const NamedObject>(Shapes), std::span<const NamedObject>(Lights)})
                    {
                        auto entry = std::ranges::find(entries, kind, &NamedObject::Name);
                        if (entry != entries.end())
                        {
                            if (batch)
                            {
                                return scene.PrepareObject(*batch, entry->Value, name, configure);
                            }
                            return scene.AddObject(entry->Value, name, configure);
                        }
                    }
                    throw std::invalid_argument("Unsupported Editor object type: " + kind);
                }};
            const auto result = script.CallSceneOperation(host, operation, args);
            if (!result.bSuccess)
            {
                return Registry::Failure("ScriptError", result.Message);
            }
            auto data = Json::parse(std::get<std::string>(result.Value), nullptr, false);
            if (!data.is_object())
            {
                return Registry::Failure("ScriptError", "Invalid script operation result.");
            }
            return Registry::Success(operation + " completed.", std::move(data));
        }

        Json GetSupportedLightTypes(const Json& light)
        {
            auto types = Json::array();
            const auto& definitions = light.at("Parameters").at("properties");
            for (const auto& [type, keys] : light.at("SupportedParameters").items())
            {
                auto parameters = Json::object();
                for (const auto& key : keys)
                {
                    auto& name = key.get_ref<const std::string&>();
                    parameters[name] = definitions.at(name);
                }
                types.push_back({{"LightType", type}, {"Parameters", std::move(parameters)}});
            }
            return Registry::Success("Supported Editor lights. One SkyLight per scene.", {{"Types", std::move(types)}});
        }

        Json GetBatchSchema(const Json& shapeProperties, const Json& lightProperties)
        {
            auto types = shapeProperties.at("ShapeType").at("enum");
            for (const auto& light : lightProperties.at("LightType").at("enum"))
            {
                types.push_back(light);
            }
            auto modes = types;
            for (const auto* mode : {"RandomShape", "RandomLight", "Random"})
            {
                modes.push_back(mode);
            }
            auto item = shapeProperties;
            item.update(lightProperties);
            item["Type"] = {{"type", "string"}, {"enum", std::move(modes)},
                {"description", "Object type or random type selector. A named type can also be supplied in ShapeType or LightType."}};
            item["Count"] = {{"type", "integer"}, {"minimum", 1}, {"maximum", MaxBatchObjects}, {"default", 1}};
            item["Choices"] = {{"type", "array"}, {"minItems", 1}, {"maxItems", types.size()},
                {"items", {{"type", "string"}, {"enum", std::move(types)}}},
                {"description", "Optional type pool for RandomShape, RandomLight or Random."}};
            item["RandomPosition"] = {{"type", "boolean"},
                {"description", "Use the default scatter area. Repeated objects without a position scatter unless this is false."}};
            item["PositionMin"] = item["Position"];
            item["PositionMax"] = item["Position"];
            item["PositionMin"]["description"] = "Lower XYZ bounds for random placement. Supply PositionMax as well.";
            item["PositionMax"]["description"] = "Upper XYZ bounds for random placement. Omit Position when using bounds.";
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

        Registry::Step PrepareBatch(EditorScene& scene, const std::optional<std::string>& project, Script::EngineScript& script,
            const Json& shapeProperties, const Json& lightParameters, const Json& args)
        {
            if (!project || !scene.GetSceneInterface())
            {
                return BatchError("NoActiveProject", "Open or create an Editor project first.");
            }
            const uint32_t seed = args.contains("Seed") ? args["Seed"].get<uint32_t>() : std::random_device{}();
            std::mt19937 random(seed);
            std::vector<BatchObject> plan;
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
                            if (bShape)
                            {
                                bCompatible = shapeProperties.contains(name);
                            }
                            else
                            {
                                const auto& keys = lightParameters.at(entry.Name);
                                bCompatible = std::ranges::find(keys, Json(name)) != keys.end();
                            }
                            if (!bCompatible)
                            {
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
            return [&script, &scene, &project, plan = std::move(plan), result = BatchResult{seed}](bool bCancel) mutable -> std::optional<Json>
            {
                if (!bCancel)
                {
                    // Keep cancellation between ticks, but register each completed chunk in one scene operation.
                    constexpr size_t objectsPerStep = 16;
                    const size_t end = std::min(plan.size(), result.Next + objectsPerStep);
                    std::vector<EditorScene::Object> batch;
                    batch.reserve(end - result.Next);
                    while (result.Next < end)
                    {
                        const auto& object = plan[result.Next];
                        result.Add(object, InvokeOperation(script, scene, project, object.Tool, object.Arguments, &batch));
                    }
                    scene.AddObjects(std::move(batch));
                    if (result.Next < plan.size())
                    {
                        return std::nullopt;
                    }
                }
                return result.Finish(plan.size(), bCancel);
            };
        }
    }

    Script::EngineScript* RegisterEngineTools(Agent& agent, EditorScene& scene, const std::optional<std::string>& project)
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
        auto module = std::dynamic_pointer_cast<Script::ScriptModule>(Core::ModuleManager::Get().GetModule("Script"));
        if (!module || !module->IsInitialized())
        {
            return nullptr;
        }
        auto& script = module->GetEngineScript();
        auto& tools = agent.GetToolRegistry();
        const auto& groups = script.GetBindingDescriptions();
        auto names = Json::array();
        for (const auto& [binding, group] : groups.items())
        {
            names.push_back(binding);
            for (const auto& [name, operation] : group.at("Operations").items())
            {
                tools.Register(name, operation.at("Description"), operation.at("Parameters"),
                    [&script, &scene, &project, operationName = name](const Json& args)
                    {
                        return InvokeOperation(script, scene, project, operationName, args);
                    });
            }
        }
        tools.Register("DescribeBinding", "Read Python binding rules and tool examples. Optional qualified Member returns its signature.",
            ObjectSchema({{"Binding", {{"type", "string"}, {"enum", std::move(names)}}},
                {"Member", {{"type", "string"}, {"maxLength", 128}}}}, {"Binding"}),
            [&script](const Json& args) { return DescribeBinding(script, args); });

        const auto& shape = groups.at("Scene").at("Operations").at("AddShape").at("Parameters").at("properties");
        const auto& light = groups.at("Light").at("Operations").at("AddLight");
        tools.Register("GetSupportedShapeTypes", "List Editor built-in shape types.", ObjectSchema(Json::object()),
            [&shape](const Json&) { return Registry::Success("Supported Editor shapes.", {{"Types", shape.at("ShapeType").at("enum")}}); });
        tools.Register("GetSupportedLightTypes", "List light types, supported parameters and ranges.", ObjectSchema(Json::object()),
            [&light](const Json&) { return GetSupportedLightTypes(light); });
        tools.RegisterIncremental("AddSceneObjects", "Create a batch of shapes and lights. Items contain Type, Count, and optional "
            "per-type creation properties. Type can be RandomShape, RandomLight or Random. PositionMin/PositionMax specify "
            "random position bounds. Use this for multiple requested objects instead of individual calls. Maximum 128 objects per batch.",
            GetBatchSchema(shape, light.at("Parameters").at("properties")),
            [&scene, &project, &script, &shape, &light](const Json& args)
            {
                return PrepareBatch(scene, project, script, shape, light.at("SupportedParameters"), args);
            });
        return &script;
    }
}
