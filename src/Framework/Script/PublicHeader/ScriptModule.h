#pragma once

#include "Module.h"
#include "EngineScript.h"

namespace Script
{
    class PythonRuntime;

    class SCRIPT_API ScriptModule final : public Core::Module
    {
    public:
        ScriptModule();
        ~ScriptModule() override;
        void StartupModule() override;
        void ShutdownModule() override;
        bool IsLoaded() const override { return IsInitialized(); }
        bool IsInitialized() const;
        ScriptRuntime& GetRuntime();
        EngineScript& GetEngineScript();

    private:
        std::unique_ptr<PythonRuntime> m_Runtime;
        EngineScript m_EngineScript;
    };
}
