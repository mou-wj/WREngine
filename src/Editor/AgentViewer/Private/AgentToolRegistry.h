#pragma once

#include <nlohmann/json.hpp>
#include <functional>
#include <string>
#include <vector>

namespace Editor
{
    class AgentToolRegistry
    {
    public:
        using Json = nlohmann::json;
        using Execute = std::function<Json(const Json&)>;

        bool Register(std::string name, std::string description, Json parameters, Execute execute);
        Json GetDefinitions() const;
        Json Invoke(const std::string& name, Json arguments) const;
        static Json Success(std::string message, Json data = Json::object());
        static Json Failure(std::string code, std::string message);

    private:
        struct Tool
        {
            Json Definition;
            Execute ExecuteFunction;
        };

        std::vector<Tool> m_Tools;
    };
}
