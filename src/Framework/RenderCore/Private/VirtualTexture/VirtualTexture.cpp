#include "VirtualTexture/VirtualTexture.h"

namespace RenderCore
{
    bool VirtualTexture::Initialize(const VirtualTextureDesc& desc)
    {
        Release();
        m_Desc = desc;
        return m_Allocator.Initialize(desc);
    }

    void VirtualTexture::Release()
    {
        m_Allocator.Reset();
    }

    VirtualTextureHandle VirtualTexture::Allocate(const VirtualTextureAllocationDesc& desc)
    {
        return m_Allocator.Allocate(desc);
    }

    bool VirtualTexture::Free(VirtualTextureHandle handle)
    {
        return m_Allocator.Free(handle);
    }

    VirtualTextureStats VirtualTexture::GetStats() const
    {
        VirtualTextureStats stats;
        stats.LogicalTextureCount = m_Allocator.GetAllocationCount();
        stats.VirtualPageCount = m_Allocator.GetPageCount();
        return stats;
    }
}
