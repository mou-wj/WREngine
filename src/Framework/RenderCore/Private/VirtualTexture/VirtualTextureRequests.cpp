#include "VirtualTextureInternal.h"
#include <algorithm>
#include <atomic>

namespace RenderCore
{
    VirtualTextureProducerHandle VirtualTexture::RegisterProducer(std::shared_ptr<IVirtualTextureProducer> producer)
    {
        if (!m_State || !producer || m_State->bSubmitted)
        {
            return {};
        }
        auto id = m_State->NextProducer++;
        m_State->Producers.emplace(id, std::move(producer));
        return {m_Allocator.GetOwner(), id};
    }

    bool VirtualTexture::UnregisterProducer(VirtualTextureProducerHandle handle)
    {
        if (!m_State || m_State->bSubmitted || handle.Owner != m_Allocator.GetOwner() || !m_State->Producers.erase(handle.Id))
        {
            return false;
        }
        for (auto& allocation : m_Allocator.m_Slots)
        {
            if (allocation.Desc.ProducerHandle == handle)
            {
                CancelAllocation(allocation.Handle);
                allocation.Desc.ProducerHandle = {};
            }
        }
        return true;
    }

    bool VirtualTexture::RequestPage(VirtualTexturePageID page, uint32_t priority)
    {
        if (GetPageIndex(page) == UINT32_MAX || m_State->bSubmitted)
        {
            return false;
        }
        auto& state = *m_State;
        ++state.RequestsReceived;
        auto entry = GetVirtualPageInfo(page);
        if (entry.IsResident())
        {
            state.Slots[entry.PhysicalPageIndex].LastAccessFrame = state.Frame + 1;
            return true;
        }
        ++state.Misses;
        if (auto it = state.Requests.find(page); it != state.Requests.end())
        {
            it->second.Job.Priority = std::max(it->second.Job.Priority, priority);
            return true;
        }
        if (state.Uploads.contains(page))
        {
            return true;
        }
        if (!state.Sources.contains(page.Texture) || state.Requests.size() >= m_Desc.MaxPendingRequests)
        {
            return false;
        }
        ++state.Unique;
        state.Failed.erase(page);
        auto& request = state.Requests[page];
        request.Job = {page, priority};
        request.Queued = state.Frame;
        return true;
    }

    template<class F>
    static bool VisitPages(const VirtualTextureAllocation* allocation, uint32_t mip, VirtualTextureRegion region,
        uint32_t tile, F visit)
    {
        if (!allocation || mip >= allocation->Mips.size() || !region.Width || !region.Height ||
            uint64_t(region.X) + region.Width > allocation->Mips[mip].Width ||
            uint64_t(region.Y) + region.Height > allocation->Mips[mip].Height)
        {
            return false;
        }
        bool ok = true;
        for (auto y = region.Y / tile; y <= (region.Y + region.Height - 1) / tile; ++y)
        {
            for (auto x = region.X / tile; x <= (region.X + region.Width - 1) / tile; ++x)
            {
                ok &= visit(VirtualTexturePageID{allocation->Handle, mip, x, y});
            }
        }
        return ok;
    }

    bool VirtualTexture::RequestRegion(VirtualTextureHandle handle, uint32_t mip, VirtualTextureRegion region, uint32_t priority)
    {
        return VisitPages(GetAllocationInfo(handle), mip, region, m_Desc.TileSize,
            [&](auto page) { return RequestPage(page, priority); });
    }

    bool VirtualTexture::RequestMip(VirtualTextureHandle handle, uint32_t mip, uint32_t priority)
    {
        auto* allocation = GetAllocationInfo(handle);
        if (!allocation || mip >= allocation->Mips.size())
        {
            return false;
        }
        const auto& level = allocation->Mips[mip];
        return RequestRegion(handle, mip, {0, 0, level.Width, level.Height}, priority);
    }

    bool VirtualTexture::CancelRequest(VirtualTexturePageID page)
    {
        if (!m_State || m_State->bSubmitted)
        {
            return false;
        }
        auto& state = *m_State;
        auto it = state.Requests.find(page);
        if (it == state.Requests.end())
        {
            return false;
        }
        if (it->second.Status == VirtualTexturePageState::Loading)
        {
            state.Sources.at(page.Texture)->CancelRequest(it->second.Job.RequestId);
        }
        state.Uploads.erase(page);
        state.Requests.erase(it);
        return true;
    }

    void VirtualTexture::CancelAllocation(VirtualTextureHandle handle)
    {
        auto& state = *m_State;
        for (auto it = state.Requests.begin(); it != state.Requests.end();)
        {
            auto page = (it++)->first;
            if (page.Texture == handle)
            {
                CancelRequest(page);
            }
        }
        std::erase_if(state.Uploads, [&](const auto& item) { return item.first.Texture == handle; });
        std::erase_if(state.Failed, [&](auto page) { return page.Texture == handle; });
        state.Sources.erase(handle);
    }

    bool VirtualTexture::InvalidatePage(VirtualTexturePageID page)
    {
        if (GetPageIndex(page) == UINT32_MAX || m_State->bSubmitted)
        {
            return false;
        }
        CancelRequest(page);
        CancelUpload(page);
        m_State->Failed.erase(page);
        Unmap(page);
        return !m_State->Sources.contains(page.Texture) || RequestPage(page);
    }

    bool VirtualTexture::InvalidateRegion(VirtualTextureHandle handle, uint32_t mip, VirtualTextureRegion region)
    {
        return VisitPages(GetAllocationInfo(handle), mip, region, m_Desc.TileSize,
            [&](auto page) { return InvalidatePage(page); });
    }

    bool VirtualTexture::Invalidate(VirtualTextureHandle handle)
    {
        auto allocation = GetAllocationInfo(handle);
        if (!allocation || m_State->bSubmitted)
        {
            return false;
        }
        bool ok = true;
        for (uint32_t i = uint32_t(allocation->Mips.size()); i > 0; --i)
        {
            auto& level = allocation->Mips[i - 1];
            ok &= InvalidateRegion(handle, i - 1, {0, 0, level.Width, level.Height});
        }
        return ok;
    }

    void VirtualTexture::InvalidateProducer(VirtualTextureProducerHandle producer)
    {
        if (!producer.IsValid())
        {
            return;
        }
        for (const auto& allocation : m_Allocator.m_Slots)
        {
            if (allocation.Desc.ProducerHandle == producer)
            {
                Invalidate(allocation.Handle);
            }
        }
    }

    bool VirtualTexture::LockPage(VirtualTexturePageID page)
    {
        auto entry = GetVirtualPageInfo(page);
        if (!entry.IsResident() || m_State->bSubmitted)
        {
            return false;
        }
        auto& count = m_State->Slots[entry.PhysicalPageIndex].LockCount;
        if (count == UINT32_MAX)
        {
            return false;
        }
        ++count;
        return true;
    }

    bool VirtualTexture::UnlockPage(VirtualTexturePageID page)
    {
        auto entry = GetVirtualPageInfo(page);
        if (!entry.IsResident() || m_State->bSubmitted || !m_State->Slots[entry.PhysicalPageIndex].LockCount)
        {
            return false;
        }
        --m_State->Slots[entry.PhysicalPageIndex].LockCount;
        return true;
    }

    bool VirtualTexture::EvictPage(VirtualTexturePageID page)
    {
        auto entry = GetVirtualPageInfo(page);
        if (!entry.IsResident() || m_State->bSubmitted)
        {
            return false;
        }
        const auto& slot = m_State->Slots[entry.PhysicalPageIndex];
        if (slot.bPinned || slot.LockCount)
        {
            return false;
        }
        Unmap(page);
        return true;
    }

    bool VirtualTexture::EvictOldest()
    {
        auto& state = *m_State;
        if (!m_Desc.bEnablePageEviction || !state.Retired.empty())
        {
            return false;
        }
        const VirtualTexturePageDesc* candidate = nullptr;
        for (const auto& slot : state.Slots)
        {
            if (slot.State != VirtualTexturePageState::Resident || slot.bPinned || slot.LockCount ||
                slot.LastAccessFrame + m_Desc.EvictionProtectionFrames >= state.Frame)
            {
                continue;
            }
            if (!candidate || slot.LastAccessFrame < candidate->LastAccessFrame)
            {
                candidate = &slot;
            }
        }
        if (!candidate)
        {
            return false;
        }
        Unmap(candidate->Page);
        ++state.Stats.FrameEvictionCount;
        return !state.FreeSlots.empty();
    }

    VirtualTexturePageState VirtualTexture::GetPageState(VirtualTexturePageID page) const
    {
        if (!m_State)
        {
            return VirtualTexturePageState::Unmapped;
        }
        if (m_State->Uploads.contains(page))
        {
            return VirtualTexturePageState::Ready;
        }
        if (auto it = m_State->Requests.find(page); it != m_State->Requests.end())
        {
            return it->second.Status;
        }
        auto entry = GetVirtualPageInfo(page);
        if (entry.IsResident())
        {
            return m_State->Slots[entry.PhysicalPageIndex].State;
        }
        return m_State->Failed.contains(page) ? VirtualTexturePageState::Failed : VirtualTexturePageState::Unmapped;
    }

    void VirtualTexture::ProcessRequests()
    {
        static std::atomic<uint64_t> nextId{1};
        auto& state = *m_State;
        auto& stats = state.Stats;
        stats.FrameEvictionCount = 0;
        stats.FrameFeedbackCount = std::exchange(state.Received, 0ull);
        stats.FrameFeedbackOverflowCount = std::exchange(state.Overflowed, 0ull);
        stats.FrameRequestCount = std::exchange(state.RequestsReceived, 0u);
        stats.FrameUniqueRequestCount = std::exchange(state.Unique, 0u);
        stats.FramePageFaultCount = std::exchange(state.Misses, 0u);
        stats.TotalRequests += stats.FrameRequestCount;
        stats.PageHitRate = stats.FrameRequestCount ? 1.0f - float(stats.FramePageFaultCount) / stats.FrameRequestCount : 0;

        uint32_t loading = 0, started = 0;
        std::vector<VirtualTexturePageID> order;
        for (const auto& [page, item] : state.Requests)
        {
            order.push_back(page);
            loading += item.Status == VirtualTexturePageState::Loading;
        }
        auto score = [&](VirtualTexturePageID page)
        {
            const auto& request = state.Requests.at(page);
            const auto* allocation = GetAllocationInfo(page.Texture);
            const uint64_t age = state.Frame - request.Queued;
            return age * 16 + std::min(1024u, request.Job.Priority) + std::min(1024u, allocation->Desc.Priority) +
                page.MipLevel + (allocation->IsPinned(page.MipLevel) ? 4096 : 0);
        };
        std::sort(order.begin(), order.end(), [&](auto a, auto b)
        {
            return score(a) == score(b) ? GetPageIndex(a) < GetPageIndex(b) : score(a) > score(b);
        });

        for (auto page : order)
        {
            auto& request = state.Requests.at(page);
            request.Score = score(page);
            auto& producer = *state.Sources.at(page.Texture);
            if (request.Status == VirtualTexturePageState::Ready)
            {
                continue;
            }
            VirtualTextureRequestResult result;
            if (request.Status == VirtualTexturePageState::Loading)
            {
                if (state.Frame - request.Started >= m_Desc.RequestTimeoutFrames)
                {
                    producer.CancelRequest(request.Job.RequestId);
                }
                else
                {
                    result = producer.PollRequest(request.Job.RequestId);
                }
                --loading;
            }
            else
            {
                if (started >= m_Desc.MaxRequestsPerFrame || loading >= m_Desc.MaxLoadingRequests)
                {
                    continue;
                }
                ++started;
                request.Started = state.Frame;
                request.Job.RequestId = nextId.fetch_add(1, std::memory_order_relaxed);
                result = producer.RequestPage(request.Job);
            }
            if (result.Status == VirtualTextureRequestStatus::Pending)
            {
                request.Status = VirtualTexturePageState::Loading;
                ++loading;
            }
            else if (result.Status == VirtualTextureRequestStatus::Ready && (result.ProduceGPU || ValidPageData(result.Data)))
            {
                request.Status = VirtualTexturePageState::Ready;
                request.ProduceGPU = std::move(result.ProduceGPU);
                if (!request.ProduceGPU)
                {
                    state.Uploads.insert_or_assign(page, std::move(result.Data));
                }
            }
            else if (result.Status != VirtualTextureRequestStatus::Cancelled && request.Retries++ < m_Desc.MaxRetries)
            {
                request.Status = VirtualTexturePageState::Requested;
            }
            else
            {
                if (result.Status != VirtualTextureRequestStatus::Cancelled)
                {
                    state.Failed.insert(page);
                    ++stats.FailedRequestCount;
                }
                state.Requests.erase(page);
            }
        }
    }
}
