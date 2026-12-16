#pragma once
#include "VirtualTextureAllocator.h"
#include <memory>

namespace RenderCore
{
    class RenderGraphBuilder;
    class RenderTexture;
    class RenderBuffer;

    class RENDERCORE_API VirtualTexture
    {
    public:
        VirtualTexture();
        ~VirtualTexture();
        bool Initialize(const VirtualTextureDesc& desc);
        void Release();
        VirtualTextureHandle Allocate(const VirtualTextureAllocationDesc& desc);
        bool Free(VirtualTextureHandle handle);
        bool IsValid(VirtualTextureHandle handle) const { return m_Allocator.IsValid(handle); }
        const VirtualTextureAllocation* GetAllocationInfo(VirtualTextureHandle handle) const { return m_Allocator.GetAllocation(handle); }
        uint32_t GetPageIndex(const VirtualTexturePageID& page) const { return m_Allocator.GetPageIndex(page); }

        bool UploadPage(VirtualTexturePageID page, VirtualTexturePageData data);
        VirtualTexturePageEntry GetVirtualPageInfo(const VirtualTexturePageID& page) const;
        VirtualTexturePageEntry ResolvePage(VirtualTextureHandle handle, uint32_t mip, float u, float v) const;
        bool IsPageResident(const VirtualTexturePageID& page) const { return GetVirtualPageInfo(page).IsResident(); }
        const VirtualTexturePageDesc* GetPhysicalPageInfo(uint32_t index) const;
        RenderTexture* GetPhysicalTexture() const;
        RenderBuffer* GetPageTableResource() const;
        RenderBuffer* GetTextureInfoResource() const;

        // Render thread: submit once before sampling and call EndFrame after graph.Execute().
        VirtualTextureBinding Submit(RenderGraphBuilder& graph);
        void EndFrame();
        VirtualTextureStats GetStats() const;
        bool Validate() const;

    private:
        struct State;
        std::unique_ptr<State> m_State;
        VirtualTextureDesc m_Desc;
        VirtualTextureAllocator m_Allocator;
        void Unmap(VirtualTexturePageID page);
        void SubmitUploads(RenderGraphBuilder& graph, RenderGraphTexture* texture);
    };
}
