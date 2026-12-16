#include "TestBase.h"
#include "VirtualTexture/VirtualTexture.h"
#include <iostream>
#include <random>
#include <stdexcept>
#include <unordered_set>

namespace Test
{
    using namespace RenderCore;

    static void VerifyVT(bool ok, const char* message)
    {
        if (!ok)
        {
            throw std::runtime_error(message);
        }
    }

    class VirtualTextureTest : public TestBase
    {
    public:
        void Setup() override {}
        void Teardown() override {}

        void Run() override
        {
            VirtualTextureDesc config;
            config.MaxVirtualPages = 64;
            config.MaxAllocations = 16;
            VirtualTextureAllocator a, b;
            VerifyVT(a.Initialize(config) && b.Initialize(config), "init");
            auto h = a.Allocate({257, 129});
            const auto* allocation = a.GetAllocation(h);
            VerifyVT(allocation && allocation->Mips.size() == 9 && allocation->PageCount == 14, "NPOT chain");
            std::unordered_set<uint32_t> indices;
            for (uint32_t i = 0; i < 9; ++i)
            {
                const auto& mip = allocation->Mips[i];
                for (uint32_t y = 0; y < mip.PagesY; ++y)
                {
                    for (uint32_t x = 0; x < mip.PagesX; ++x)
                    {
                        const auto index = a.GetPageIndex({h, i, x, y});
                        VerifyVT(index < 14 && indices.insert(index).second, "unique address");
                    }
                }
            }
            VerifyVT(a.GetPageIndex({h, 0, 3, 0}) == UINT32_MAX && a.GetPageIndex({h, 9}) == UINT32_MAX, "bounds");
            VerifyVT(!b.IsValid(h) && !a.IsValid(b.Allocate({1, 1})), "foreign owner");
            auto mid = a.Allocate({1, 1});
            auto tail = a.Allocate({128 * 49, 1, 1});
            VerifyVT(tail.IsValid() && !a.Allocate({1, 1}).IsValid(), "capacity");
            VerifyVT(a.Free(h) && !a.Free(h) && a.Free(tail) && a.Free(mid), "free");
            auto full = a.Allocate({128 * 64, 1, 1});
            VerifyVT(a.GetPageIndex({full}) == 0 && full.Index == mid.Index && !a.IsValid(mid), "coalesce and reuse");
            VerifyVT(a.Initialize(config) && !a.IsValid(full), "reset");
            VerifyVT(!a.Allocate({UINT32_MAX, UINT32_MAX}).IsValid() && !a.Allocate({1, 1, 2}).IsValid(), "overflow");

            std::mt19937 rng(73);
            std::vector<VirtualTextureHandle> active;
            for (int i = 0; i < 5000; ++i)
            {
                if (active.empty() || rng() % 2)
                {
                    auto handle = a.Allocate({1u + uint32_t(rng() % 512), 1u + uint32_t(rng() % 256), 1});
                    if (handle.IsValid())
                    {
                        active.push_back(handle);
                    }
                }
                else
                {
                    auto it = active.begin() + rng() % active.size();
                    VerifyVT(a.Free(*it), "random free");
                    active.erase(it);
                }
                VerifyVT(a.Validate(), "ranges cover address space");
            }
            VirtualTexturePageData row{5, 1, 8, RHI::ERHIFormat::R8_UNorm, {1, 2, 3, 4, 5, 0, 0, 0}};
            VirtualTexturePageData page;
            for (auto mode : {VirtualTextureAddressMode::Clamp, VirtualTextureAddressMode::Repeat, VirtualTextureAddressMode::Mirror})
            {
                VerifyVT(VirtualTextureUpload::ExtractPage(row, 4, 1, mode, 0, 0, page), "split");
                VerifyVT(page.Data[0] == (mode == VirtualTextureAddressMode::Repeat ? 5 : 1) && page.Data[5] == 5, "border");
                VerifyVT(VirtualTextureUpload::ExtractPage(row, 4, 1, mode, 1, 0, page), "partial page");
                auto last = mode == VirtualTextureAddressMode::Repeat ? 2 : (mode == VirtualTextureAddressMode::Mirror ? 4 : 5);
                VerifyVT(page.Data[0] == 4 && page.Data[1] == 5 && page.Data[3] == last, "address mode");
            }
            std::vector<VirtualTexturePageData> images{{2, 1, 8, RHI::ERHIFormat::R8G8B8A8_SRGB, {0,0,0,0,255,255,255,255}}};
            VerifyVT(VirtualTextureUpload::GenerateMips(images, 2) && images[1].Data[0] == 188 && images[1].Data[3] == 128, "linear filtering");
            images = {row};
            VerifyVT(VirtualTextureUpload::GenerateMips(images, 3) && images[2].Data[0] == 3, "odd width");
            VerifyVT(VirtualTextureUpload::ValidateBlocks(VirtualTextureBlockFormat::BC1, 128, 4, 272, 9248) &&
                !VirtualTextureUpload::ValidateBlocks(VirtualTextureBlockFormat::BC7, 128, 4, 272, 9248) &&
                !VirtualTextureUpload::ValidateBlocks(VirtualTextureBlockFormat::BC5, 128, 1, 544, 18496), "blocks");
            std::cout << "VT_ALLOCATOR_OK" << std::endl;
        }
    };
    REGISTER_RENDER_TEST("VirtualTextureTest", VirtualTextureTest);
}
