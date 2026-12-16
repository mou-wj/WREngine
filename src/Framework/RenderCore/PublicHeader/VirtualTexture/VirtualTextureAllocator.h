#pragma once
#include "VirtualTextureTypes.h"
#include <map>

namespace RenderCore
{
    class RENDERCORE_API VirtualTextureAllocator
    {
    public:
        VirtualTextureAllocator() = default;
        VirtualTextureAllocator(const VirtualTextureAllocator&) = delete;
        VirtualTextureAllocator& operator=(const VirtualTextureAllocator&) = delete;

        bool Initialize(const VirtualTextureDesc& desc);
        void Reset();
        VirtualTextureHandle Allocate(const VirtualTextureAllocationDesc& desc);
        bool Free(VirtualTextureHandle handle);
        const VirtualTextureAllocation* GetAllocation(VirtualTextureHandle handle) const;
        bool IsValid(VirtualTextureHandle handle) const { return GetAllocation(handle) != nullptr; }
        uint32_t GetPageIndex(const VirtualTexturePageID& page) const;
        uint32_t GetAvailablePageCount() const { return m_Available; }
        uint32_t GetPageCount() const { return m_Capacity - m_Available; }
        uint32_t GetAllocationCount() const { return uint32_t(m_Slots.size() - m_FreeIndices.size()); }
        uint64_t GetOwner() const { return m_Owner; }
        bool Validate() const;

    private:
        friend class VirtualTexture;
        uint64_t m_Owner = 0;
        uint32_t m_TileSize = 0, m_Capacity = 0, m_Available = 0;
        std::map<uint32_t, uint32_t> m_FreeRanges;
        std::vector<VirtualTextureAllocation> m_Slots;
        std::vector<uint32_t> m_FreeIndices;
    };
}
