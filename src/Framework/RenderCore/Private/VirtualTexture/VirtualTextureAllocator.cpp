#include "VirtualTexture/VirtualTextureAllocator.h"
#include <atomic>
#include <bit>
#include <algorithm>

namespace RenderCore
{
    bool VirtualTextureAllocator::Initialize(const VirtualTextureDesc& desc)
    {
        Reset();
        if (!desc.TileSize || !desc.MaxVirtualPages || !desc.MaxAllocations ||
            desc.MaxVirtualPages > UINT32_MAX / 8 || desc.MaxAllocations > UINT32_MAX / 32)
        {
            return false;
        }

        static std::atomic<uint64_t> nextOwner{1};
        m_Owner = nextOwner.fetch_add(1, std::memory_order_relaxed);
        m_TileSize = desc.TileSize;
        m_Available = m_Capacity = desc.MaxVirtualPages;
        m_FreeRanges.emplace(0, m_Capacity);
        m_Slots.resize(desc.MaxAllocations);
        for (uint32_t i = desc.MaxAllocations; i > 0; --i)
        {
            m_FreeIndices.push_back(i - 1);
        }
        return true;
    }

    void VirtualTextureAllocator::Reset()
    {
        m_Owner = m_Capacity = m_Available = m_TileSize = 0;
        m_FreeRanges.clear();
        m_Slots.clear();
        m_FreeIndices.clear();
    }

    VirtualTextureHandle VirtualTextureAllocator::Allocate(const VirtualTextureAllocationDesc& desc)
    {
        if (!desc.Width || !desc.Height || m_FreeIndices.empty())
        {
            return {};
        }
        const uint32_t levels = std::bit_width(std::max(desc.Width, desc.Height));
        if (desc.MipCount > levels)
        {
            return {};
        }

        VirtualTextureAllocation allocation;
        allocation.Desc = desc;
        allocation.Desc.MipCount = desc.MipCount ? desc.MipCount : levels;
        for (uint32_t i = 0; i < allocation.Desc.MipCount; ++i)
        {
            const auto w = std::max(1u, desc.Width >> i);
            const auto h = std::max(1u, desc.Height >> i);
            const auto x = 1 + (w - 1) / m_TileSize;
            const auto y = 1 + (h - 1) / m_TileSize;
            if (uint64_t(x) * y > m_Available - allocation.PageCount)
            {
                return {};
            }
            allocation.Mips.push_back({w, h, x, y, allocation.PageCount});
            allocation.PageCount += x * y;
        }

        auto it = std::find_if(m_FreeRanges.begin(), m_FreeRanges.end(),
            [&](const auto& range) { return range.second >= allocation.PageCount; });
        if (it == m_FreeRanges.end())
        {
            return {};
        }
        const auto index = m_FreeIndices.back();
        auto& slot = m_Slots[index];
        allocation.Handle = {index, slot.Handle.Generation + 1, m_Owner};
        allocation.BaseOffset = it->first;
        if (it->second > allocation.PageCount)
        {
            m_FreeRanges.emplace(it->first + allocation.PageCount, it->second - allocation.PageCount);
        }
        m_FreeRanges.erase(it);
        m_FreeIndices.pop_back();
        m_Available -= allocation.PageCount;
        slot = std::move(allocation);
        return slot.Handle;
    }

    bool VirtualTextureAllocator::Free(VirtualTextureHandle handle)
    {
        if (!IsValid(handle))
        {
            return false;
        }
        auto& slot = m_Slots[handle.Index];
        m_Available += slot.PageCount;
        auto first = slot.BaseOffset;
        auto count = slot.PageCount;
        auto next = m_FreeRanges.lower_bound(first);
        if (next != m_FreeRanges.begin())
        {
            auto prev = std::prev(next);
            if (prev->first + prev->second == first)
            {
                first = prev->first;
                count += prev->second;
                m_FreeRanges.erase(prev);
            }
        }
        if (next != m_FreeRanges.end() && first + count == next->first)
        {
            count += next->second;
            m_FreeRanges.erase(next);
        }
        m_FreeRanges.emplace(first, count);
        slot = {};
        slot.Handle.Generation = handle.Generation;
        m_FreeIndices.push_back(handle.Index);
        return true;
    }

    const VirtualTextureAllocation* VirtualTextureAllocator::GetAllocation(VirtualTextureHandle handle) const
    {
        if (handle.Index >= m_Slots.size() || !handle.IsValid() || m_Slots[handle.Index].Handle != handle)
        {
            return nullptr;
        }
        return &m_Slots[handle.Index];
    }

    uint32_t VirtualTextureAllocator::GetPageIndex(const VirtualTexturePageID& page) const
    {
        auto allocation = GetAllocation(page.Texture);
        if (!allocation || page.MipLevel >= allocation->Mips.size())
        {
            return UINT32_MAX;
        }
        const auto& mip = allocation->Mips[page.MipLevel];
        if (page.PageX >= mip.PagesX || page.PageY >= mip.PagesY)
        {
            return UINT32_MAX;
        }
        return allocation->BaseOffset + mip.Offset + page.PageY * mip.PagesX + page.PageX;
    }

    bool VirtualTextureAllocator::Validate() const
    {
        auto ranges = m_FreeRanges;
        uint64_t available = 0;
        for (auto [start, count] : ranges)
        {
            available += count;
        }
        std::vector<bool> free(m_Slots.size());
        for (auto i : m_FreeIndices)
        {
            if (i >= free.size() || free[i] || m_Slots[i].Handle.IsValid())
            {
                return false;
            }
            free[i] = true;
        }
        for (uint32_t i = 0; i < m_Slots.size(); ++i)
        {
            const auto& slot = m_Slots[i];
            if (!free[i] && (GetAllocation(slot.Handle) != &slot || !ranges.emplace(slot.BaseOffset, slot.PageCount).second))
            {
                return false;
            }
        }
        uint64_t end = 0;
        for (auto [start, count] : ranges)
        {
            if (start != end || !count)
            {
                return false;
            }
            end += count;
        }
        return end == m_Capacity && available == m_Available;
    }
}
