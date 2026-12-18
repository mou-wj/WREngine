#include "Bindings/Bindings.h"
#include "EngineScript.h"
#include "Engine.h"
#include "Log.h"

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

            RegisterMathBindings(module);
            RegisterAssetBindings(module, state);
            RegisterSceneBindings(module, state);
            RegisterCameraBindings(module, state);
            py::module_::import("sys").attr("modules")["engine"] = module;

            // Use the actual bound signatures and docstrings as the API index.
            m_Documentation = "# engine\n\n";
            m_Functions.clear();
            auto describe = [this](py::handle object, const std::string& prefix)
            {
                for (auto key : py::module_::import("builtins").attr("dir")(object))
                {
                    auto name = key.cast<std::string>();
                    if (name.starts_with("_") && name != "__init__" && name != "__mul__" && name != "__add__" && name != "__sub__")
                    {
                        continue;
                    }
                    auto member = object.attr(key);
                    if (py::isinstance<py::type>(member) || (name.starts_with("_") && !object.attr("__dict__").contains(key)))
                    {
                        continue;
                    }
                    if (PyCallable_Check(member.ptr()))
                    {
                        m_Functions.push_back(prefix + name);
                    }
                    m_Documentation += "### " + prefix + name + "\n\n```text\n" +
                        py::str(member.attr("__doc__")).cast<std::string>() + "\n```\n\n";
                }
            };
            describe(module, "engine.");
            for (auto key : py::module_::import("builtins").attr("dir")(module))
            {
                auto name = key.cast<std::string>();
                if (!name.starts_with("_") && py::isinstance<py::type>(module.attr(key)))
                {
                    m_Documentation += "## " + name + "\n\n";
                    describe(module.attr(key), name + ".");
                }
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
        m_Runtime.DestroyContext(m_Context);
        m_Context = {};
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
