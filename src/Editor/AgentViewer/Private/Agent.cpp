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
        auto messages = Json::array();
        if (!Settings.SystemPrompt.empty())
        {
            messages.push_back({{"role", "system"}, {"content", Settings.SystemPrompt}});
        }
        for (const auto& message : m_Messages)
        {
            if (message.bComplete)
            {
                messages.push_back({{"role", message.bUser ? "user" : "assistant"}, {"content", message.Content}});
            }
        }
        messages.push_back({{"role", "user"}, {"content", text}});
        Json body{{"model", m_Model}, {"messages", std::move(messages)}, {"stream", true}, {"keep_alive", Settings.KeepAlive},
            {"options", {{"temperature", Settings.Temperature}, {"num_ctx", Settings.ContextLength}, {"num_predict", Settings.MaxTokens}}}};
        if (m_bThinkingSupported)
        {
            body["think"] = Settings.bThinking;
        }
        m_Messages.push_back({std::move(text), {}, true, false});
        m_Messages.emplace_back();
        Launch(EAction::Chat, "Generating...", [this, body = std::move(body)](const OllamaClient& client, std::stop_token stop)
        {
            bool bDone = false;
            auto error = client.Request("/api/chat", &body, true, stop, [&](const Json& response)
            {
                if (const auto it = response.find("message"); it != response.end() && it->is_object())
                {
                    Post({EEvent::ChatDelta, *it, {}});
                }
                bDone = response.contains("done") && response["done"] == true;
                return !bDone;
            });
            return error.empty() && !bDone ? std::string("Response ended before Ollama sent its completion message.") : error;
        });
        return true;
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
        Stop();
        m_Messages.clear();
        m_Error.clear();
    }

    void Agent::Apply(const Event& event)
    {
        if (event.Type == EEvent::Complete)
        {
            if (!m_bCancelled)
            {
                m_Error = event.Text;
                if (m_Action == EAction::Connect)
                {
                    m_bConnected = m_Error.empty();
                }
                if (m_Action == EAction::Chat)
                {
                    if (m_Error.empty() && m_Messages.size() >= 2)
                    {
                        m_Messages[m_Messages.size() - 2].bComplete = true;
                        m_Messages.back().bComplete = true;
                    }
                    m_bRefreshStatus = m_Error.empty();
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
                m_bLoaded = m_bThinkingSupported = false;
            }
            m_bRefreshStatus = !m_Model.empty();
            break;
        case EEvent::ModelInfo:
            if (const auto it = event.Data.find("capabilities"); it != event.Data.end() && it->is_array())
            {
                m_bThinkingSupported = std::ranges::find(*it, "thinking") != it->end();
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
            }
            break;
        default:
            break;
        }
    }

    void Agent::Tick()
    {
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
