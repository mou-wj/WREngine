#pragma once

#include <nlohmann/json.hpp>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

namespace Editor
{
    class OllamaClient
    {
    public:
        using Json = nlohmann::json;
        using Receive = std::function<bool(const Json&)>;

        explicit OllamaClient(std::string endpoint) : m_Endpoint(std::move(endpoint)) {}
        std::string Request(std::string_view path, const Json* body, bool bStream, std::stop_token stop, const Receive& receive) const;

    private:
        std::string m_Endpoint;
    };
}
