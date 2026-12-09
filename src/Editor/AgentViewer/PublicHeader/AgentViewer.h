#pragma once

#include <memory>

namespace Editor
{
    class Agent;
    class AgentViewerState;

    class AGENTVIEWER_API AgentViewer
    {
    public:
        AgentViewer();
        ~AgentViewer();
        void Tick();
        void Draw();

    private:
        std::unique_ptr<Agent> m_Agent;
        std::unique_ptr<AgentViewerState> m_State;
    };
}
