#include "Bindings/Bindings.h"
#include "EngineScript.h"
#include "Engine.h"
#include "Log.h"
#include "PathInfo.h"
#include <unordered_set>

namespace Script
{
    BindingState& CheckState(const WeakState& state, bool requireEngine)
    {
        auto current = state.lock();
        if (!current || current->Owner != std::this_thread::get_id())
        {
            throw std::runtime_error("Engine access requires an active script on its control thread");
        }
        if (requireEngine && !Engine::GetEngineInstance())
        {
            throw std::runtime_error("Engine is not running");
        }
        return *current;
    }

    EngineScript::EngineScript(ScriptRuntime& runtime) : m_Runtime(runtime) {}

    bool EngineScript::Initialize()
    {
        m_State = std::make_shared<BindingState>();
        WeakState state = m_State;
        py::gil_scoped_acquire gil;
        try
        {
            // Register in this interpreter only. A later startup receives fresh types and handles.
            auto types = py::module_::import("types");
            auto module = types.attr("ModuleType")("engine").cast<py::module_>();
            module.doc() = "Engine control thread API for trusted local scripts.";
            module.def("is_running", [state]
            {
                CheckState(state, false);
                return Engine::GetEngineInstance() != nullptr;
            }, "Read Engine startup state.");
            module.def("log", [](const std::string& text) { LOG_INFO("%s", text.c_str()); }, "text"_a, "Write to the engine log.");
            module.def("log_warning", [](const std::string& text) { LOG_WARN("%s", text.c_str()); }, "text"_a, "Log a warning.");
            module.def("log_error", [](const std::string& text) { LOG_ERROR("%s", text.c_str()); }, "text"_a, "Log an error.");

            module.def("list_bindings", [state]
            {
                std::vector<std::string> names;
                for (const auto& [name, description] : CheckState(state, false).Descriptions.items())
                {
                    names.push_back(name);
                }
                return names;
            }, "List binding groups available for describe_binding.");
            module.def("describe_binding", [state](const std::string& name)
            {
                const auto& descriptions = CheckState(state, false).Descriptions;
                if (!descriptions.contains(name))
                {
                    throw py::key_error(name);
                }
                return py::module_::import("json").attr("loads")(descriptions.at(name).dump());
            }, "name"_a, "Return usage, rules, signatures and host operations for one binding.");

            // Object and Scene are extended by several bindings. Record only the members
            // newly registered by each group, using pybind11's actual signatures and defaults.
            std::unordered_set<std::string> indexed;
            auto capture = [&](BindingInfo info, std::initializer_list<const char*> targets)
            {
                auto& group = m_State->Descriptions[info.Name];
                group = {{"Summary", info.Summary}, {"Rules", info.Rules}, {"Example", info.Example},
                    {"Members", nlohmann::json::object()}, {"Operations", nlohmann::json::object()}};
                for (const char* target : targets)
                {
                    py::object type = module;
                    if (std::string_view(target) != "engine")
                    {
                        type = module.attr(target);
                    }
                    for (auto key : py::module_::import("builtins").attr("dir")(type))
                    {
                        auto name = key.cast<std::string>();
                        if (name.starts_with("_") && name != "__init__" && name != "__mul__" &&
                            name != "__add__" && name != "__sub__" && name != "__eq__")
                        {
                            continue;
                        }
                        if (!type.attr("__dict__").contains(key))
                        {
                            continue;
                        }
                        auto member = type.attr(key);
                        auto path = std::string(target) + "." + name;
                        if (py::isinstance<py::type>(member) || !indexed.insert(path).second)
                        {
                            continue;
                        }
                        bool callable = PyCallable_Check(member.ptr()) != 0;
                        bool writable = py::hasattr(member, "fset") && !member.attr("fset").is_none();
                        bool destructive = name == "clear" || name == "remove_object" || name == "remove_objects" ||
                            name == "set_mesh" || name == "set_material";
                        bool changes = writable || name.starts_with("set_") || name.starts_with("add_") ||
                            name.starts_with("create_") || name == "load_asset" || name == "look_at" || name.starts_with("log");
                        auto doc = member.attr("__doc__");
                        std::string declaration = doc.is_none() ? "" : py::str(doc).cast<std::string>();
                        // pybind11 installs a placeholder __init__ on handles with no public constructor.
                        if (name == "__init__" && !declaration.starts_with("__init__("))
                        {
                            continue;
                        }
                        if (name == "value" && declaration.empty() && py::hasattr(type, "__members__"))
                        {
                            declaration = "Read the numeric enum value.";
                        }
                        group["Members"][path] = {{"Declaration", std::move(declaration)},
                            {"Kind", callable ? "callable" : "attribute"},
                            {"Access", destructive ? "destructive" : changes ? "write" : "read"}};
                    }
                }
            };
            capture({"Engine", "Runtime status, logs and binding help.", "Run on the script control thread.",
                "engine.describe_binding('Scene')"}, {"engine"});
            capture(RegisterMathBindings(module), {"Vector2", "Vector3", "Vector4", "Color", "Transform", "Matrix4", "Quaternion"});
            capture(RegisterAssetBindings(module, state), {"engine", "Asset"});
            auto object = py::class_<ObjectHandle>(module, "Object");
            capture(RegisterObjectBindings(object), {"Object"});
            capture(RegisterMeshBindings(object), {"Object"});
            capture(RegisterMaterialBindings(module, object), {"Object", "Material"});
            capture(RegisterLightBindings(object), {"Object"});
            auto scene = py::class_<SceneHandle>(module, "Scene", "Script-owned nodes of the attached Engine scene.");
            capture(RegisterSceneBindings(module, state, scene), {"engine", "Scene"});
            capture(RegisterRenderSettingBindings(module, scene), {"Scene", "GI", "Resolution", "TransparencyView"});
            capture(RegisterCameraBindings(module, state), {"engine", "Camera"});
            RegisterHostBindings(module, state);
            py::module_::import("sys").attr("modules")["engine"] = module;
            m_Operations = m_Runtime.CreateContext();
            auto load = m_Runtime.ExecuteFile(m_Operations, Core::GetExecutableDir() + "/Python/SceneOperations.py");
            auto schemas = load.bSuccess ? m_Runtime.CallFunction(m_Operations, "describe_operations") : load;
            if (!schemas.bSuccess)
            {
                LOG_ERROR("[Script] Cannot load scene operations: %s", schemas.Traceback.c_str());
                return false;
            }
            auto operations = nlohmann::json::parse(std::get<std::string>(schemas.Value));
            for (auto& [name, operation] : operations.items())
            {
                auto& binding = m_State->Descriptions.at(operation.at("Binding").get<std::string>());
                binding["Operations"][name] = std::move(operation);
            }

            m_Documentation = "# engine\n\n";
            m_Functions.clear();
            std::map<std::string, std::string> byType;
            for (const auto& [name, group] : m_State->Descriptions.items())
            {
                for (const auto& [path, member] : group.at("Members").items())
                {
                    if (member.at("Kind") == "callable")
                    {
                        m_Functions.push_back(path);
                    }
                    byType[path.substr(0, path.find('.'))] += "### " + path + "\n\n" + name + " / " +
                        member.at("Access").get<std::string>() + "\n\n```text\n" +
                        member.at("Declaration").get<std::string>() + "\n```\n\n";
                }
            }
            for (const auto& [type, text] : byType)
            {
                m_Documentation += "## " + type + "\n\n" + text;
            }
            m_Context = m_Runtime.CreateContext();
            return m_Context.Id != 0;
        }
        catch (const std::exception& error)
        {
            LOG_ERROR("[Script] Cannot register engine: %s", error.what());
            return false;
        }
    }

    bool EngineScript::SetScene(std::shared_ptr<Engine::SceneInterface> scene,
        std::shared_ptr<Engine::Camera> camera, std::string name)
    {
        if (!m_State || m_State->Owner != std::this_thread::get_id() || (scene && !Engine::GetEngineInstance()))
        {
            return false;
        }
        m_State->Clear();
        ++m_State->SceneRevision;
        m_State->Shapes.clear();
        m_State->Name = std::move(name);
        m_State->Scene = std::move(scene);
        m_State->Camera = m_State->Scene ? std::move(camera) : nullptr;
        return true;
    }

    void EngineScript::Shutdown()
    {
        SetScene(nullptr);
        m_State.reset();
        m_Runtime.DestroyContext(m_Operations);
        m_Operations = {};
        m_Runtime.DestroyContext(m_Context);
        m_Context = {};
    }

    const nlohmann::json& EngineScript::GetBindingDescriptions() const
    {
        static const auto empty = nlohmann::json::object();
        return m_State ? m_State->Descriptions : empty;
    }

    const nlohmann::json* EngineScript::GetBindingDescription(const std::string& name) const
    {
        const auto& groups = GetBindingDescriptions();
        auto it = groups.find(name);
        return it == groups.end() ? nullptr : &*it;
    }

    ScriptResult EngineScript::CallSceneOperation(const SceneHost& host, const std::string& operation,
        const nlohmann::json& arguments)
    {
        ScriptResult failure;
        if (!m_State || m_State->Owner != std::this_thread::get_id() || m_State->Host || !Engine::GetEngineInstance())
        {
            failure.Message = "Scene operation requires a running Engine on the script thread";
            return failure;
        }
        if (!arguments.is_object() || !std::ranges::any_of(m_State->Descriptions, [&](const auto& binding)
            {
                return binding.at("Operations").contains(operation);
            }))
        {
            failure.Message = "Unknown scene operation or invalid arguments";
            failure.Status = EScriptStatus::ScriptError;
            return failure;
        }

        // Only a fixed dispatcher receives the model's arguments, always as data.
        struct HostScope
        {
            BindingState& State;
            ~HostScope() { State.Host = nullptr; }
        } scope{*m_State};
        m_State->Host = &host;
        return m_Runtime.CallFunction(m_Operations, "invoke", {operation, arguments.dump()});
    }

    ScriptResult EngineScript::ExecuteString(const std::string& source) { return m_Runtime.ExecuteString(m_Context, source); }
    ScriptResult EngineScript::ExecuteFile(const std::string& path) { return m_Runtime.ExecuteFile(m_Context, path); }
    bool EngineScript::ResetContext()
    {
        if (m_Runtime.ResetContext(m_Context))
        {
            return true;
        }
        auto context = m_Runtime.CreateContext();
        if (!context.Id)
        {
            return false;
        }
        m_Context = context;
        return true;
    }
    std::string EngineScript::GetAPIDocumentation() const { return m_Documentation; }
    std::vector<std::string> EngineScript::GetAvailableFunctions() const { return m_Functions; }

    std::string EngineScript::GetTypeDocumentation(const std::string& name) const
    {
        auto start = m_Documentation.find("\n## " + name + "\n");
        if (start == std::string::npos)
        {
            return {};
        }
        auto end = m_Documentation.find("\n## ", start + 1);
        return m_Documentation.substr(start + 1, end - start - 1);
    }
}
