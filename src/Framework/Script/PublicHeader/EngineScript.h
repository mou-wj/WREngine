#pragma once

#include "ScriptRuntime.h"
#include <memory>
#include <nlohmann/json.hpp>

namespace Engine
{
    class SceneInterface;
    class Camera;
    class SceneComponent;
    struct ProjectNode;
}

namespace Script
{
    struct BindingState;

    // Borrowed only for the synchronous call. The host publishes and owns every new node.
    struct SceneHost
    {
        using Configure = std::function<void(Engine::SceneComponent&)>;
        const std::string& Project;
        const std::vector<Engine::ProjectNode>& Objects;
        std::function<const Engine::ProjectNode&(const std::string&, const std::string&, const Configure&)> AddObject;
    };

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
        const nlohmann::json& GetBindingDescriptions() const;
        const nlohmann::json* GetBindingDescription(const std::string& name) const;
        ScriptResult CallSceneOperation(const SceneHost& host, const std::string& operation, const nlohmann::json& arguments);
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
        ScriptContext m_Operations;
        std::shared_ptr<BindingState> m_State;
        std::string m_Documentation;
        std::vector<std::string> m_Functions;
    };
}
