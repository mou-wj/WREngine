#include "VirtualTextureInternal.h"
#include <cmath>
#include <algorithm>

using namespace RHI;

namespace RenderCore
{
    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureUpdateParameters)
        RDG_BUFFER_ACCESS(Target, ERHIResourceAccess::TransferDest)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureUpdateParameters)

    template<class T>
    RenderGraphPass* VirtualTextureTable<T>::Update(RenderGraphBuilder& graph, RenderGraphBufferRef target)
    {
        if (!bInitial && Dirty.empty())
        {
            return nullptr;
        }

        struct Range
        {
            uint32_t First;
            std::vector<T> Data;
        };
        std::vector<Range> ranges;
        if (bInitial)
        {
            ranges.push_back({0, Values});
            bInitial = false;
        }
        else
        {
            for (uint32_t i : Dirty)
            {
                if (ranges.empty() || ranges.back().First + ranges.back().Data.size() != i)
                {
                    ranges.push_back({i, {}});
                }
                ranges.back().Data.push_back(Values[i]);
            }
            Dirty.clear();
        }

        auto* parameters = graph.AllocateParameter<VirtualTextureUpdateParameters>();
        parameters->Target = target;
        return graph.AddPass(target->GetName(), VirtualTextureUpdateParameters::GetMetaData(), parameters, EPassFlag::Graphic,
            [target, ranges = std::move(ranges)](RHICommandListBase& cmd)
            {
                for (const auto& range : ranges)
                {
                    RHIUpdateBufferRegion region{uint32_t(range.First * sizeof(T)), uint32_t(range.Data.size() * sizeof(T))};
                    GRHIApi->UpdateBuffer(cmd, target->GetRHIBuffer(), range.Data.data(), region);
                }
            });
    }

    bool VirtualTexture::State::Completed(RHIFence fence)
    {
        return !fence.Value || GRHIApi->GetQueue(fence.QueueType)->GetSyncPoint()->GetCurrentValue() >= fence.Value;
    }

    std::unique_ptr<RenderBuffer> VirtualTexture::State::CreateBuffer(uint32_t bytes, const char* name, bool writable)
    {
        RHIBufferDesc desc;
        desc.Size = bytes;
        desc.Stride = sizeof(uint32_t);
        desc.DebugName = name;
        desc.Usage = ERHIBufferUsageFlag::Structured | ERHIBufferUsageFlag::ShaderResource |
                     ERHIBufferUsageFlag::TransferDst | ERHIBufferUsageFlag::TransferSrc;
        if (writable)
        {
            desc.Usage |= ERHIBufferUsageFlag::UnorderedAccess;
        }
        auto buffer = std::make_unique<RenderBuffer>(desc);
        buffer->InitRHIResource();
        return buffer;
    }

    void VirtualTexture::State::Retire(uint32_t slot)
    {
        auto& page = Slots[slot];
        page.Page = {};
        page.bPinned = false;
        page.LockCount = 0;
        auto fence = Texture->GetTracker().GetLastAccessFence();
        if (Completed(fence))
        {
            page.State = VirtualTexturePageState::Unmapped;
            FreeSlots.push_back(slot);
        }
        else
        {
            page.State = VirtualTexturePageState::Evicting;
            Retired.emplace_back(slot, fence);
        }
    }

    void VirtualTexture::State::Order(EQueueType dst, EQueueType src, uint64_t value)
    {
        if (!value || Completed({src, value}))
        {
            return;
        }
        auto* queue = GRHIApi->GetQueue(dst);
        auto* context = queue->AcquireCommandContext();
        RHICommandListBase cmd(context);
        cmd.SetImmediate(true);
        cmd.Begin();
        cmd.End();
        RHIWaitInfo dependency;
        dependency.QueueType = src;
        dependency.Value = value;
        queue->ExecuteContext({context}, {dependency});
    }

    // RDG orders queues within one graph. Bridge outstanding accesses from the preceding graph on the GPU.
    void VirtualTexture::State::OrderPreviousAccess(bool writing) const
    {
        uint64_t graphics = 0, compute = 0;
        for (auto fence : {Texture->GetTracker().GetLastAccessFence(), Pages.Buffer->GetTracker().GetLastAccessFence(),
                           Info.Buffer->GetTracker().GetLastAccessFence()})
        {
            auto& last = fence.QueueType == EQueueType::Graphics ? graphics : compute;
            last = std::max(last, fence.Value);
        }
        if (writing)
        {
            Order(EQueueType::Graphics, EQueueType::Compute, compute);
        }
        if (Pages.Buffer->GetTracker().GetLastAccess() == ERHIResourceAccess::TransferDest ||
            Info.Buffer->GetTracker().GetLastAccess() == ERHIResourceAccess::TransferDest ||
            Texture->GetTracker().GetSubresourceAccess({}) == ERHIResourceAccess::TransferDest)
        {
            Order(EQueueType::Compute, EQueueType::Graphics, graphics);
        }
    }

    void VirtualTexture::State::Collect()
    {
        std::erase_if(Retired, [&](const auto& entry)
        {
            if (!Completed(entry.second))
            {
                return false;
            }
            Slots[entry.first].State = VirtualTexturePageState::Unmapped;
            FreeSlots.push_back(entry.first);
            return true;
        });
    }

    VirtualTexture::VirtualTexture() = default;

    VirtualTexture::~VirtualTexture()
    {
        Release();
    }

    bool VirtualTexture::Initialize(const VirtualTextureDesc& desc)
    {
        Release();
        const auto side = uint64_t(desc.TileSize) + 2ull * desc.BorderSize;
        auto format = GFormatInfoMap.find(desc.PixelFormat);
        if (!GRHIApi || format == GFormatInfoMap.end() || !format->second.BytesPerPixel || format->second.bIsDepth ||
            !desc.MaxPendingRequests || !desc.MaxRequestsPerFrame || !desc.MaxLoadingRequests || !desc.RequestTimeoutFrames ||
            !desc.MaxUploadsPerFrame || side > desc.PhysicalTextureWidth || side > desc.PhysicalTextureHeight ||
            desc.PhysicalTextureWidth > 16384 || desc.PhysicalTextureHeight > 16384 ||
            side * side * format->second.BytesPerPixel > desc.MaxUploadBytesPerFrame || !m_Allocator.Initialize(desc))
        {
            return false;
        }

        m_Desc = desc;
        m_State = std::make_unique<State>();
        auto& state = *m_State;
        state.Side = uint32_t(side);
        state.Columns = desc.PhysicalTextureWidth / state.Side;
        const uint32_t count = state.Columns * (desc.PhysicalTextureHeight / state.Side);
        state.Slots.resize(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            auto& slot = state.Slots[i];
            slot.PhysicalPageIndex = i;
            slot.PixelX = (i % state.Columns) * state.Side;
            slot.PixelY = (i / state.Columns) * state.Side;
            state.FreeSlots.push_back(count - 1 - i);
        }

        RHITextureDesc texture;
        texture.Width = desc.PhysicalTextureWidth;
        texture.Height = desc.PhysicalTextureHeight;
        texture.Format = desc.PixelFormat;
        texture.DebugName = m_Desc.DebugName.c_str();
        texture.Usage = ERHITextureCreateFlag::ShaderResource | ERHITextureCreateFlag::TransferDest | ERHITextureCreateFlag::TransferSrc;
        if (desc.bAllowResidentImport)
        {
            texture.Usage |= ERHITextureCreateFlag::UAV;
        }
        state.Texture = std::make_unique<RenderTexture>(texture);
        state.Texture->InitRHIResource();
        state.Pages.Values.resize(desc.MaxVirtualPages);
        state.Info.Values.resize(desc.MaxAllocations);
        state.Pages.Buffer = State::CreateBuffer(desc.MaxVirtualPages * sizeof(VirtualTexturePageEntry), "VT.PageTable");
        state.Info.Buffer = State::CreateBuffer(desc.MaxAllocations * sizeof(VirtualTextureInfo), "VT.TextureInfo");
        RHISamplerDesc sampler;
        sampler.AddressU = sampler.AddressV = ERHIAddressMode::ClampToEdge;
        state.Linear = GRHIApi->CreateSampler(sampler);
        if (desc.bEnableFeedback)
        {
            const uint64_t bytes = 4ull * (2 + (desc.MaxVirtualPages + 31) / 32 + 6ull * desc.FeedbackCapacity);
            if (!desc.FeedbackCapacity || !desc.FeedbackDownsampleFactor || bytes > UINT32_MAX)
            {
                Release();
                return false;
            }
            state.Feedback.resize(3);
            for (auto& slot : state.Feedback)
            {
                slot.Buffer = State::CreateBuffer(uint32_t(bytes), "VT.Feedback", true);
                if (!slot.Buffer->GetRHI())
                {
                    Release();
                    return false;
                }
                state.Stats.FeedbackMemory += bytes;
            }
        }
        if (!state.Linear || !state.Texture->GetRHI() || !state.Pages.Buffer->GetRHI() || !state.Info.Buffer->GetRHI())
        {
            Release();
            return false;
        }
        return true;
    }

    void VirtualTexture::Release()
    {
        if (m_State)
        {
            m_State->bSubmitted = false;
            while (!m_State->Sources.empty())
            {
                CancelAllocation(m_State->Sources.begin()->first);
            }
            for (auto& slot : m_State->Feedback)
            {
                if (slot.Mapped)
                {
                    if (!State::Completed(slot.Fence))
                    {
                        GRHIApi->GetQueue(slot.Fence.QueueType)->WaitValue(slot.Fence.Value);
                    }
                    GRHIApi->Unmap(slot.Mapped);
                }
            }
            m_State.reset();
        }
        m_Allocator.Reset();
    }

    static uint32_t ReservedPages(const VirtualTextureAllocation& allocation)
    {
        if (allocation.Desc.ResidencyMode == VirtualTextureResidencyMode::Resident)
        {
            return allocation.PageCount;
        }
        return allocation.Desc.bPinLowestMip ? allocation.PageCount - allocation.Mips.back().Offset : 0;
    }

    VirtualTextureHandle VirtualTexture::Allocate(const VirtualTextureAllocationDesc& desc)
    {
        if (!m_State || m_State->bSubmitted)
        {
            return {};
        }
        if (desc.ProducerHandle.IsValid() && (desc.ProducerHandle.Owner != m_Allocator.GetOwner() ||
            !m_State->Producers.contains(desc.ProducerHandle.Id)))
        {
            return {};
        }
        auto handle = m_Allocator.Allocate(desc);
        auto* allocation = GetAllocationInfo(handle);
        if (!allocation)
        {
            return {};
        }
        auto reserved = ReservedPages(*allocation);
        const auto unavailable = !m_Desc.bEnablePageEviction ? std::count_if(m_State->Slots.begin(), m_State->Slots.end(),
            [](const auto& slot) { return !slot.bPinned && slot.State == VirtualTexturePageState::Resident; }) : 0;
        if (reserved + unavailable > m_State->Slots.size() - m_State->Reserved)
        {
            m_Allocator.Free(handle);
            return {};
        }
        m_State->Reserved += reserved;
        if (desc.ProducerHandle.IsValid())
        {
            m_State->Sources.emplace(handle, m_State->Producers.at(desc.ProducerHandle.Id));
        }
        m_State->Info.Set(handle.Index, {desc.Width, desc.Height, allocation->Desc.MipCount, allocation->BaseOffset,
            uint32_t(desc.AddressMode), handle.Generation, 1, allocation->PageCount});
        return handle;
    }

    void VirtualTexture::Unmap(VirtualTexturePageID page)
    {
        const auto index = GetPageIndex(page);
        const auto entry = GetVirtualPageInfo(page);
        if (entry.IsResident())
        {
            m_State->Retire(entry.PhysicalPageIndex);
            m_State->Pages.Set(index, {});
            --m_Allocator.m_Slots[page.Texture.Index].ResidentPageCount;
        }
    }

    bool VirtualTexture::Free(VirtualTextureHandle handle)
    {
        auto* allocation = GetAllocationInfo(handle);
        if (!allocation || m_State->bSubmitted)
        {
            return false;
        }
        for (uint32_t i = 0; i < allocation->PageCount; ++i)
        {
            auto entry = m_State->Pages.Values[allocation->BaseOffset + i];
            if (entry.IsResident())
            {
                Unmap(m_State->Slots[entry.PhysicalPageIndex].Page);
            }
        }
        CancelAllocation(handle);
        m_State->Info.Set(handle.Index, {});
        m_State->Reserved -= ReservedPages(*allocation);
        return m_Allocator.Free(handle);
    }

    VirtualTexturePageEntry VirtualTexture::GetVirtualPageInfo(const VirtualTexturePageID& page) const
    {
        auto index = GetPageIndex(page);
        return index == UINT32_MAX ? VirtualTexturePageEntry{} : m_State->Pages.Values[index];
    }

    VirtualTexturePageEntry VirtualTexture::ResolvePage(VirtualTextureHandle handle, uint32_t mip, float u, float v) const
    {
        auto* allocation = GetAllocationInfo(handle);
        if (!allocation || !std::isfinite(u) || !std::isfinite(v))
        {
            return {};
        }
        const auto address = [&](float t)
        {
            switch (allocation->Desc.AddressMode)
            {
            case VirtualTextureAddressMode::Repeat: return t - std::floor(t);
            case VirtualTextureAddressMode::Mirror: return std::abs(std::remainder(t, 2.0f));
            default: return std::clamp(t, 0.0f, 1.0f);
            }
        };
        for (; mip < allocation->Mips.size(); ++mip)
        {
            const auto& level = allocation->Mips[mip];
            const auto x = std::min(uint32_t(double(address(u)) * level.Width), level.Width - 1);
            const auto y = std::min(uint32_t(double(address(v)) * level.Height), level.Height - 1);
            auto entry = GetVirtualPageInfo({handle, mip, x / m_Desc.TileSize, y / m_Desc.TileSize});
            if (entry.IsResident())
            {
                return entry;
            }
        }
        return {};
    }

    const VirtualTexturePageDesc* VirtualTexture::GetPhysicalPageInfo(uint32_t index) const
    {
        return m_State && index < m_State->Slots.size() ? &m_State->Slots[index] : nullptr;
    }

    RenderTexture* VirtualTexture::GetPhysicalTexture() const { return m_State ? m_State->Texture.get() : nullptr; }
    RenderBuffer* VirtualTexture::GetPageTableResource() const { return m_State ? m_State->Pages.Buffer.get() : nullptr; }
    RenderBuffer* VirtualTexture::GetTextureInfoResource() const { return m_State ? m_State->Info.Buffer.get() : nullptr; }

    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureUploadParameters)
        RDG_TEXTURE_ACCESS(Target, ERHIResourceAccess::TransferDest)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureUploadParameters)

    bool VirtualTexture::UploadTexture(VirtualTextureHandle handle, std::vector<VirtualTexturePageData> images)
    {
        auto* allocation = GetAllocationInfo(handle);
        if (!allocation || m_State->bSubmitted || images.empty() || images.front().PixelFormat != m_Desc.PixelFormat ||
            images.front().Width != allocation->Desc.Width || images.front().Height != allocation->Desc.Height ||
            !VirtualTextureUpload::GenerateMips(images, allocation->Desc.MipCount))
        {
            return false;
        }
        if (allocation->Desc.ResidencyMode == VirtualTextureResidencyMode::Streaming && !allocation->Desc.ProducerHandle.IsValid())
        {
            CancelAllocation(handle);
            m_State->Sources[handle] = std::make_shared<MemoryVirtualTextureProducer>(m_Desc.TileSize, m_Desc.BorderSize,
                allocation->Desc.AddressMode, std::move(images));
            // Start from the coarsest level. Retain the full image for future requests, not a second copy of every tile.
            for (uint32_t i = 0; i < allocation->PageCount; ++i)
            {
                auto entry = m_State->Pages.Values[allocation->BaseOffset + i];
                if (entry.IsResident())
                {
                    Unmap(m_State->Slots[entry.PhysicalPageIndex].Page);
                }
            }
            uint32_t budget = uint32_t(m_State->Slots.size());
            for (uint32_t i = allocation->Desc.MipCount; i > 0 && budget; --i)
            {
                const auto& level = allocation->Mips[i - 1];
                for (uint32_t y = 0; y < level.PagesY && budget; ++y)
                {
                    for (uint32_t x = 0; x < level.PagesX && budget; ++x)
                    {
                        VirtualTexturePageID page{handle, i - 1, x, y};
                        RequestPage(page);
                        --budget;
                    }
                }
            }
            return true;
        }
        for (uint32_t i = 0; i < images.size(); ++i)
        {
            if (!UploadMip(handle, i, images[i]))
            {
                return false;
            }
        }
        return true;
    }

    bool VirtualTexture::UploadMip(VirtualTextureHandle handle, uint32_t mip, const VirtualTexturePageData& image)
    {
        return UploadRegion(handle, mip, {0, 0, image.Width, image.Height}, image);
    }

    bool VirtualTexture::UploadRegion(VirtualTextureHandle handle, uint32_t mip, VirtualTextureRegion region,
        const VirtualTexturePageData& image)
    {
        auto* allocation = GetAllocationInfo(handle);
        if (!allocation || m_State->bSubmitted || mip >= allocation->Mips.size() || !VirtualTextureUpload::ValidateImage(image) ||
            image.Width != allocation->Mips[mip].Width || image.Height != allocation->Mips[mip].Height ||
            image.PixelFormat != m_Desc.PixelFormat || !region.Width || !region.Height ||
            uint64_t(region.X) + region.Width > image.Width || uint64_t(region.Y) + region.Height > image.Height)
        {
            return false;
        }
        const auto mode = allocation->Desc.AddressMode;
        const auto tile = m_Desc.TileSize;
        const auto border = m_Desc.BorderSize;
        // Include neighbours whose borders read changed pixels, even across the wrap seam.
        const auto affected = [=](uint32_t index, uint32_t size, uint32_t start, uint32_t extent)
        {
            const int64_t lo = int64_t(index) * tile - border;
            const int64_t hi = lo + tile + 2ll * border;
            auto overlaps = [&](int64_t x) { return x < hi && x + extent > lo; };
            if (mode == VirtualTextureAddressMode::Repeat)
            {
                return overlaps(start) || overlaps(int64_t(start) - size) || overlaps(int64_t(start) + size);
            }
            if (mode == VirtualTextureAddressMode::Mirror)
            {
                return overlaps(start) || overlaps(-int64_t(start) - extent) || overlaps(2ll * size - start - extent);
            }
            return overlaps(start);
        };
        const auto& level = allocation->Mips[mip];
        for (uint32_t y = 0; y < level.PagesY; ++y)
        {
            if (!affected(y, image.Height, region.Y, region.Height))
            {
                continue;
            }
            for (uint32_t x = 0; x < level.PagesX; ++x)
            {
                if (affected(x, image.Width, region.X, region.Width))
                {
                    VirtualTexturePageData page;
                    if (!VirtualTextureUpload::ExtractPage(image, tile, border, mode, x, y, page) ||
                        !UploadPage({handle, mip, x, y}, std::move(page)))
                    {
                        return false;
                    }
                }
            }
        }
        return true;
    }

    bool VirtualTexture::CancelUpload(VirtualTexturePageID page)
    {
        if (!m_State || m_State->bSubmitted || !m_State->Uploads.contains(page))
        {
            return false;
        }
        m_State->Uploads.erase(page);
        m_State->Requests.erase(page);
        return true;
    }

    bool VirtualTexture::ValidPageData(const VirtualTexturePageData& data) const
    {
        return data.PixelFormat == m_Desc.PixelFormat && data.Width == m_State->Side && data.Height == m_State->Side &&
            data.RowPitch == data.Width * GFormatInfoMap.at(data.PixelFormat).BytesPerPixel &&
            data.Data.size() == uint64_t(data.RowPitch) * data.Height;
    }

    bool VirtualTexture::UploadPage(VirtualTexturePageID page, VirtualTexturePageData data)
    {
        if (GetPageIndex(page) == UINT32_MAX || m_State->bSubmitted || !ValidPageData(data))
        {
            return false;
        }
        CancelRequest(page);
        m_State->Failed.erase(page);
        // Explicit updates to an internally backed image must survive eviction.
        auto source = m_State->Sources.find(page.Texture);
        if (source != m_State->Sources.end() && !GetAllocationInfo(page.Texture)->Desc.ProducerHandle.IsValid())
        {
            auto& memory = static_cast<MemoryVirtualTextureProducer&>(*source->second);
            memory.SetPage(page.MipLevel, page.PageX, page.PageY, data);
        }
        m_State->Uploads.insert_or_assign(page, std::move(data));
        return true;
    }

    VirtualTexturePageDesc* VirtualTexture::AcquirePage(VirtualTexturePageID page)
    {
        auto& state = *m_State;
        auto& stats = state.Stats;
        const auto bytes = uint64_t(state.Side) * state.Side * GFormatInfoMap.at(m_Desc.PixelFormat).BytesPerPixel;
        if (stats.FrameUploadCount >= m_Desc.MaxUploadsPerFrame || stats.FrameUploadBytes + bytes > m_Desc.MaxUploadBytesPerFrame)
        {
            return nullptr;
        }
        auto entry = GetVirtualPageInfo(page);
        auto& allocation = m_Allocator.m_Slots[page.Texture.Index];
        if (!entry.IsResident())
        {
            if (!m_Desc.bEnablePageEviction && !allocation.IsPinned(page.MipLevel))
            {
                const auto pinned = std::count_if(state.Slots.begin(), state.Slots.end(), [](const auto& slot) { return slot.bPinned; });
                if (state.FreeSlots.size() + pinned <= state.Reserved)
                {
                    return nullptr;
                }
            }
            if (state.FreeSlots.empty() && !EvictOldest())
            {
                return nullptr;
            }
            entry = {state.FreeSlots.back(), page.MipLevel};
            state.FreeSlots.pop_back();
        }
        auto* slot = MapPage(page, entry.PhysicalPageIndex);
        if (slot)
        {
            ++stats.FrameUploadCount;
            stats.FrameUploadBytes += bytes;
        }
        return slot;
    }

    VirtualTexturePageDesc* VirtualTexture::MapPage(VirtualTexturePageID page, uint32_t index)
    {
        auto& state = *m_State;
        auto& allocation = m_Allocator.m_Slots[page.Texture.Index];
        auto& slot = state.Slots[index];
        if (slot.State == VirtualTexturePageState::Unmapped)
        {
            state.Pages.Set(GetPageIndex(page), {index, page.MipLevel});
            ++allocation.ResidentPageCount;
        }
        if (slot.State == VirtualTexturePageState::Uploading)
        {
            return nullptr;
        }
        slot.Page = page;
        slot.bPinned = allocation.IsPinned(page.MipLevel);
        slot.State = VirtualTexturePageState::Uploading;
        slot.LastAccessFrame = slot.LastUpdateFrame = state.Frame;
        return &slot;
    }

    BEGIN_SHADER_PARAMETER_STRUCT(VirtualTextureCopyParameters)
        RDG_TEXTURE_ACCESS(Source, ERHIResourceAccess::TransferSrc)
        RDG_TEXTURE_ACCESS(Target, ERHIResourceAccess::TransferDest)
    END_SHADER_PARAMETER_STRUCT(VirtualTextureCopyParameters)

    void VirtualTexture::SubmitCopies(RenderGraphBuilder& graph, RenderGraphTexture* texture,
        std::span<const VirtualTexturePageCopy> copies)
    {
        const auto side = m_State->Side;
        m_State->Stats.FrameRejectedCopies += uint32_t(copies.size());
        for (const auto& copy : copies)
        {
            if (!copy.Source || copy.Source == texture || GetPageIndex(copy.Page) == UINT32_MAX)
            {
                continue;
            }
            const auto& src = copy.Source->GetDesc();
            if (!EnumHasAnyFlags(src.Usage, ERHITextureCreateFlag::TransferSrc) ||
                src.Format != m_Desc.PixelFormat || src.Type != ERHITextureType::Texture2D || src.SampleCount != 1 ||
                copy.Mip >= src.MipLevels || copy.Mip >= 32 || uint64_t(copy.X) + side > std::max(1u, src.Width >> copy.Mip) ||
                uint64_t(copy.Y) + side > std::max(1u, src.Height >> copy.Mip))
            {
                continue;
            }
            auto* slot = AcquirePage(copy.Page);
            if (!slot)
            {
                continue;
            }
            --m_State->Stats.FrameRejectedCopies;
            if (auto it = m_State->Requests.find(copy.Page); it != m_State->Requests.end())
            {
                if (it->second.Status == VirtualTexturePageState::Loading)
                {
                    m_State->Sources.at(copy.Page.Texture)->CancelRequest(it->second.Job.RequestId);
                }
                m_State->Requests.erase(it);
            }
            m_State->Failed.erase(copy.Page);
            m_State->Uploads.erase(copy.Page);
            RHICopyTextureDesc desc;
            desc.SrcMipIndex = copy.Mip;
            desc.SrcRegion = {int32_t(copy.X), int32_t(copy.Y), 0, side, side, 1};
            desc.DstRegion = {int32_t(slot->PixelX), int32_t(slot->PixelY), 0, side, side, 1};
            auto* parameters = graph.AllocateParameter<VirtualTextureCopyParameters>();
            parameters->Source = copy.Source;
            parameters->Target = texture;
            m_State->LastUpload = graph.AddPass("VT.CopyPage", VirtualTextureCopyParameters::GetMetaData(), parameters, EPassFlag::Graphic,
                [parameters, desc](RHICommandListBase& cmd)
                {
                    cmd.CopyTexture(parameters->Source->GetRHITexture(), parameters->Target->GetRHITexture(), desc);
                });
        }
    }

    void VirtualTexture::SubmitUploads(RenderGraphBuilder& graph, RenderGraphTexture* texture)
    {
        auto& state = *m_State;
        struct Upload
        {
            RHIUpdateTextureRegion Region;
            std::vector<uint8_t> Bytes;
        };
        std::vector<Upload> uploads;
        std::vector<VirtualTexturePageID> ready;
        for (const auto& [page, data] : state.Uploads)
        {
            ready.push_back(page);
        }
        for (const auto& [page, item] : state.Requests)
        {
            if (item.ProduceGPU)
            {
                ready.push_back(page);
            }
        }
        auto score = [&](auto page)
        {
            auto it = state.Requests.find(page);
            return it == state.Requests.end() ? uint64_t(8192) : it->second.Score;
        };
        std::sort(ready.begin(), ready.end(), [&](auto a, auto b)
        {
            return score(a) == score(b) ? GetPageIndex(a) < GetPageIndex(b) : score(a) > score(b);
        });
        for (auto page : ready)
        {
            if (state.Stats.FrameUploadCount >= m_Desc.MaxUploadsPerFrame)
            {
                break;
            }
            auto it = state.Uploads.find(page);
            if (it == state.Uploads.end())
            {
                auto& request = state.Requests.at(page);
                VirtualTexturePageCopy copy{page, request.ProduceGPU(graph)};
                SubmitCopies(graph, texture, {&copy, 1});
                if (!copy.Source)
                {
                    state.Requests.erase(page);
                    state.Failed.insert(page);
                    ++state.Stats.FailedRequestCount;
                }
                continue;
            }
            auto* slot = AcquirePage(page);
            if (!slot)
            {
                continue;
            }
            auto region = RHIUpdateTextureRegion::Create2DRegion(state.Side, state.Side);
            region.XOffset = slot->PixelX;
            region.YOffset = slot->PixelY;
            uploads.push_back({region, std::move(it->second.Data)});
            state.Uploads.erase(it);
            state.Requests.erase(page);
        }
        if (uploads.empty())
        {
            return;
        }
        auto* parameters = graph.AllocateParameter<VirtualTextureUploadParameters>();
        parameters->Target = texture;
        state.LastUpload = graph.AddPass("VT.Upload", VirtualTextureUploadParameters::GetMetaData(), parameters, EPassFlag::Graphic,
            [texture, uploads = std::move(uploads)](RHICommandListBase& cmd)
            {
                for (const auto& upload : uploads)
                {
                    GRHIApi->UpdateTexture(cmd, texture->GetRHITexture(), upload.Bytes.data(), upload.Region);
                }
            });
    }

    VirtualTextureBinding VirtualTexture::Submit(RenderGraphBuilder& graph, std::span<const VirtualTexturePageCopy> copies)
    {
        if (!m_State || m_State->bSubmitted)
        {
            return {};
        }
        auto& state = *m_State;
        ProcessCompletedFeedback();
        state.Graph = &graph;
        // Refill pinned levels incrementally even when the request queue is smaller than a full level.
        for (const auto& [handle, source] : state.Sources)
        {
            const auto& allocation = *GetAllocationInfo(handle);
            for (uint32_t i = allocation.Desc.MipCount; i > 0 && allocation.IsPinned(i - 1); --i)
            {
                const auto& level = allocation.Mips[i - 1];
                for (uint32_t y = 0; y < level.PagesY && state.Requests.size() < m_Desc.MaxPendingRequests; ++y)
                {
                    for (uint32_t x = 0; x < level.PagesX && state.Requests.size() < m_Desc.MaxPendingRequests; ++x)
                    {
                        VirtualTexturePageID page{handle, i - 1, x, y};
                        if (GetPageState(page) == VirtualTexturePageState::Unmapped)
                        {
                            RequestPage(page);
                        }
                    }
                }
            }
        }
        state.bSubmitted = true;
        ++state.Frame;
        state.Collect();
        VirtualTextureBinding binding;
        binding.PhysicalTexture = graph.RegisterExternalTexture("VT.Physical", state.Texture.get());
        binding.PageTable = graph.RegisterExternalBuffer("VT.PageTableUpdate", state.Pages.Buffer.get());
        binding.TextureInfo = graph.RegisterExternalBuffer("VT.TextureInfoUpdate", state.Info.Buffer.get());
        ProcessRequests();
        state.Stats.FrameRejectedCopies = 0;
        state.Stats.FrameUploadCount = 0;
        state.Stats.FrameUploadBytes = 0;
        SubmitCopies(graph, binding.PhysicalTexture, copies);
        SubmitUploads(graph, binding.PhysicalTexture);
        const bool writing = state.LastUpload || state.Pages.bInitial || !state.Pages.Dirty.empty() || !state.Info.Dirty.empty();
        state.OrderPreviousAccess(writing);
        auto* update = state.Pages.Update(graph, binding.PageTable);
        if (update && state.LastUpload)
        {
            graph.AddPassDependency(state.LastUpload, update);
        }
        state.LastUpload = nullptr;
        state.Stats.TotalUploads += state.Stats.FrameUploadCount;
        state.Stats.TotalUploadBytes += state.Stats.FrameUploadBytes;
        state.Stats.TotalEvictions += state.Stats.FrameEvictionCount;
        state.Stats.DeferredUploads += state.Uploads.size();
        state.Info.Update(graph, binding.TextureInfo);
        state.Binding = binding;
        return binding;
    }

    void VirtualTexture::EndFrame()
    {
        if (m_State)
        {
            for (auto& slot : m_State->Slots)
            {
                if (slot.State == VirtualTexturePageState::Uploading)
                {
                    slot.State = VirtualTexturePageState::Resident;
                }
            }
            if (auto* slot = m_State->Capture)
            {
                slot->Fence = slot->Buffer->GetTracker().GetLastAccessFence();
                slot->Frame = m_State->Frame;
                m_State->Capture = nullptr;
                m_State->FeedbackTarget = nullptr;
            }
            m_State->Graph = nullptr;
            m_State->Binding = {};
            m_State->bSubmitted = false;
        }
    }

    VirtualTextureStats VirtualTexture::GetStats() const
    {
        VirtualTextureStats stats;
        if (!m_State)
        {
            return stats;
        }
        const auto& state = *m_State;
        stats = state.Stats;
        stats.PendingRequestCount = uint32_t(state.Requests.size());
        for (const auto& [page, item] : state.Requests)
        {
            stats.LoadingPageCount += item.Status == VirtualTexturePageState::Loading;
        }
        stats.PendingUploadCount = uint32_t(state.Uploads.size());
        for (const auto& [page, data] : state.Uploads)
        {
            stats.UploadMemory += data.Data.size();
        }
        stats.LogicalTextureCount = m_Allocator.GetAllocationCount();
        stats.VirtualPageCount = m_Allocator.GetPageCount();
        stats.PhysicalPageCount = uint32_t(state.Slots.size());
        stats.FreePhysicalPageCount = uint32_t(state.FreeSlots.size());
        stats.UsedPhysicalPageCount = stats.PhysicalPageCount - stats.FreePhysicalPageCount;
        stats.ResidentPageCount = stats.UsedPhysicalPageCount - uint32_t(state.Retired.size());
        for (const auto& slot : state.Slots)
        {
            stats.LockedPageCount += slot.bPinned || slot.LockCount;
        }
        stats.PhysicalTextureMemory = uint64_t(m_Desc.PhysicalTextureWidth) * m_Desc.PhysicalTextureHeight *
            GFormatInfoMap.at(m_Desc.PixelFormat).BytesPerPixel;
        stats.PageTableMemory = state.Pages.Values.size() * sizeof(VirtualTexturePageEntry);
        stats.TextureInfoMemory = state.Info.Values.size() * sizeof(VirtualTextureInfo);
        return stats;
    }

    bool VirtualTexture::Validate() const
    {
        if (!m_Allocator.Validate() || !m_State)
        {
            return !m_State && !m_Allocator.GetPageCount();
        }
        const auto& state = *m_State;
        std::vector<uint32_t> resident(m_Desc.MaxAllocations);
        uint32_t reserved = 0;
        for (const auto& [page, request] : state.Requests)
        {
            if (page != request.Job.Page || GetPageIndex(page) == UINT32_MAX || IsPageResident(page) ||
                !state.Sources.contains(page.Texture) || (request.Status == VirtualTexturePageState::Loading && !request.Job.RequestId) ||
                (request.Status == VirtualTexturePageState::Ready && !request.ProduceGPU && !state.Uploads.contains(page)))
            {
                return false;
            }
        }
        for (const auto& [page, data] : state.Uploads)
        {
            if (GetPageIndex(page) == UINT32_MAX || !ValidPageData(data))
            {
                return false;
            }
        }
        for (const auto& [handle, producer] : state.Sources)
        {
            if (!IsValid(handle) || !producer)
            {
                return false;
            }
        }
        std::vector<bool> seen(state.Slots.size());
        for (auto i : state.FreeSlots)
        {
            if (i >= seen.size() || seen[i] || state.Slots[i].State != VirtualTexturePageState::Unmapped)
            {
                return false;
            }
            seen[i] = true;
        }
        for (auto [i, fence] : state.Retired)
        {
            if (i >= seen.size() || seen[i] || state.Slots[i].State != VirtualTexturePageState::Evicting)
            {
                return false;
            }
            seen[i] = true;
        }
        for (uint32_t i = 0; i < state.Pages.Values.size(); ++i)
        {
            auto entry = state.Pages.Values[i];
            if (!entry.IsResident())
            {
                continue;
            }
            auto slot = GetPhysicalPageInfo(entry.PhysicalPageIndex);
            if (!slot || seen[entry.PhysicalPageIndex] || GetPageIndex(slot->Page) != i || slot->Page.MipLevel != entry.MipLevel)
            {
                return false;
            }
            auto* allocation = GetAllocationInfo(slot->Page.Texture);
            if (!allocation || slot->bPinned != allocation->IsPinned(entry.MipLevel) ||
                (slot->State != VirtualTexturePageState::Resident && slot->State != VirtualTexturePageState::Uploading))
            {
                return false;
            }
            ++resident[slot->Page.Texture.Index];
            seen[entry.PhysicalPageIndex] = true;
        }
        uint32_t total = 0;
        for (uint32_t i = 0; i < state.Info.Values.size(); ++i)
        {
            const auto& info = state.Info.Values[i];
            const auto& slot = m_Allocator.m_Slots[i];
            if (slot.Handle.IsValid() != bool(info.Valid) || slot.ResidentPageCount != resident[i])
            {
                return false;
            }
            if (info.Valid)
            {
                if (slot.Handle.Generation != info.Generation || slot.BaseOffset != info.BaseOffset || slot.PageCount != info.PageCount)
                {
                    return false;
                }
                reserved += ReservedPages(slot);
                total += resident[i];
            }
        }
        const auto stats = GetStats();
        return reserved == state.Reserved && reserved <= state.Slots.size() && total == stats.ResidentPageCount &&
            stats.LoadingPageCount <= m_Desc.MaxLoadingRequests && stats.PendingRequestCount <= m_Desc.MaxPendingRequests &&
            std::find(seen.begin(), seen.end(), false) == seen.end();
    }
}
