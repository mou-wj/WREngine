#include "Agent.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <utility>

namespace Editor
{
    namespace
    {
        using Json = OllamaClient::Json;
        constexpr size_t MaxToolRounds = 6;
        constexpr size_t MaxToolCalls = 16;

        std::string GetText(const Json& value, const char* key)
        {
            const auto it = value.find(key);
            return it != value.end() && it->is_string() ? it->get<std::string>() : std::string{};
        }
    }

    Agent::~Agent()
    {
        m_Worker.request_stop();
    }

    void Agent::Launch(EAction action, std::string status, Work work)
    {
        m_Action = action;
        m_Status = std::move(status);
        m_Error.clear();
        m_bCancelled = false;
        m_Worker = std::jthread([this, client = OllamaClient(m_Endpoint), work = std::move(work)](std::stop_token stop)
        {
            std::string error;
            try
            {
                error = work(client, stop);
            }
            catch (const std::exception& exception)
            {
                error = exception.what();
            }
            Post({EEvent::Complete, {}, std::move(error)});
        });
    }

    void Agent::Post(Event event)
    {
        std::lock_guard lock(m_Mutex);
        m_Events.push_back(std::move(event));
    }

    void Agent::Connect(std::string endpoint)
    {
        if (!IsBusy())
        {
            m_Endpoint = std::move(endpoint);
            RequestModels(EAction::Connect);
        }
    }

    void Agent::Disconnect()
    {
        Stop();
        m_bConnected = false;
        m_bLoaded = false;
        m_bThinkingSupported = false;
        m_bToolsSupported = false;
        m_Models.clear();
        m_Model.clear();
        m_Error.clear();
        m_Status = "Disconnected";
    }

    void Agent::RequestModels(EAction action)
    {
        Launch(action, action == EAction::Connect ? "Connecting..." : "Refreshing model list...",
            [this](const OllamaClient& client, std::stop_token stop)
        {
            bool bReceived = false;
            auto error = client.Request("/api/tags", nullptr, false, stop, [&](const Json& response)
            {
                if (const auto it = response.find("models"); it != response.end() && it->is_array())
                {
                    Post({EEvent::Models, *it, {}});
                    bReceived = true;
                }
                return true;
            });
            return error.empty() && !bReceived ? std::string("Missing model list in Ollama response.") : error;
        });
    }

    void Agent::RefreshModels()
    {
        if (m_bConnected && !IsBusy())
        {
            RequestModels(EAction::Refresh);
        }
    }

    void Agent::SelectModel(std::string model)
    {
        if (!IsBusy() && model != m_Model && std::ranges::find(m_Models, model) != m_Models.end())
        {
            m_Model = std::move(model);
            m_bLoaded = false;
            m_bThinkingSupported = false;
            m_bToolsSupported = false;
            RefreshStatus();
        }
    }

    std::string Agent::QueryStatus(const OllamaClient& client, std::stop_token stop, const std::string& model, bool* loaded)
    {
        bool bReceived = false;
        auto error = client.Request("/api/ps", nullptr, false, stop, [&](const Json& response)
        {
            const auto it = response.find("models");
            if (it != response.end() && it->is_array())
            {
                const bool bLoaded = std::ranges::any_of(*it, [&](const auto& item)
                {
                    return GetText(item, "name") == model || GetText(item, "model") == model;
                });
                if (loaded)
                {
                    *loaded = bLoaded;
                }
                bReceived = true;
                Post({EEvent::Running, bLoaded, {}});
            }
            return true;
        });
        return error.empty() && !bReceived ? std::string("Missing running model list in Ollama response.") : error;
    }

    void Agent::RefreshStatus()
    {
        if (!m_bConnected || IsBusy() || m_Model.empty())
        {
            return;
        }
        Launch(EAction::Status, "Reading model status...", [this, model = m_Model](const OllamaClient& client, std::stop_token stop)
        {
            const Json body{{"model", model}, {"name", model}};
            auto error = client.Request("/api/show", &body, false, stop, [&](const Json& response)
            {
                Post({EEvent::ModelInfo, response, {}});
                return true;
            });
            return error.empty() ? QueryStatus(client, stop, model) : error;
        });
    }

    void Agent::Unload()
    {
        if (!m_bConnected || IsBusy() || m_Model.empty())
        {
            return;
        }
        Launch(EAction::Unload, "Unloading model...", [this, model = m_Model](const OllamaClient& client, std::stop_token stop) -> std::string
        {
            const Json body{{"model", model}, {"keep_alive", 0}, {"stream", false}};
            auto error = client.Request("/api/generate", &body, false, stop, [](const Json&) { return true; });
            if (!error.empty())
            {
                return error;
            }
            std::mutex mutex;
            std::condition_variable_any changed;
            std::unique_lock lock(mutex);
            // Older servers can acknowledge the request before removing the runner from /api/ps.
            for (int attempt = 0; attempt < 20 && !stop.stop_requested(); ++attempt)
            {
                bool bLoaded = false;
                error = QueryStatus(client, stop, model, &bLoaded);
                if (!error.empty() || !bLoaded)
                {
                    return error;
                }
                changed.wait_for(lock, stop, std::chrono::milliseconds(200), [] { return false; });
            }
            return stop.stop_requested() ? "Cancelled" : "Ollama did not release the model within the status check window.";
        });
    }

    bool Agent::Send(std::string text)
    {
        if (!m_bConnected || IsBusy() || m_Model.empty() || text.find_first_not_of(" \t\r\n") == std::string::npos)
        {
            return false;
        }
        m_Turn = Json::array({{{"role", "user"}, {"content", text}}});
        m_ToolCount = m_ToolRounds = 0;
        m_bHasToolResult = false;
        m_TurnSystemPrompt = Settings.SystemPrompt;
        m_ChatOptions = Json{{"model", m_Model}, {"stream", true}, {"keep_alive", Settings.KeepAlive},
            {"options", {{"temperature", Settings.Temperature}, {"num_ctx", Settings.ContextLength}, {"num_predict", Settings.MaxTokens}}}};
        if (m_bThinkingSupported)
        {
            m_ChatOptions["think"] = Settings.bThinking;
        }
        if (bEnableTools && SupportsTools())
        {
            m_ChatOptions["tools"] = m_ToolRegistry.GetDefinitions();
            if (!ToolInstructions.empty())
            {
                m_TurnSystemPrompt = ToolInstructions + (m_TurnSystemPrompt.empty() ? "" : "\n\n" + m_TurnSystemPrompt);
            }
        }
        m_Messages.push_back({std::move(text), {}, true, {}});
        RequestChat();
        return true;
    }

    void Agent::RequestChat()
    {
        auto messages = Json::array();
        if (!m_TurnSystemPrompt.empty())
        {
            messages.push_back({{"role", "system"}, {"content", m_TurnSystemPrompt}});
        }
        for (const auto& message : m_History)
        {
            messages.push_back(message);
        }
        for (const auto& message : m_Turn)
        {
            messages.push_back(message);
        }
        auto body = m_ChatOptions;
        body["messages"] = std::move(messages);
        m_RoundCalls.clear();
        m_Messages.emplace_back();
        Launch(EAction::Chat, "Generating...", [this, body = std::move(body)](const OllamaClient& client, std::stop_token stop)
        {
            bool bDone = false;
            bool bTruncated = false;
            bool bHasCalls = false;
            auto error = client.Request("/api/chat", &body, true, stop, [&](const Json& response)
            {
                if (const auto it = response.find("message"); it != response.end() && it->is_object())
                {
                    Post({EEvent::ChatDelta, *it, {}});
                    bHasCalls |= it->contains("tool_calls") && !(*it)["tool_calls"].empty();
                }
                bDone = response.contains("done") && response["done"] == true;
                bTruncated = bDone && GetText(response, "done_reason") == "length";
                return !bDone;
            });
            if (error.empty() && (!bDone || (bTruncated && bHasCalls)))
            {
                return std::string("Ollama did not finish this response. No pending tools were executed.");
            }
            return error;
        });
    }

    void Agent::ReadToolCalls(const Json& message)
    {
        const auto calls = message.find("tool_calls");
        if (!m_ChatOptions.contains("tools") || calls == message.end() || !calls->is_array())
        {
            return;
        }
        const size_t previousCount = m_RoundCalls.size();
        for (const auto& call : *calls)
        {
            const auto function = call.find("function");
            if (function == call.end() || !function->is_object() || m_RoundCalls.size() > MaxToolCalls)
            {
                continue;
            }
            const auto id = GetText(call, "id");
            const auto index = function->find("index");
            const bool bIndexed = index != function->end() && index->is_number_integer();
            const auto end = !id.empty() || bIndexed ? m_RoundCalls.end() : m_RoundCalls.begin() + previousCount;
            const auto duplicate = std::find_if(m_RoundCalls.begin(), end, [&](const Json& existing)
            {
                if (!id.empty())
                {
                    return GetText(existing, "id") == id;
                }
                if (bIndexed)
                {
                    const auto previousIndex = existing["function"].find("index");
                    return previousIndex != existing["function"].end() && *previousIndex == *index;
                }
                // Older Ollama omits index zero. Equal calls in one response list still have separate ordinals.
                return existing == call;
            });
            if (duplicate == end)
            {
                m_RoundCalls.push_back(call);
            }
        }
    }

    void Agent::CompleteChatRound()
    {
        auto& message = m_Messages.back();
        Json reply{{"role", "assistant"}, {"content", message.Content}};
        if (!message.Thinking.empty())
        {
            reply["thinking"] = message.Thinking;
        }
        if (m_RoundCalls.empty())
        {
            m_Turn.push_back(std::move(reply));
            m_bRefreshStatus = true;
            FinishChat(true);
            return;
        }
        if (++m_ToolRounds > MaxToolRounds || m_RoundCalls.size() > MaxToolCalls - m_ToolCount)
        {
            m_Error = "This request exceeded the tool round or call limit.";
            FinishChat(m_bHasToolResult);
            return;
        }

        reply["tool_calls"] = m_RoundCalls;
        m_Turn.push_back(std::move(reply));
        for (const auto& call : m_RoundCalls)
        {
            const auto& function = call["function"];
            const auto arguments = function.find("arguments");
            message.ToolCalls.push_back({GetText(function, "name"), arguments == function.end() ? Json{} : *arguments, {}});
        }
        m_ToolCount += message.ToolCalls.size();
        m_NextTool = 0;
        m_Status = "Running tools...";
        m_Action = EAction::Tools;
    }

    void Agent::TickTools()
    {
        auto& calls = m_Messages.back().ToolCalls;
        if (m_bCancelled || !bEnableTools)
        {
            const bool bCommit = m_bHasToolResult || (m_ActiveTool && !m_Turn.empty());
            for (; m_NextTool < calls.size(); ++m_NextTool)
            {
                auto& call = calls[m_NextTool];
                call.State = EAgentToolState::Cancelled;
                const auto result = m_ActiveTool ? m_ActiveTool(true) : std::nullopt;
                call.Result = result.value_or(AgentToolRegistry::Failure("Cancelled", "The tool was not executed."));
                m_ActiveTool = {};
                m_Turn.push_back({{"role", "tool"}, {"tool_name", call.Name},
                    {"content", call.Result.dump(-1, ' ', false, Json::error_handler_t::replace)}});
            }
            FinishChat(bCommit);
            return;
        }
        if (m_NextTool == calls.size())
        {
            RequestChat();
            return;
        }
        auto& call = calls[m_NextTool];
        if (call.State == EAgentToolState::Pending)
        {
            call.State = EAgentToolState::Executing;
            m_ActiveTool = m_ToolRegistry.Begin(call.Name, call.Arguments);
            return;
        }
        auto result = m_ActiveTool(false);
        if (!result)
        {
            return;
        }
        m_ActiveTool = {};
        call.Result = std::move(*result);
        call.State = call.Result.value("Success", false) ? EAgentToolState::Success : EAgentToolState::Failed;
        m_Turn.push_back({{"role", "tool"}, {"tool_name", call.Name}, {"content", call.Result.dump(-1, ' ', false, Json::error_handler_t::replace)}});
        m_bHasToolResult = true;
        ++m_NextTool;
    }

    void Agent::FinishChat(bool bCommit)
    {
        if (bCommit)
        {
            for (auto& message : m_Turn)
            {
                m_History.push_back(std::move(message));
            }
        }
        m_Turn.clear();
        m_ChatOptions.clear();
        m_ActiveTool = {};
        m_Action = EAction::None;
        m_Status = !m_bConnected ? "Disconnected" : m_bCancelled ? "Stopped" : "Ready";
    }

    void Agent::Stop()
    {
        if (IsBusy())
        {
            m_bCancelled = true;
            m_Status = "Stopping...";
            m_Worker.request_stop();
        }
    }

    void Agent::Clear()
    {
        if (m_Action == EAction::Tools)
        {
            m_bCancelled = true;
            FinishChat(false);
        }
        ResetContext();
        m_Messages.clear();
        m_Error.clear();
    }

    void Agent::ResetContext()
    {
        Stop();
        m_History.clear();
        m_Turn.clear();
        m_bHasToolResult = false;
    }

    void Agent::Apply(const Event& event)
    {
        if (event.Type == EEvent::Complete)
        {
            if (m_Action == EAction::Chat)
            {
                if (!m_bCancelled)
                {
                    m_Error = event.Text;
                    if (m_Error.empty())
                    {
                        CompleteChatRound();
                        return;
                    }
                }
                FinishChat(m_bHasToolResult);
                return;
            }
            if (!m_bCancelled)
            {
                m_Error = event.Text;
                if (m_Action == EAction::Connect)
                {
                    m_bConnected = m_Error.empty();
                }
            }
            m_Status = !m_bConnected ? "Disconnected" : m_bCancelled ? "Stopped" : "Ready";
            m_Action = EAction::None;
            return;
        }
        if (m_bCancelled)
        {
            return;
        }
        switch (event.Type)
        {
        case EEvent::Models:
            m_Models.clear();
            for (const auto& item : event.Data)
            {
                auto name = GetText(item, "name");
                if (!name.empty())
                {
                    m_Models.push_back(std::move(name));
                }
            }
            if (std::ranges::find(m_Models, m_Model) == m_Models.end())
            {
                m_Model = m_Models.empty() ? std::string{} : m_Models.front();
                m_bLoaded = m_bThinkingSupported = m_bToolsSupported = false;
            }
            m_bRefreshStatus = !m_Model.empty();
            break;
        case EEvent::ModelInfo:
            if (const auto it = event.Data.find("capabilities"); it != event.Data.end() && it->is_array())
            {
                m_bThinkingSupported = std::ranges::find(*it, "thinking") != it->end();
                m_bToolsSupported = std::ranges::find(*it, "tools") != it->end();
            }
            break;
        case EEvent::Running:
            m_bLoaded = event.Data == true;
            break;
        case EEvent::ChatDelta:
            if (!m_Messages.empty())
            {
                m_Messages.back().Content += GetText(event.Data, "content");
                m_Messages.back().Thinking += GetText(event.Data, "thinking");
                ReadToolCalls(event.Data);
            }
            break;
        default:
            break;
        }
    }

    void Agent::Tick()
    {
        if (m_Action == EAction::Tools)
        {
            TickTools();
        }
        std::deque<Event> events;
        {
            std::lock_guard lock(m_Mutex);
            events.swap(m_Events);
        }
        for (const auto& event : events)
        {
            Apply(event);
        }
        if (!IsBusy() && std::exchange(m_bRefreshStatus, false))
        {
            RefreshStatus();
        }
    }
}
