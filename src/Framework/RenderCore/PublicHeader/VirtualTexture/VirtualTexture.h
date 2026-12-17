#pragma once
#include "VirtualTextureAllocator.h"
#include <memory>
#include "VirtualTextureProducer.h"

namespace RenderCore
{
    struct VirtualTextureParameters;
    struct VirtualTextureFeedbackParameters;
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

        VirtualTextureProducerHandle RegisterProducer(std::shared_ptr<IVirtualTextureProducer> producer);
        bool UnregisterProducer(VirtualTextureProducerHandle handle);
        bool RequestPage(VirtualTexturePageID page, uint32_t priority = 0);
        bool RequestMip(VirtualTextureHandle handle, uint32_t mip, uint32_t priority = 0);
        bool RequestRegion(VirtualTextureHandle handle, uint32_t mip, VirtualTextureRegion region, uint32_t priority = 0);
        bool CancelRequest(VirtualTexturePageID page);
        bool LockPage(VirtualTexturePageID page);
        bool UnlockPage(VirtualTexturePageID page);
        bool EvictPage(VirtualTexturePageID page);
        bool InvalidatePage(VirtualTexturePageID page);
        bool Invalidate(VirtualTextureHandle handle);
        bool InvalidateRegion(VirtualTextureHandle handle, uint32_t mip, VirtualTextureRegion region);
        void InvalidateProducer(VirtualTextureProducerHandle producer);
        VirtualTexturePageState GetPageState(VirtualTexturePageID page) const;

        // Graph-local GPU import. The pinned mip chain occupies consecutive physical pages in mip/Y/X order.
        VirtualTextureHandle ImportResidentTexture(RenderGraphBuilder& graph, RenderTexture& source);
        RenderGraphTexture* BindResidentTexture(RenderGraphBuilder& graph, RHI::EQueueType reader);
        bool UploadTexture(VirtualTextureHandle handle, std::vector<VirtualTexturePageData> images);
        bool UploadMip(VirtualTextureHandle handle, uint32_t mip, const VirtualTexturePageData& image);
        bool UploadRegion(VirtualTextureHandle handle, uint32_t mip, VirtualTextureRegion region, const VirtualTexturePageData& image);
        bool CancelUpload(VirtualTexturePageID page);
        bool UploadPage(VirtualTexturePageID page, VirtualTexturePageData data);
        VirtualTexturePageEntry GetVirtualPageInfo(const VirtualTexturePageID& page) const;
        VirtualTexturePageEntry ResolvePage(VirtualTextureHandle handle, uint32_t mip, float u, float v) const;
        bool IsPageResident(const VirtualTexturePageID& page) const { return GetVirtualPageInfo(page).IsResident(); }
        const VirtualTexturePageDesc* GetPhysicalPageInfo(uint32_t index) const;
        RenderTexture* GetPhysicalTexture() const;
        RenderBuffer* GetPageTableResource() const;
        RenderBuffer* GetTextureInfoResource() const;

        // Render thread: submit once before sampling and call EndFrame after graph.Execute().
        VirtualTextureBinding Submit(RenderGraphBuilder& graph, std::span<const VirtualTexturePageCopy> copies = {});
        VirtualTextureParameters GetBinding(RenderGraphBuilder& graph, const VirtualTextureBinding& binding) const;
        bool BeginFeedback(RenderGraphBuilder& graph, VirtualTextureFeedbackParameters& binding);
        bool EndFeedback(RenderGraphBuilder& graph);
        void ProcessCompletedFeedback();
        RenderBuffer* GetFeedbackResource() const;
        void EndFrame();
        VirtualTextureStats GetStats() const;
        bool Validate() const;

    private:
        struct State;
        std::unique_ptr<State> m_State;
        VirtualTextureDesc m_Desc;
        VirtualTextureAllocator m_Allocator;
        void ProcessRequests();
        void CancelAllocation(VirtualTextureHandle handle);
        bool EvictOldest();
        bool ValidPageData(const VirtualTexturePageData& data) const;
        void Unmap(VirtualTexturePageID page);
        VirtualTexturePageDesc* MapPage(VirtualTexturePageID page, uint32_t index);
        VirtualTexturePageDesc* AcquirePage(VirtualTexturePageID page);
        void SubmitCopies(RenderGraphBuilder& graph, RenderGraphTexture* texture, std::span<const VirtualTexturePageCopy> copies);
        void SubmitUploads(RenderGraphBuilder& graph, RenderGraphTexture* texture);
    };
}
