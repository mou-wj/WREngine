#pragma once

#include <optional>
#include <string>

namespace Editor
{
    class Agent;
    class EditorScene;

    void RegisterEngineTools(Agent& agent, EditorScene& scene, const std::optional<std::string>& project);
}
