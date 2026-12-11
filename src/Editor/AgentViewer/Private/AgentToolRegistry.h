#pragma once

#include <nlohmann/json.hpp>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace Editor
{
    class AgentToolRegistry
    {
    public:
        using Json = nlohmann::json;
        using Execute = std::function<Json(const Json&)>;
        // An empty result keeps the tool active for the next Editor tick. Cancellation returns its final result.
        using Step = std::function<std::optional<Json>(bool bCancel)>;
        using Prepare = std::function<Step(const Json&)>;

        bool Register(std::string name, std::string description, Json parameters, Execute execute);
        bool RegisterIncremental(std::string name, std::string description, Json parameters, Prepare prepare);
        Json GetDefinitions() const;
        Step Begin(const std::string& name, Json arguments) const;
        Json Invoke(const std::string& name, Json arguments) const;
        static Json Success(std::string message, Json data = Json::object());
        static Json Failure(std::string code, std::string message);

    private:
        struct Tool
        {
            Json Definition;
            Prepare PrepareFunction;
        };

        std::vector<Tool> m_Tools;
    };
}
