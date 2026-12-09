#include "OllamaClient.h"

#include <Windows.h>
#include <winhttp.h>
#include <array>
#include <condition_variable>
#include <mutex>

namespace Editor
{
    namespace
    {
        struct HttpHandle
        {
            HINTERNET Value = nullptr;
            ~HttpHandle() { if (Value) WinHttpCloseHandle(Value); }
        };

        struct RequestCompletion
        {
            std::mutex Mutex;
            std::condition_variable_any Changed;
            DWORD Status = 0;
            DWORD Error = 0;
            DWORD Bytes = 0;
            bool bClosed = false;
        };

        void CALLBACK OnHttpStatus(HINTERNET, DWORD_PTR context, DWORD status, void* info, DWORD length)
        {
            if (!context)
            {
                return;
            }
            auto& state = *reinterpret_cast<RequestCompletion*>(context);
            std::lock_guard lock(state.Mutex);
            switch (status)
            {
            case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
                state.bClosed = true;
                break;
            case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
                state.Error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
                break;
            case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
            case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
            case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
                state.Status = status;
                state.Bytes = length;
                break;
            default:
                return;
            }
            state.Changed.notify_all();
        }

        struct HttpRequest
        {
            HINTERNET Value;
            RequestCompletion Completion;
            bool bHasCallback = false;

            explicit HttpRequest(HINTERNET value) : Value(value) {}
            ~HttpRequest()
            {
                if (!Value)
                {
                    return;
                }
                WinHttpCloseHandle(Value);
                if (bHasCallback)
                {
                    std::unique_lock lock(Completion.Mutex);
                    Completion.Changed.wait(lock, [&] { return Completion.bClosed; });
                }
            }

            bool Wait(DWORD expected, std::stop_token stop)
            {
                std::unique_lock lock(Completion.Mutex);
                Completion.Changed.wait(lock, stop, [&] { return Completion.Error || Completion.Status == expected; });
                Completion.Status = 0;
                return !stop.stop_requested() && !Completion.Error;
            }
        };

        std::wstring Widen(std::string_view text)
        {
            const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
            std::wstring result(size > 0 ? size : 0, L'\0');
            if (size > 0)
            {
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), result.data(), size);
            }
            return result;
        }

        std::string TransportError(const char* action, HttpRequest& request, std::stop_token stop)
        {
            if (stop.stop_requested())
            {
                return "Cancelled";
            }
            const auto synchronousError = GetLastError();
            std::lock_guard lock(request.Completion.Mutex);
            const auto error = request.Completion.Error ? request.Completion.Error : synchronousError;
            return std::string(action) + " (WinHTTP " + std::to_string(error) + ")";
        }
    }

    std::string OllamaClient::Request(std::string_view path, const Json* body, bool bStream,
        std::stop_token stop, const Receive& receive) const
    {
        if (stop.stop_requested())
        {
            return "Cancelled";
        }
        auto endpoint = Widen(m_Endpoint);
        URL_COMPONENTS url{};
        url.dwStructSize = sizeof(url);
        url.dwHostNameLength = url.dwUrlPathLength = url.dwExtraInfoLength = url.dwUserNameLength = url.dwPasswordLength = DWORD(-1);
        if (endpoint.empty() || !WinHttpCrackUrl(endpoint.c_str(), 0, 0, &url) || url.dwHostNameLength == 0 ||
            url.dwExtraInfoLength || url.dwUserNameLength || url.dwPasswordLength ||
            (url.nScheme != INTERNET_SCHEME_HTTP && url.nScheme != INTERNET_SCHEME_HTTPS))
        {
            return "Endpoint must be an HTTP or HTTPS address without credentials, query or fragment.";
        }
        std::wstring host(url.lpszHostName, url.dwHostNameLength);
        std::wstring route;
        if (url.dwUrlPathLength)
        {
            route.assign(url.lpszUrlPath, url.dwUrlPathLength);
            while (!route.empty() && route.back() == L'/')
            {
                route.pop_back();
            }
        }
        route += Widen(path);
        const auto payload = body ? body->dump() : std::string{};
        if (payload.size() > 16 * 1024 * 1024)
        {
            return "Request exceeds the conversation size limit. Start a new chat.";
        }
        HttpHandle session{WinHttpOpen(L"RenderingLearn AgentViewer", WINHTTP_ACCESS_TYPE_NO_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC)};
        if (!session.Value)
        {
            return "Could not initialize WinHTTP.";
        }
        WinHttpSetTimeouts(session.Value, 4000, 4000, 10000, 120000);
        HttpHandle connection{WinHttpConnect(session.Value, host.c_str(), url.nPort, 0)};
        if (!connection.Value)
        {
            return "Could not open the Ollama connection.";
        }
        std::array<char, 8192> chunk{};
        HttpRequest request{WinHttpOpenRequest(connection.Value, body ? L"POST" : L"GET", route.c_str(),
            nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, url.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)};
        if (!request.Value)
        {
            return "Could not create the Ollama request.";
        }
        auto context = reinterpret_cast<DWORD_PTR>(&request.Completion);
        DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(request.Value, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)) ||
            !WinHttpSetOption(request.Value, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)) ||
            WinHttpSetStatusCallback(request.Value, OnHttpStatus,
                WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
        {
            return "Could not initialize the HTTP completion callback.";
        }
        request.bHasCallback = true;
        const DWORD size = static_cast<DWORD>(payload.size());
        if (!WinHttpSendRequest(request.Value, body ? L"Content-Type: application/json\r\n" : WINHTTP_NO_ADDITIONAL_HEADERS,
            DWORD(-1), body ? const_cast<char*>(payload.data()) : WINHTTP_NO_REQUEST_DATA, size, size, context) ||
            !request.Wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, stop) ||
            !WinHttpReceiveResponse(request.Value, nullptr) || !request.Wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, stop))
        {
            return TransportError("Ollama connection failed or timed out", request, stop);
        }
        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        if (!WinHttpQueryHeaders(request.Value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            nullptr, &status, &statusSize, nullptr))
        {
            return "Could not read Ollama HTTP status.";
        }
        const bool bSuccess = status >= 200 && status < 300;
        std::string pending;
        std::string error;
        const auto consume = [&](std::string_view line)
        {
            if (!line.empty() && line.back() == '\r')
            {
                line.remove_suffix(1);
            }
            if (line.empty())
            {
                return true;
            }
            auto value = Json::parse(line, nullptr, false);
            if (value.is_discarded() || !value.is_object())
            {
                error = "Invalid Ollama JSON response.";
                return false;
            }
            if (const auto it = value.find("error"); it != value.end() && it->is_string())
            {
                error = it->get<std::string>();
                return false;
            }
            return receive(value);
        };
        while (!stop.stop_requested())
        {
            if (!WinHttpReadData(request.Value, chunk.data(), static_cast<DWORD>(chunk.size()), nullptr) ||
                !request.Wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE, stop))
            {
                return TransportError("Ollama response interrupted or timed out", request, stop);
            }
            if (!request.Completion.Bytes)
            {
                break;
            }
            pending.append(chunk.data(), request.Completion.Bytes);
            if (pending.size() > 8 * 1024 * 1024)
            {
                return "Ollama response exceeded the message size limit.";
            }
            if (bSuccess && bStream)
            {
                size_t start = 0;
                size_t end = 0;
                while ((end = pending.find('\n', start)) != std::string::npos)
                {
                    if (!consume(std::string_view(pending).substr(start, end - start)))
                    {
                        return error;
                    }
                    start = end + 1;
                }
                pending.erase(0, start);
            }
        }
        if (stop.stop_requested())
        {
            return "Cancelled";
        }
        if (!bSuccess)
        {
            const auto reply = Json::parse(pending, nullptr, false);
            const auto details = reply.is_object() && reply.contains("error") && reply["error"].is_string() ?
                reply["error"].get<std::string>() : std::string{};
            return "Ollama HTTP " + std::to_string(status) + (details.empty() ? "" : ": " + details);
        }
        if (!pending.empty())
        {
            consume(pending);
        }
        return error;
    }
}
