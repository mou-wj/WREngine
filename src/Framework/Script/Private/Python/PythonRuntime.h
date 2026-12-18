#pragma once

#include <pybind11/embed.h>
#include "ScriptRuntime.h"
#include <thread>
#include <unordered_map>

namespace Script
{
    namespace py = pybind11;

    struct PythonContext
    {
        py::dict Globals;
        PythonContext() { Globals["__name__"] = "__main__"; }
    };

    class PythonRuntime final : public ScriptRuntime
    {
    public:
        bool Initialize() override;
        void Shutdown() override;
        bool IsInitialized() const override { return m_ThreadState != nullptr; }
        bool IsOwnerThread() const { return m_Owner == std::this_thread::get_id(); }
        ScriptContext CreateContext() override;
        bool DestroyContext(ScriptContext context) override;
        bool ResetContext(ScriptContext context) override;
        ScriptResult ExecuteString(ScriptContext context, const std::string& source) override;
        ScriptResult ExecuteFile(ScriptContext context, const std::string& path) override;
        ScriptResult CallFunction(ScriptContext context, const std::string& name,
            const std::vector<ScriptValue>& arguments) override;
        ScriptResult SetVariable(ScriptContext context, const std::string& name, const ScriptValue& value) override;
        ScriptResult GetVariable(ScriptContext context, const std::string& name) override;
        void SetOutputCallback(ScriptCallback callback) override { m_Output = std::move(callback); }
        void SetErrorCallback(ScriptCallback callback) override { m_Error = std::move(callback); }

    private:
        ScriptResult Run(ScriptContext context, const char* operation, const std::string& input,
            const std::vector<ScriptValue>& arguments = {});
        std::unordered_map<uint64_t, PythonContext> m_Contexts;
        uint64_t m_NextId = 1;
        std::thread::id m_Owner;
        PyThreadState* m_ThreadState = nullptr;
        py::object m_Run;
        ScriptCallback m_Output;
        ScriptCallback m_Error;
    };
}
