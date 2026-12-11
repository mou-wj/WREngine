#pragma once

#include "OllamaClient.h"
#include "AgentToolRegistry.h"
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace Editor
{
    enum class EAgentToolState { Pending, Executing, Success, Failed, Cancelled };

    struct AgentToolCall
    {
        std::string Name;
        OllamaClient::Json Arguments;
        OllamaClient::Json Result;
        EAgentToolState State = EAgentToolState::Pending;
    };

    struct AgentMessage
    {
        std::string Content;
        std::string Thinking;
        bool bUser = false;
        std::vector<AgentToolCall> ToolCalls;
    };

    struct AgentSettings
    {
        std::string SystemPrompt;
        std::string KeepAlive = "5m";
        float Temperature = 0.3f;
        int ContextLength = 4096;
        int MaxTokens = 512;
        bool bThinking = false;
    };

    class Agent
    {
    public:
        ~Agent();
        void Tick();
        void Connect(std::string endpoint);
        void Disconnect();
        void RefreshModels();
        void SelectModel(std::string model);
        void RefreshStatus();
        void Unload();
        bool Send(std::string text);
        void Stop();
        void Clear();
        void ResetContext();
        AgentToolRegistry& GetToolRegistry() { return m_ToolRegistry; }
        bool SupportsTools() const { return m_bToolsSupported; }

        const std::vector<std::string>& GetModels() const { return m_Models; }
        const std::string& GetModel() const { return m_Model; }
        const std::vector<AgentMessage>& GetMessages() const { return m_Messages; }
        const std::string& GetStatus() const { return m_Status; }
        const std::string& GetError() const { return m_Error; }
        bool IsBusy() const { return m_Action != EAction::None; }
        bool IsConnected() const { return m_bConnected; }
        bool IsLoaded() const { return m_bLoaded; }
        bool SupportsThinking() const { return m_bThinkingSupported; }
        AgentSettings Settings;
        std::string ToolInstructions;
        bool bEnableTools = false;

    private:
        enum class EAction { None, Connect, Refresh, Status, Unload, Chat, Tools };
        enum class EEvent { Models, ModelInfo, Running, ChatDelta, Complete };

        struct Event
        {
            EEvent Type;
            OllamaClient::Json Data;
            std::string Text;
        };

        using Work = std::function<std::string(const OllamaClient&, std::stop_token)>;
        void Launch(EAction action, std::string status, Work work);
        void Post(Event event);
        void RequestModels(EAction action);
        std::string QueryStatus(const OllamaClient& client, std::stop_token stop, const std::string& model, bool* loaded = nullptr);
        void Apply(const Event& event);
        void RequestChat();
        void ReadToolCalls(const OllamaClient::Json& message);
        void CompleteChatRound();
        void TickTools();
        void FinishChat(bool bCommit);

        std::string m_Endpoint;
        std::string m_Status = "Disconnected";
        std::string m_Error;
        std::string m_Model;
        std::string m_TurnSystemPrompt;
        std::vector<std::string> m_Models;
        std::vector<AgentMessage> m_Messages;
        AgentToolRegistry m_ToolRegistry;
        OllamaClient::Json m_History = OllamaClient::Json::array();
        OllamaClient::Json m_Turn = OllamaClient::Json::array();
        OllamaClient::Json m_ChatOptions;
        OllamaClient::Json m_RoundCalls = OllamaClient::Json::array();
        AgentToolRegistry::Step m_ActiveTool;
        size_t m_NextTool = 0;
        size_t m_ToolCount = 0;
        size_t m_ToolRounds = 0;
        bool m_bHasToolResult = false;
        EAction m_Action = EAction::None;
        bool m_bConnected = false;
        bool m_bLoaded = false;
        bool m_bThinkingSupported = false;
        bool m_bToolsSupported = false;
        bool m_bRefreshStatus = false;
        bool m_bCancelled = false;
        std::mutex m_Mutex;
        std::deque<Event> m_Events;
        std::jthread m_Worker;
    };
}
