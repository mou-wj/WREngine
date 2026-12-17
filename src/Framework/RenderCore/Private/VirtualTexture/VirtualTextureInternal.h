#pragma once
#include "VirtualTexture/VirtualTexture.h"
#include "RenderGraphBuilder.h"
#include "ShaderParameter.h"
#include "RHIApi.h"
#include <set>
#include <unordered_set>

namespace RenderCore
{
    struct VirtualTextureInfo
    {
        uint32_t Width, Height, MipCount, BaseOffset;
        uint32_t AddressMode, Generation, Valid, PageCount;
    };
    static_assert(sizeof(VirtualTextureInfo) == 32 && sizeof(VirtualTexturePageEntry) == 8);

    template<class T> struct VirtualTextureTable
    {
        std::unique_ptr<RenderBuffer> Buffer;
        std::vector<T> Values;
        std::set<uint32_t> Dirty;
        bool bInitial = true;

        void Set(uint32_t index, T value)
        {
            Values[index] = value;
            if (!bInitial)
            {
                Dirty.insert(index);
            }
        }

        RenderGraphPass* Update(RenderGraphBuilder& graph, RenderGraphBufferRef target);
    };

    struct VirtualTexture::State
    {
        struct FeedbackSlot
        {
            std::unique_ptr<RenderBuffer> Buffer;
            RHI::RHIFence Fence;
            uint64_t Frame = 0;
            void* Mapped = nullptr;
        };
        std::vector<FeedbackSlot> Feedback;
        FeedbackSlot* Capture = nullptr;
        uint32_t NextFeedback = 0;
        uint64_t Received = 0, Overflowed = 0;
        RenderGraphPass* LastUpload = nullptr;
        RenderGraphBuffer* FeedbackTarget = nullptr;
        RenderGraphBuilder* Graph = nullptr;
        VirtualTextureBinding Binding;
        RHI::RHISamplerSP Linear;
        std::unique_ptr<RenderTexture> Texture;
        VirtualTextureTable<VirtualTexturePageEntry> Pages;
        VirtualTextureTable<VirtualTextureInfo> Info;
        std::vector<VirtualTexturePageDesc> Slots;
        std::vector<uint32_t> FreeSlots;
        std::vector<std::pair<uint32_t, RHI::RHIFence>> Retired;
        std::unordered_map<VirtualTexturePageID, VirtualTexturePageData> Uploads;
        uint32_t Side = 0, Columns = 0, Reserved = 0;
        struct Request
        {
            VirtualTexturePageRequest Job;
            uint64_t Queued = 0, Started = 0;
            uint32_t Retries = 0;
            uint64_t Score = 0;
            VirtualTexturePageState Status = VirtualTexturePageState::Requested;
            std::function<RenderGraphTexture*(RenderGraphBuilder&)> ProduceGPU;
        };
        std::unordered_map<uint64_t, std::shared_ptr<IVirtualTextureProducer>> Producers;
        std::unordered_map<VirtualTextureHandle, std::shared_ptr<IVirtualTextureProducer>> Sources;
        std::unordered_map<VirtualTexturePageID, Request> Requests;
        std::unordered_set<VirtualTexturePageID> Failed;
        uint64_t NextProducer = 1;
        uint32_t RequestsReceived = 0, Unique = 0, Misses = 0;
        VirtualTextureStats Stats;
        uint64_t Frame = 0;
        bool bSubmitted = false;

        static bool Completed(RHI::RHIFence fence);
        static std::unique_ptr<RenderBuffer> CreateBuffer(uint32_t bytes, const char* name, bool writable = false);
        void Collect();
        static void Order(RHI::EQueueType dst, RHI::EQueueType src, uint64_t value);
        void OrderPreviousAccess(bool writing) const;
        void Retire(uint32_t slot);
    };
}
