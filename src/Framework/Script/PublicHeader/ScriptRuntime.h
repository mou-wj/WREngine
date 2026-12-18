#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <variant>
#include <vector>

namespace Script
{
    // Opaque token. All interpreter references stay in Script.
    struct ScriptContext
    {
        uint64_t Id = 0;
    };

    using ScriptValue = std::variant<std::monostate, bool, int64_t, double, std::string>;
    using ScriptCallback = std::function<void(const std::string&)>;

    enum class EScriptStatus { Unavailable, InvalidContext, ScriptError, Success };

    struct ScriptResult
    {
        bool bSuccess = false;
        EScriptStatus Status = EScriptStatus::Unavailable;
        std::string Output;
        std::string Error;
        std::string ExceptionType;
        std::string Message;
        std::string Traceback;
        std::string FileName;
        int32_t LineNumber = -1;
        double ExecutionTime = 0.0; // milliseconds
        ScriptValue Value;
    };

    class ScriptRuntime
    {
    public:
        virtual ~ScriptRuntime() = default;
        virtual bool IsInitialized() const = 0;
        virtual ScriptContext CreateContext() = 0;
        virtual bool DestroyContext(ScriptContext context) = 0;
        virtual bool ResetContext(ScriptContext context) = 0;
        virtual ScriptResult ExecuteString(ScriptContext context, const std::string& source) = 0;
        virtual ScriptResult ExecuteFile(ScriptContext context, const std::string& path) = 0;
        virtual ScriptResult CallFunction(ScriptContext context, const std::string& name,
            const std::vector<ScriptValue>& arguments = {}) = 0;
        virtual ScriptResult SetVariable(ScriptContext context, const std::string& name, const ScriptValue& value) = 0;
        virtual ScriptResult GetVariable(ScriptContext context, const std::string& name) = 0;
        virtual void SetOutputCallback(ScriptCallback callback) = 0;
        virtual void SetErrorCallback(ScriptCallback callback) = 0;

    protected:
        virtual bool Initialize() = 0;
        virtual void Shutdown() = 0;
    };
}
