#pragma once
#include "DelegateHandle.h"
#include <algorithm>
#include <functional>
#include <utility>
#include <vector>

namespace Engine
{
    // Single control thread. Unbind raw objects and lambdas capturing this before destruction.
    template<typename... Args>
    class MulticastDelegate
    {
    public:
        using Callback = std::function<void(Args...)>;
        MulticastDelegate() = default;
        MulticastDelegate(const MulticastDelegate&) = delete;
        MulticastDelegate& operator=(const MulticastDelegate&) = delete;

        DelegateHandle Add(Callback callback)
        {
            if (!callback)
            {
                return {};
            }
            auto& slot = m_Listeners.emplace_back(std::make_shared<Callback>(std::move(callback)));
            ++m_Count;
            return DelegateHandle(slot);
        }

        template<typename T>
        DelegateHandle AddRaw(T* object, void (T::*method)(Args...))
        {
            if (!object || !method)
            {
                return {};
            }
            return Add([object, method](Args... args) { (object->*method)(args...); });
        }

        template<typename Callable>
        DelegateHandle AddLambda(Callable&& callback)
        {
            return Add(std::forward<Callable>(callback));
        }

        bool Remove(DelegateHandle handle)
        {
            auto target = handle.m_Slot.lock();
            if (!target)
            {
                return false;
            }
            auto it = std::find(m_Listeners.begin(), m_Listeners.end(), target);
            if (it == m_Listeners.end())
            {
                return false;
            }
            --m_Count;
            if (m_Depth)
            {
                it->reset();
            }
            else
            {
                m_Listeners.erase(it);
            }
            return true;
        }

        void Clear()
        {
            m_Count = 0;
            if (m_Depth)
            {
                for (auto& slot : m_Listeners)
                {
                    slot.reset();
                }
            }
            else
            {
                m_Listeners.clear();
            }
        }

        bool IsBound() const { return m_Count != 0; }
        size_t GetListenerCount() const { return m_Count; }

        void Broadcast(Args... args)
        {
            if (!IsBound())
            {
                return;
            }
            // Each nested broadcast sees its own initial prefix. Never retain a vector
            // reference across a call, and keep only the executing callback alive.
            ++m_Depth;
            struct BroadcastScope
            {
                MulticastDelegate& Source;
                ~BroadcastScope()
                {
                    if (--Source.m_Depth == 0 && Source.m_Count != Source.m_Listeners.size())
                    {
                        std::erase(Source.m_Listeners, nullptr);
                    }
                }
            } scope{*this};

            const size_t end = m_Listeners.size();
            for (size_t index = 0; index < end; ++index)
            {
                if (auto callback = m_Listeners[index])
                {
                    (*callback)(args...);
                }
            }
        }

    private:
        std::vector<std::shared_ptr<Callback>> m_Listeners;
        size_t m_Count = 0;
        size_t m_Depth = 0;
    };

    // Subscribers may only manage their own handles. Publication belongs to Owner.
    template<typename Owner, typename... Args>
    class Event final : private MulticastDelegate<Args...>
    {
        friend Owner;
        using Base = MulticastDelegate<Args...>;
    public:
        using Base::Add;
        using Base::AddRaw;
        using Base::AddLambda;
        using Base::Remove;
        using Base::IsBound;
        using Base::GetListenerCount;
    };
}
