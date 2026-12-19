#pragma once
#include <memory>

namespace Engine
{
    class DelegateHandle
    {
    public:
        DelegateHandle() = default;
        bool IsValid() const { return !m_Slot.expired(); }
        void Reset() { m_Slot.reset(); }

        bool operator==(const DelegateHandle& other) const
        {
            return !m_Slot.owner_before(other.m_Slot) && !other.m_Slot.owner_before(m_Slot);
        }
        bool operator!=(const DelegateHandle& other) const { return !(*this == other); }

    private:
        template<typename...> friend class MulticastDelegate;
        explicit DelegateHandle(const std::shared_ptr<void>& slot) : m_Slot(slot) {}
        std::weak_ptr<void> m_Slot;
    };
}
