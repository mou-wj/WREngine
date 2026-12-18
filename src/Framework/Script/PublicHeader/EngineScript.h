#pragma once

#include "ScriptRuntime.h"
#include <memory>

namespace Engine
{
    class SceneInterface;
    class Camera;
}

namespace Script
{
    struct BindingState;

    class SCRIPT_API EngineScript final
    {
    public:
        EngineScript(const EngineScript&) = delete;
        EngineScript& operator=(const EngineScript&) = delete;

        // Pass null to detach. Only script-created nodes participate in enumeration and clear.
        bool SetScene(std::shared_ptr<Engine::SceneInterface> scene, std::shared_ptr<Engine::Camera> camera = {},
            std::string name = "Scene");
        ScriptResult ExecuteString(const std::string& source);
        ScriptResult ExecuteFile(const std::string& path);
        ScriptContext GetContext() const { return m_Context; }
        bool ResetContext();
        std::string GetAPIDocumentation() const;
        std::vector<std::string> GetAvailableFunctions() const;
        std::string GetTypeDocumentation(const std::string& name) const;

    private:
        friend class ScriptModule;
        explicit EngineScript(ScriptRuntime& runtime);
        bool Initialize();
        void Shutdown();

        ScriptRuntime& m_Runtime;
        ScriptContext m_Context;
        std::shared_ptr<BindingState> m_State;
        std::string m_Documentation;
        std::vector<std::string> m_Functions;
    };
}
