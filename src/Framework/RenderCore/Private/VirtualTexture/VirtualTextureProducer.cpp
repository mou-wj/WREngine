#include "VirtualTexture/VirtualTextureProducer.h"

namespace RenderCore
{
    MemoryVirtualTextureProducer::MemoryVirtualTextureProducer(uint32_t tile, uint32_t border, VirtualTextureAddressMode mode,
        std::vector<VirtualTexturePageData> images, Core::TaskPool* pool)
        : m_Tile(tile), m_Border(border), m_Mode(mode),
          m_Images(std::make_shared<const std::vector<VirtualTexturePageData>>(std::move(images))), m_Pool(pool)
    {
    }

    void MemoryVirtualTextureProducer::SetPage(uint32_t mip, uint32_t x, uint32_t y, VirtualTexturePageData data)
    {
        m_Pages.insert_or_assign(VirtualTexturePageID{{}, mip, x, y}, std::move(data));
    }

    VirtualTextureRequestResult MemoryVirtualTextureProducer::RequestPage(const VirtualTexturePageRequest& request)
    {
        auto page = request.Page;
        page.Texture = {};
        auto it = m_Pages.find(page);
        if (it != m_Pages.end())
        {
            return {VirtualTextureRequestStatus::Ready, it->second};
        }
        if (page.MipLevel >= m_Images->size())
        {
            return {};
        }
        auto result = std::make_shared<VirtualTextureRequestResult>();
        auto extract = [images = m_Images, tile = m_Tile, border = m_Border, mode = m_Mode, page, result]
        {
            if (VirtualTextureUpload::ExtractPage((*images)[page.MipLevel], tile, border, mode, page.PageX, page.PageY, result->Data))
            {
                result->Status = VirtualTextureRequestStatus::Ready;
            }
        };
        if (!m_Pool)
        {
            extract();
            return std::move(*result);
        }
        m_Pending.emplace(request.RequestId, Pending{m_Pool->AddTask(std::move(extract)), result});
        return {VirtualTextureRequestStatus::Pending};
    }

    VirtualTextureRequestResult MemoryVirtualTextureProducer::PollRequest(uint64_t requestId)
    {
        auto it = m_Pending.find(requestId);
        if (it == m_Pending.end())
        {
            return {VirtualTextureRequestStatus::Cancelled};
        }
        if (!it->second.Task.IsCompleted())
        {
            return {VirtualTextureRequestStatus::Pending};
        }
        auto job = std::move(it->second);
        m_Pending.erase(it);
        job.Task.Future.get();
        return std::move(*job.Result);
    }

    void MemoryVirtualTextureProducer::CancelRequest(uint64_t requestId)
    {
        m_Pending.erase(requestId);
    }
}
