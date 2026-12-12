#include "RenderThread.h"
#include "Log.h"
#include "ThreadInfo.h"
#include <future>
#include <memory>
#include <stdexcept>

namespace RenderCore
{
    namespace
    {
        thread_local const RenderThread* CurrentWorker = nullptr;
        RenderThread Instance;
    }

    RenderThread::RenderThread() = default;

    RenderThread::~RenderThread()
    {
        Stop();
    }

    void RenderThread::Start()
    {
        if (CurrentWorker == this)
        {
            return;
        }
        std::lock_guard lifecycleLock(m_LifecycleMutex);
        std::lock_guard queueLock(m_QueueMutex);
        if (m_State == State::Running)
        {
            return;
        }
        m_WorkerThread = std::thread(&RenderThread::ThreadFunc, this);
        m_State = State::Running;
    }

    void RenderThread::Stop()
    {
        if (CurrentWorker == this)
        {
            throw std::logic_error("The render worker cannot stop itself");
        }

        std::lock_guard lifecycleLock(m_LifecycleMutex);
        {
            std::lock_guard queueLock(m_QueueMutex);
            if (m_State == State::NotStarted || m_State == State::Stopped)
            {
                return;
            }
            m_State = State::Stopping;
        }
        m_QueueCV.notify_one();
        if (m_WorkerThread.joinable())
        {
            m_WorkerThread.join();
        }
        m_State = State::Stopped;
    }

    void RenderThread::EnqueueCommand(const RenderCommand& cmd)
    {
        {
            std::lock_guard lock(m_QueueMutex);
            if (m_State != State::Running)
            {
                throw std::logic_error("The render worker is not accepting commands");
            }
            m_CommandQueue.push(cmd);
        }
        m_QueueCV.notify_one();
    }

    void RenderThread::ExecuteSync(const RenderCommand& cmd)
    {
        // Standalone RHI tools use the global synchronous interface without starting Engine.
        if (CurrentWorker == this || (this == &Instance && m_State == State::NotStarted))
        {
            cmd.Execute();
            return;
        }

        auto task = std::make_shared<std::packaged_task<void()>>(cmd.Execute);
        auto done = task->get_future();
        EnqueueCommand({cmd.Name, [task] { (*task)(); }});
        done.get();
    }

    void RenderThread::ThreadFunc()
    {
        CurrentWorker = this;
        if (this == &Instance)
        {
            Core::InitRenderThreadId();
        }

        while (true)
        {
            RenderCommand cmd("", nullptr);
            {
                std::unique_lock lock(m_QueueMutex);
                m_QueueCV.wait(lock, [this] { return !m_CommandQueue.empty() || m_State != State::Running; });
                if (m_CommandQueue.empty())
                {
                    break;
                }
                cmd = std::move(m_CommandQueue.front());
                m_CommandQueue.pop();
            }

            try
            {
                cmd.Execute();
            }
            catch (const std::exception& error)
            {
                LOG_ERROR("[RenderThread] %s failed: %s", cmd.Name.c_str(), error.what());
            }
            catch (...)
            {
                LOG_ERROR("[RenderThread] %s failed with an unknown exception", cmd.Name.c_str());
            }
        }
    }

    bool StartRenderThread()
    {
        Instance.Start();
        return true;
    }

    bool StopRenderThread()
    {
        Instance.Stop();
        return true;
    }

    void EnqueueRenderCommand(const RenderCommand& cmd)
    {
        Instance.EnqueueCommand(cmd);
    }

    void EnqueueRenderCommand(const std::string& cmdName, const std::function<void()>& cmdFunc)
    {
        EnqueueRenderCommand({cmdName, cmdFunc});
    }

    void EnqueueRHICommand(const std::string&, const std::function<void()>&)
    {
        throw std::logic_error("The RHI thread is disabled");
    }

    void ExecuteSync(const RenderCommand& cmd)
    {
        Instance.ExecuteSync(cmd);
    }

    void ExecuteSync(const std::string& cmdName, const std::function<void()>& cmdFunc)
    {
        ExecuteSync({cmdName, cmdFunc});
    }

}
