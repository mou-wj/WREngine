#pragma once
#include "VirtualTextureUpload.h"
#include "TaskPool.h"

namespace RenderCore
{
    class RenderGraphBuilder;

    enum class VirtualTextureRequestStatus { Ready, Pending, Failed, Cancelled };

    struct VirtualTextureRequestResult
    {
        VirtualTextureRequestStatus Status = VirtualTextureRequestStatus::Failed;
        VirtualTexturePageData Data;
        // GPU producers register their pass and return a bordered source for this graph only.
        std::function<RenderGraphTexture*(RenderGraphBuilder&)> ProduceGPU;
    };

    class RENDERCORE_API IVirtualTextureProducer
    {
    public:
        virtual ~IVirtualTextureProducer() = default;
        virtual VirtualTextureRequestResult RequestPage(const VirtualTexturePageRequest& request) = 0;
        virtual VirtualTextureRequestResult PollRequest(uint64_t requestId) = 0;
        virtual void CancelRequest(uint64_t requestId) = 0;
    };

    class RENDERCORE_API MemoryVirtualTextureProducer final : public IVirtualTextureProducer
    {
    public:
        MemoryVirtualTextureProducer(uint32_t tile, uint32_t border, VirtualTextureAddressMode mode,
            std::vector<VirtualTexturePageData> images, Core::TaskPool* pool = nullptr);
        void SetPage(uint32_t mip, uint32_t x, uint32_t y, VirtualTexturePageData data);
        VirtualTextureRequestResult RequestPage(const VirtualTexturePageRequest& request) override;
        VirtualTextureRequestResult PollRequest(uint64_t requestId) override;
        void CancelRequest(uint64_t requestId) override;

    private:
        struct Pending
        {
            Core::TaskHandle Task;
            std::shared_ptr<VirtualTextureRequestResult> Result;
        };
        uint32_t m_Tile, m_Border;
        VirtualTextureAddressMode m_Mode;
        std::shared_ptr<const std::vector<VirtualTexturePageData>> m_Images;
        Core::TaskPool* m_Pool;
        std::unordered_map<VirtualTexturePageID, VirtualTexturePageData> m_Pages;
        std::unordered_map<uint64_t, Pending> m_Pending;
    };
}
