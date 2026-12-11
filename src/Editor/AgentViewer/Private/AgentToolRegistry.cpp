#include "AgentToolRegistry.h"

#include <algorithm>
#include <cmath>

namespace Editor
{
    namespace
    {
        using Json = AgentToolRegistry::Json;

        AgentToolRegistry::Step Completed(Json result)
        {
            return [result = std::move(result)](bool bCancel)
            {
                return bCancel ? AgentToolRegistry::Failure("Cancelled", "The tool was not executed.") : result;
            };
        }

        std::string ValidateArguments(const Json& schema, Json& value, const std::string& path)
        {
            const auto type = schema.value("type", "");
            const bool bValid = (type == "object" && value.is_object()) || (type == "array" && value.is_array()) ||
                (type == "number" && value.is_number() && std::isfinite(value.get<double>())) ||
                (type == "integer" && value.is_number_integer()) || (type == "boolean" && value.is_boolean()) ||
                (type == "string" && value.is_string());
            if (!bValid)
            {
                return path + " must be of type " + type + ".";
            }
            if (const auto allowed = schema.find("enum"); allowed != schema.end() && std::ranges::find(*allowed, value) == allowed->end())
            {
                return path + " must be one of " + allowed->dump() + ".";
            }
            if (value.is_number() && (value.get<double>() < schema.value("minimum", value.get<double>()) ||
                value.get<double>() > schema.value("maximum", value.get<double>())))
            {
                return path + " is outside its allowed range.";
            }
            if (value.is_string() && value.get_ref<const std::string&>().size() > schema.value("maxLength", value.get_ref<const std::string&>().size()))
            {
                return path + " exceeds its maximum length.";
            }
            if (value.is_array())
            {
                if (value.size() < schema.value("minItems", size_t{0}) || value.size() > schema.value("maxItems", value.size()))
                {
                    return path + " has an incorrect number of elements.";
                }
                for (size_t i = 0; i < value.size(); ++i)
                {
                    auto error = ValidateArguments(schema.at("items"), value[i], path + "[" + std::to_string(i) + "]");
                    if (!error.empty())
                    {
                        return error;
                    }
                }
            }
            if (value.is_object())
            {
                const auto& properties = schema.at("properties");
                for (const auto& [key, argument] : value.items())
                {
                    if (!properties.contains(key))
                    {
                        return path + "." + key + " is not a supported parameter.";
                    }
                }
                for (const auto& [key, property] : properties.items())
                {
                    if (!value.contains(key) && property.contains("default"))
                    {
                        value[key] = property["default"];
                    }
                }
                if (const auto required = schema.find("required"); required != schema.end())
                {
                    for (const auto& key : *required)
                    {
                        if (!value.contains(key.get_ref<const std::string&>()))
                        {
                            return path + "." + key.get<std::string>() + " is required.";
                        }
                    }
                }
                for (auto& [key, argument] : value.items())
                {
                    auto error = ValidateArguments(properties.at(key), argument, path + "." + key);
                    if (!error.empty())
                    {
                        return error;
                    }
                }
            }
            return {};
        }
    }

    bool AgentToolRegistry::Register(std::string name, std::string description, Json parameters, Execute execute)
    {
        if (!execute)
        {
            return false;
        }
        return RegisterIncremental(std::move(name), std::move(description), std::move(parameters),
            [execute = std::move(execute)](const Json& arguments) -> Step
            {
                return [execute, arguments](bool bCancel)
                {
                    return bCancel ? Failure("Cancelled", "The tool was not executed.") : execute(arguments);
                };
            });
    }

    bool AgentToolRegistry::RegisterIncremental(std::string name, std::string description, Json parameters, Prepare prepare)
    {
        if (name.empty() || !prepare || std::ranges::any_of(m_Tools, [&](const Tool& tool) { return tool.Definition["name"] == name; }))
        {
            return false;
        }
        parameters["additionalProperties"] = false;
        m_Tools.push_back({{{"name", std::move(name)}, {"description", std::move(description)}, {"parameters", std::move(parameters)}}, std::move(prepare)});
        return true;
    }

    AgentToolRegistry::Json AgentToolRegistry::GetDefinitions() const
    {
        auto definitions = Json::array();
        for (const auto& tool : m_Tools)
        {
            definitions.push_back({{"type", "function"}, {"function", tool.Definition}});
        }
        return definitions;
    }

    AgentToolRegistry::Step AgentToolRegistry::Begin(const std::string& name, Json arguments) const
    {
        const auto tool = std::ranges::find_if(m_Tools, [&](const Tool& candidate) { return candidate.Definition["name"] == name; });
        if (tool == m_Tools.end())
        {
            return Completed(Failure("UnknownTool", "No registered tool named " + name + "."));
        }
        try
        {
            auto error = ValidateArguments(tool->Definition["parameters"], arguments, "Arguments");
            if (!error.empty())
            {
                return Completed(Failure("InvalidArguments", std::move(error)));
            }
            return [step = tool->PrepareFunction(arguments)](bool bCancel) -> std::optional<Json>
            {
                try
                {
                    return step(bCancel);
                }
                catch (const std::exception& exception)
                {
                    return Failure("ExecutionFailed", exception.what());
                }
            };
        }
        catch (const std::exception& exception)
        {
            return Completed(Failure("ExecutionFailed", exception.what()));
        }
    }

    AgentToolRegistry::Json AgentToolRegistry::Invoke(const std::string& name, Json arguments) const
    {
        auto step = Begin(name, std::move(arguments));
        while (true)
        {
            if (auto result = step(false))
            {
                return std::move(*result);
            }
        }
    }

    AgentToolRegistry::Json AgentToolRegistry::Success(std::string message, Json data)
    {
        return {{"Success", true}, {"Message", std::move(message)}, {"Data", std::move(data)}};
    }

    AgentToolRegistry::Json AgentToolRegistry::Failure(std::string code, std::string message)
    {
        return {{"Success", false}, {"ErrorCode", std::move(code)}, {"Message", std::move(message)}};
    }
}
