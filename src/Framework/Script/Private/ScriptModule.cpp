#include "Python/PythonRuntime.h"
#include "ScriptModule.h"

namespace Script
{
    ScriptModule::ScriptModule() : m_Runtime(std::make_unique<PythonRuntime>()), m_EngineScript(*m_Runtime) {}
    ScriptModule::~ScriptModule() = default;

    void ScriptModule::StartupModule()
    {
        if (IsInitialized() || !m_Runtime->Initialize())
        {
            return;
        }
        if (!m_EngineScript.Initialize())
        {
            ShutdownModule();
        }
    }

    void ScriptModule::ShutdownModule()
    {
        if (!IsInitialized())
        {
            return;
        }
        if (!m_Runtime->IsOwnerThread())
        {
            LOG_ERROR("[Script] Shutdown must run on the startup thread.");
            return;
        }
        m_EngineScript.Shutdown();
        m_Runtime->Shutdown();
    }

    bool ScriptModule::IsInitialized() const { return m_Runtime->IsInitialized(); }
    ScriptRuntime& ScriptModule::GetRuntime() { return *m_Runtime; }
    EngineScript& ScriptModule::GetEngineScript() { return m_EngineScript; }

    IMPLEMENT_SIMPLE_MODULE(ScriptModule, "Script")
}
