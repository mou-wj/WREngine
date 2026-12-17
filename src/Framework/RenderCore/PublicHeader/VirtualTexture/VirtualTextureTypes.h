#pragma once
#include "RHIDefine.h"
#include <cstdint>
#include <functional>

namespace RenderCore
{
    enum class VirtualTextureResidencyMode { Resident, Streaming };
    enum class VirtualTextureAddressMode { Clamp, Repeat, Mirror };
    enum class VirtualTexturePageState { Unmapped, Requested, Loading, Ready, Uploading, Resident, Evicting, Failed };

    struct VirtualTextureDesc
    {
        uint32_t PhysicalTextureWidth = 2048;
        uint32_t PhysicalTextureHeight = 2048;
        RHI::ERHIFormat PixelFormat = RHI::ERHIFormat::R8G8B8A8_UNorm;
        uint32_t TileSize = 128;
        uint32_t BorderSize = 4;
        uint32_t MaxVirtualPages = 65536;
        uint32_t MaxAllocations = 1024;
        uint32_t MaxPendingRequests = 1024;
        uint32_t MaxLoadingRequests = 32;
        uint32_t RequestTimeoutFrames = 120;
        uint32_t MaxRetries = 2;
        uint32_t MaxRequestsPerFrame = 64;
        uint32_t MaxUploadsPerFrame = 32;
        uint32_t MaxUploadBytesPerFrame = 8 << 20;
        uint32_t FeedbackCapacity = 4096;
        uint32_t FeedbackDownsampleFactor = 4;
        uint32_t EvictionProtectionFrames = 3;
        bool bEnableFeedback = false;
        bool bEnablePageEviction = true;
        bool bAllowResidentImport = false;
        std::string DebugName = "VirtualTexture";
    };

    struct VirtualTextureHandle
    {
        uint32_t Index = UINT32_MAX;
        uint32_t Generation = 0;
        uint64_t Owner = 0;
        bool IsValid() const { return Index != UINT32_MAX && Generation && Owner; }
        bool operator==(const VirtualTextureHandle&) const = default;
    };

    struct VirtualTextureProducerHandle
    {
        uint64_t Owner = 0;
        uint64_t Id = 0;
        bool IsValid() const { return Owner && Id; }
        bool operator==(const VirtualTextureProducerHandle&) const = default;
    };

    struct VirtualTexturePageID
    {
        VirtualTextureHandle Texture;
        uint32_t MipLevel = 0;
        uint32_t PageX = 0;
        uint32_t PageY = 0;
        bool operator==(const VirtualTexturePageID&) const = default;
    };

    struct VirtualTextureAllocationDesc
    {
        uint32_t Width = 0;
        uint32_t Height = 0;
        uint32_t MipCount = 0;
        VirtualTextureAddressMode AddressMode = VirtualTextureAddressMode::Clamp;
        VirtualTextureResidencyMode ResidencyMode = VirtualTextureResidencyMode::Streaming;
        uint32_t Priority = 0;
        VirtualTextureProducerHandle ProducerHandle;
        bool bPinLowestMip = true;
        std::string DebugName;
    };

    struct VirtualTextureMip
    {
        uint32_t Width, Height, PagesX, PagesY, Offset;
    };

    struct VirtualTextureAllocation
    {
        VirtualTextureHandle Handle;
        VirtualTextureAllocationDesc Desc;
        uint32_t BaseOffset = 0;
        uint32_t PageCount = 0;
        uint32_t ResidentPageCount = 0;
        std::vector<VirtualTextureMip> Mips;

        bool IsPinned(uint32_t mip) const
        {
            return Desc.ResidencyMode == VirtualTextureResidencyMode::Resident || (Desc.bPinLowestMip && mip + 1 == Desc.MipCount);
        }
    };

    struct VirtualTexturePageDesc
    {
        VirtualTexturePageID Page;
        uint32_t PhysicalPageIndex = UINT32_MAX;
        uint32_t PixelX = 0, PixelY = 0;
        uint64_t LastAccessFrame = 0, LastUpdateFrame = 0;
        uint32_t LockCount = 0;
        VirtualTexturePageState State = VirtualTexturePageState::Unmapped;
        bool bPinned = false;
    };

    struct VirtualTexturePageEntry
    {
        uint32_t PhysicalPageIndex = UINT32_MAX;
        uint32_t MipLevel = 0;
        bool IsResident() const { return PhysicalPageIndex != UINT32_MAX; }
    };

    struct VirtualTexturePageRequest
    {
        VirtualTexturePageID Page;
        uint32_t Priority = 0;
        uint64_t RequestId = 0;
    };

    struct VirtualTexturePageData
    {
        uint32_t Width = 0, Height = 0, RowPitch = 0;
        RHI::ERHIFormat PixelFormat = RHI::ERHIFormat::Unknown;
        std::vector<uint8_t> Data;
    };

    class RenderGraphTexture;
    class RenderGraphBuffer;

    struct VirtualTextureBinding
    {
        RenderGraphTexture* PhysicalTexture = nullptr;
        RenderGraphBuffer* PageTable = nullptr;
        RenderGraphBuffer* TextureInfo = nullptr;
    };

    struct VirtualTextureStats
    {
        uint32_t LogicalTextureCount = 0, VirtualPageCount = 0;
        uint32_t PhysicalPageCount = 0, UsedPhysicalPageCount = 0, FreePhysicalPageCount = 0;
        uint32_t ResidentPageCount = 0, LockedPageCount = 0;
        uint32_t PendingRequestCount = 0, LoadingPageCount = 0, PendingUploadCount = 0;
        uint32_t FrameRequestCount = 0, FrameUniqueRequestCount = 0, FrameUploadCount = 0;
        uint32_t FrameRejectedCopies = 0;
        uint64_t FrameFeedbackCount = 0, FrameFeedbackOverflowCount = 0;
        uint64_t TotalRequests = 0, TotalUploads = 0, TotalUploadBytes = 0, TotalEvictions = 0;
        uint64_t DeferredUploads = 0, BusyFeedbackFrames = 0;
        uint32_t FrameEvictionCount = 0, FramePageFaultCount = 0;
        uint64_t FrameUploadBytes = 0, FeedbackCount = 0, FeedbackOverflowCount = 0, FailedRequestCount = 0;
        uint64_t PhysicalTextureMemory = 0, PageTableMemory = 0, TextureInfoMemory = 0, FeedbackMemory = 0, UploadMemory = 0;
        float PageHitRate = 0;
    };
}

template<> struct std::hash<RenderCore::VirtualTextureHandle>
{
    size_t operator()(const RenderCore::VirtualTextureHandle& handle) const noexcept
    {
        size_t seed = handle.Index;
        HashCombine(seed, handle.Generation);
        HashCombine(seed, handle.Owner);
        return seed;
    }
};

template<> struct std::hash<RenderCore::VirtualTexturePageID>
{
    size_t operator()(const RenderCore::VirtualTexturePageID& page) const noexcept
    {
        size_t seed = std::hash<RenderCore::VirtualTextureHandle>{}(page.Texture);
        HashCombine(seed, page.MipLevel);
        HashCombine(seed, page.PageX);
        HashCombine(seed, page.PageY);
        return seed;
    }
};
