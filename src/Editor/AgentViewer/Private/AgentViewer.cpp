#include "AgentViewer.h"
#include "Agent.h"
#include "imgui.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <ctime>
#include <filesystem>

namespace Editor
{
    namespace
    {
        void RegisterTestTools(AgentToolRegistry& tools)
        {
            using Registry = AgentToolRegistry;
            using Json = Registry::Json;
            const Json number{{"type", "number"}, {"minimum", -1e12}, {"maximum", 1e12}};
            tools.Register("Add", "Add two numbers and return their exact computed sum.",
                {{"type", "object"}, {"properties", {{"A", number}, {"B", number}}}, {"required", {"A", "B"}}},
                [](const Json& args) { return Registry::Success("Sum computed.", {{"Sum", args["A"].get<double>() + args["B"].get<double>()}}); });
            tools.Register("GetCurrentTime", "Get the current time in UTC.",
                {{"type", "object"}, {"properties", Json::object()}},
                [](const Json&)
                {
                    const auto now = std::time(nullptr);
                    std::tm utc{};
                    char buffer[32]{};
                    if (gmtime_s(&utc, &now) != 0 || !std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc))
                    {
                        return Registry::Failure("TimeUnavailable", "Could not obtain system UTC time.");
                    }
                    return Registry::Success("Current UTC time.", {{"Time", buffer}});
                });
        }

        const char* GetToolStateLabel(EAgentToolState state)
        {
            switch (state)
            {
            case EAgentToolState::Pending: return "Pending";
            case EAgentToolState::Executing: return "Executing";
            case EAgentToolState::Success: return "Success";
            case EAgentToolState::Failed: return "Failed";
            case EAgentToolState::Cancelled: return "Cancelled";
            }
            return "";
        }
    }

    class AgentViewerState
    {
    public:
        std::array<char, 512> Endpoint{"http://127.0.0.1:11434"};
        std::array<char, 8192> Prompt{};
        std::array<char, 4096> SystemPrompt{};
        std::array<char, 64> KeepAlive{"5m"};
        ImFont* Font = nullptr;
        size_t LastReplySize = 0;
        bool bFocusInput = false;
    };

    AgentViewer::AgentViewer() : m_Agent(std::make_unique<Agent>()), m_State(std::make_unique<AgentViewerState>())
    {
        RegisterTestTools(m_Agent->GetToolRegistry());
        // Use a system CJK font only inside the Agent tab.
        std::array<wchar_t, MAX_PATH> windows{};
        const auto count = GetWindowsDirectoryW(windows.data(), static_cast<UINT>(windows.size()));
        if (count > 0 && count < windows.size())
        {
            const auto fontPath = std::filesystem::path(windows.data()) / "Fonts" / "msyh.ttc";
            std::error_code error;
            if (std::filesystem::is_regular_file(fontPath, error))
            {
                auto* fonts = ImGui::GetIO().Fonts;
                if (fonts->Fonts.empty())
                {
                    fonts->AddFontDefault();
                }
                m_State->Font = fonts->AddFontFromFileTTF(fontPath.string().c_str(), 16.0f);
            }
        }
    }

    AgentViewer::~AgentViewer() = default;

    void AgentViewer::Tick()
    {
        m_Agent->Tick();
    }

    void AgentViewer::Draw()
    {
        auto& agent = *m_Agent;
        auto& ui = *m_State;
        if (ui.Font)
        {
            ImGui::PushFont(ui.Font, 16.0f);
        }
        if (ImGui::CollapsingHeader("Ollama service", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::BeginDisabled(agent.IsConnected() || agent.IsBusy());
            ImGui::InputText("Endpoint", ui.Endpoint.data(), ui.Endpoint.size());
            ImGui::EndDisabled();
            if (agent.IsConnected())
            {
                if (ImGui::Button("Disconnect"))
                {
                    agent.Disconnect();
                }
            }
            else
            {
                ImGui::BeginDisabled(agent.IsBusy());
                if (ImGui::Button("Connect"))
                {
                    agent.Connect(ui.Endpoint.data());
                }
                ImGui::EndDisabled();
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(agent.GetStatus().c_str());
            ImGui::BeginDisabled(!agent.IsConnected() || agent.IsBusy());
            if (ImGui::Button("Refresh models"))
            {
                agent.RefreshModels();
            }
            ImGui::SameLine();
            if (ImGui::Button("Model status"))
            {
                agent.RefreshStatus();
            }
            if (ImGui::BeginCombo("Model", agent.GetModel().empty() ? "Select a model" : agent.GetModel().c_str()))
            {
                for (const auto& model : agent.GetModels())
                {
                    if (ImGui::Selectable(model.c_str(), model == agent.GetModel()))
                    {
                        agent.SelectModel(model);
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::BeginDisabled(agent.GetModel().empty());
            if (ImGui::Button("Unload model"))
            {
                agent.Unload();
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            if (agent.IsConnected() && !agent.GetModel().empty())
            {
                ImGui::SameLine();
                ImGui::TextUnformatted(agent.IsLoaded() ? "Resident" : "Not resident");
            }
        }

        if (ImGui::CollapsingHeader("Model parameters"))
        {
            if (ImGui::InputTextMultiline("System prompt", ui.SystemPrompt.data(), ui.SystemPrompt.size(), {-1, 55}))
            {
                agent.Settings.SystemPrompt = ui.SystemPrompt.data();
            }
            ImGui::SliderFloat("Temperature", &agent.Settings.Temperature, 0.0f, 2.0f);
            ImGui::SliderInt("Context length", &agent.Settings.ContextLength, 512, 32768, "%d", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderInt("Max output tokens", &agent.Settings.MaxTokens, 16, 8192, "%d", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::InputText("Keep alive", ui.KeepAlive.data(), ui.KeepAlive.size()))
            {
                agent.Settings.KeepAlive = ui.KeepAlive.data();
            }
            if (agent.SupportsThinking())
            {
                ImGui::Checkbox("Thinking", &agent.Settings.bThinking);
            }
        }
        ImGui::BeginDisabled(!agent.SupportsTools() || agent.IsBusy());
        ImGui::Checkbox("Enable tools", &agent.bEnableTools);
        ImGui::EndDisabled();
        if (agent.IsConnected() && !agent.GetModel().empty() && !agent.SupportsTools())
        {
            ImGui::TextDisabled("Model has no native tool support.");
        }
        if (!agent.GetError().empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, {1, 0.48f, 0.42f, 1});
            ImGui::TextWrapped("%s", agent.GetError().c_str());
            ImGui::PopStyleColor();
        }

        const float historyHeight = std::max(72.0f, ImGui::GetContentRegionAvail().y - 105.0f);
        if (ImGui::BeginChild("##Agent messages", {0, historyHeight}, ImGuiChildFlags_Borders))
        {
            const bool bAtBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2;
            const auto& messages = agent.GetMessages();
            for (size_t i = 0; i < messages.size(); ++i)
            {
                const auto& message = messages[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::SeparatorText(message.bUser ? "You" : "Assistant");
                if (!message.Thinking.empty() && ImGui::TreeNode("Thinking"))
                {
                    ImGui::TextWrapped("%s", message.Thinking.c_str());
                    ImGui::TreePop();
                }
                ImGui::TextWrapped("%s", message.Content.c_str());
                if (!message.Content.empty() && ImGui::SmallButton("Copy"))
                {
                    ImGui::SetClipboardText(message.Content.c_str());
                }
                for (size_t j = 0; j < message.ToolCalls.size(); ++j)
                {
                    const auto& call = message.ToolCalls[j];
                    const auto label = call.Name + " | " + GetToolStateLabel(call.State);
                    ImGui::PushID(static_cast<int>(j));
                    if (ImGui::TreeNode("##tool", "%s", label.c_str()))
                    {
                        ImGui::TextWrapped("Arguments: %s", call.Arguments.dump().c_str());
                        if (!call.Result.is_null())
                        {
                            ImGui::TextWrapped("Result: %s", call.Result.dump().c_str());
                        }
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
            const size_t size = messages.empty() ? 0 : messages.size() + messages.back().Content.size() + messages.back().Thinking.size();
            if (bAtBottom && size != ui.LastReplySize)
            {
                ImGui::SetScrollHereY(1.0f);
            }
            ui.LastReplySize = size;
        }
        ImGui::EndChild();

        if (ui.bFocusInput)
        {
            ImGui::SetKeyboardFocusHere();
            ui.bFocusInput = false;
        }
        const bool bEntered = ImGui::InputTextMultiline("##Agent prompt", ui.Prompt.data(), ui.Prompt.size(), {-1, 53},
            ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CtrlEnterForNewLine);
        ImGui::BeginDisabled(!agent.IsConnected() || agent.IsBusy() || agent.GetModel().empty());
        const bool bSend = ImGui::Button("Send");
        ImGui::EndDisabled();
        if ((bEntered || bSend) && agent.Send(ui.Prompt.data()))
        {
            ui.Prompt[0] = '\0';
            ui.bFocusInput = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!agent.IsBusy());
        if (ImGui::Button("Stop"))
        {
            agent.Stop();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("New chat"))
        {
            agent.Clear();
            ui.Prompt[0] = '\0';
            ui.bFocusInput = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear chat"))
        {
            agent.Clear();
        }
        if (ui.Font)
        {
            ImGui::PopFont();
        }
    }
}
