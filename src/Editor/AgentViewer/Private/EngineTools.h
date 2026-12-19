#pragma once

#include <optional>
#include <string>

namespace Script { class EngineScript; }

namespace Editor
{
    class Agent;
    class EditorScene;

    const Script::EngineScript* RegisterEngineTools(Agent& agent, EditorScene& scene, const std::optional<std::string>& project);
}
