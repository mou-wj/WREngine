#pragma once

#include <memory>
#include <optional>
#include <string>

namespace Editor
{
    class Agent;
    class AgentViewerState;
    class EditorScene;

    class AGENTVIEWER_API AgentViewer
    {
    public:
        explicit AgentViewer(EditorScene& scene);
        ~AgentViewer();
        void Tick();
        void Draw();
        void SetSceneProject(std::optional<std::string> name);

    private:
        std::unique_ptr<Agent> m_Agent;
        std::unique_ptr<AgentViewerState> m_State;
    };
}
