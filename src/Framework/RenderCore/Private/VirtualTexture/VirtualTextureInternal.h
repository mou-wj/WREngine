#pragma once
#include "VirtualTexture/VirtualTexture.h"
#include "RenderGraphBuilder.h"
#include "ShaderParameter.h"
#include "RHIApi.h"
#include <set>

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

        void Update(RenderGraphBuilder& graph, RenderGraphBufferRef target);
    };

    struct VirtualTexture::State
    {
        std::unique_ptr<RenderTexture> Texture;
        VirtualTextureTable<VirtualTexturePageEntry> Pages;
        VirtualTextureTable<VirtualTextureInfo> Info;
        std::vector<VirtualTexturePageDesc> Slots;
        std::vector<uint32_t> FreeSlots;
        std::vector<std::pair<uint32_t, RHI::RHIFence>> Retired;
        std::unordered_map<VirtualTexturePageID, VirtualTexturePageData> Uploads;
        uint32_t Side = 0, Columns = 0, Reserved = 0;
        VirtualTextureStats Stats;
        uint64_t Frame = 0;
        bool bSubmitted = false;

        static bool Completed(RHI::RHIFence fence);
        static std::unique_ptr<RenderBuffer> CreateBuffer(uint32_t bytes, const char* name, bool writable = false);
        void Collect();
        void Retire(uint32_t slot);
    };
}
