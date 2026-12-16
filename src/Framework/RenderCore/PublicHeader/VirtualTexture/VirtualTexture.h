#pragma once
#include "VirtualTextureAllocator.h"

namespace RenderCore
{
    class RENDERCORE_API VirtualTexture
    {
    public:
        bool Initialize(const VirtualTextureDesc& desc);
        void Release();
        VirtualTextureHandle Allocate(const VirtualTextureAllocationDesc& desc);
        bool Free(VirtualTextureHandle handle);
        bool IsValid(VirtualTextureHandle handle) const { return m_Allocator.IsValid(handle); }
        const VirtualTextureAllocation* GetAllocationInfo(VirtualTextureHandle handle) const { return m_Allocator.GetAllocation(handle); }
        uint32_t GetPageIndex(const VirtualTexturePageID& page) const { return m_Allocator.GetPageIndex(page); }
        VirtualTextureStats GetStats() const;
        bool Validate() const { return m_Allocator.Validate(); }

    private:
        VirtualTextureDesc m_Desc;
        VirtualTextureAllocator m_Allocator;
    };
}
