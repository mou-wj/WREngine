#include "PythonRuntime.h"
#include <pybind11/stl.h>
#include "PathInfo.h"
#include "Log.h"
#include <chrono>
#include <filesystem>
#include <fstream>

namespace Script
{
    bool PythonRuntime::Initialize()
    {
        if (Py_IsInitialized())
        {
            LOG_ERROR("[Script] CPython is already owned by another host.");
            return false;
        }

        auto directory = std::filesystem::path(Core::GetExecutableDir()) / "Python";
        std::ifstream helper(directory / "Runtime.py", std::ios::binary);
        if (!helper)
        {
            LOG_ERROR("[Script] Missing Python/Runtime.py.");
            return false;
        }
        std::string source(std::istreambuf_iterator<char>{helper}, {});
        PyConfig config;
        PyConfig_InitIsolatedConfig(&config);
        config.site_import = 0;
        config.write_bytecode = 0;
        config.install_signal_handlers = 0;
        if (PyStatus_Exception(PyConfig_SetString(&config, &config.home, directory.wstring().c_str())))
        {
            PyConfig_Clear(&config);
            LOG_ERROR("[Script] Cannot set Python home.");
            return false;
        }

        // pybind11 clears PyConfig. Keep Python exceptions inside the interpreter lifetime.
        try
        {
            py::initialize_interpreter(&config, 0, nullptr, false);
            py::dict globals;
            py::exec(source, globals);
            m_Run = globals["run"];
        }
        catch (const std::exception& error)
        {
            LOG_ERROR("[Script] Python initialization failed: %s", error.what());
        }
        if (!m_Run)
        {
            if (Py_IsInitialized())
            {
                py::finalize_interpreter();
            }
            return false;
        }
        m_Owner = std::this_thread::get_id();
        m_ThreadState = PyEval_SaveThread();
        return true;
    }

    void PythonRuntime::Shutdown()
    {
        PyEval_RestoreThread(m_ThreadState);
        m_ThreadState = nullptr;
        m_Contexts.clear();
        m_Run = py::object();
        m_Output = {};
        m_Error = {};
        py::finalize_interpreter();
    }

    ScriptContext PythonRuntime::CreateContext()
    {
        if (!IsOwnerThread() || !IsInitialized())
        {
            return {};
        }
        py::gil_scoped_acquire gil;
        ScriptContext context{m_NextId++};
        m_Contexts.try_emplace(context.Id);
        return context;
    }

    bool PythonRuntime::DestroyContext(ScriptContext context)
    {
        if (!IsOwnerThread() || !IsInitialized())
        {
            return false;
        }
        py::gil_scoped_acquire gil;
        return m_Contexts.erase(context.Id) != 0;
    }

    bool PythonRuntime::ResetContext(ScriptContext context)
    {
        if (!IsOwnerThread() || !IsInitialized() || !m_Contexts.contains(context.Id))
        {
            return false;
        }
        py::gil_scoped_acquire gil;
        m_Contexts.at(context.Id) = PythonContext{};
        return true;
    }

    ScriptResult PythonRuntime::ExecuteString(ScriptContext context, const std::string& source)
    {
        return Run(context, "exec", source);
    }

    ScriptResult PythonRuntime::ExecuteFile(ScriptContext context, const std::string& path)
    {
        return Run(context, "file", path);
    }

    ScriptResult PythonRuntime::CallFunction(ScriptContext context, const std::string& name,
        const std::vector<ScriptValue>& arguments)
    {
        return Run(context, "call", name, arguments);
    }

    ScriptResult PythonRuntime::SetVariable(ScriptContext context, const std::string& name, const ScriptValue& value)
    {
        return Run(context, "set", name, {value});
    }

    ScriptResult PythonRuntime::GetVariable(ScriptContext context, const std::string& name)
    {
        return Run(context, "get", name);
    }

    static ScriptValue ReadValue(py::handle value)
    {
        if (value.is_none())
        {
            return {};
        }
        if (py::isinstance<py::bool_>(value))
        {
            return value.cast<bool>();
        }
        if (py::isinstance<py::int_>(value))
        {
            return value.cast<int64_t>();
        }
        if (py::isinstance<py::float_>(value))
        {
            return value.cast<double>();
        }
        return value.cast<std::string>();
    }

    ScriptResult PythonRuntime::Run(ScriptContext context, const char* operation, const std::string& input,
        const std::vector<ScriptValue>& arguments)
    {
        ScriptResult result;
        if (!IsOwnerThread() || !IsInitialized())
        {
            result.Message = "Script requires a running interpreter on the startup thread";
            return result;
        }
        auto it = m_Contexts.find(context.Id);
        if (it == m_Contexts.end())
        {
            result.Status = EScriptStatus::InvalidContext;
            result.Message = "Unknown or expired script context";
            return result;
        }

        auto start = std::chrono::steady_clock::now();
        {
            py::gil_scoped_acquire gil;
            try
            {
                auto data = m_Run(it->second.Globals, operation, input, arguments).cast<py::dict>();
                result.Output = data["output"].cast<std::string>();
                result.Error = data["error"].cast<std::string>();
                result.ExceptionType = data["exception"].cast<std::string>();
                result.Message = data["message"].cast<std::string>();
                result.Traceback = data["traceback"].cast<std::string>();
                result.FileName = data["filename"].cast<std::string>();
                result.LineNumber = data["line"].cast<int32_t>();
                result.Value = ReadValue(data["value"]);
                result.bSuccess = result.ExceptionType.empty();
            }
            catch (const std::exception& error)
            {
                result.ExceptionType = "PythonBindingError";
                result.Message = error.what();
            }
        }
        result.ExecutionTime = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        result.Status = result.bSuccess ? EScriptStatus::Success : EScriptStatus::ScriptError;
        if (m_Output && !result.Output.empty())
        {
            m_Output(result.Output);
        }
        if (m_Error && (!result.Error.empty() || !result.bSuccess))
        {
            m_Error(result.Error + (result.Traceback.empty() ? result.Message : result.Traceback));
        }
        return result;
    }
}
