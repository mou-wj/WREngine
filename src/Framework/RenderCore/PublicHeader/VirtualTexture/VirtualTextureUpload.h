#pragma once
#include "VirtualTextureTypes.h"
#include <span>

namespace RenderCore
{
    // Source is a graph texture, including an external RenderTexture registered by its owner.
    struct VirtualTexturePageCopy
    {
        VirtualTexturePageID Page;
        RenderGraphTexture* Source = nullptr;
        uint32_t X = 0, Y = 0, Mip = 0;
    };

    struct VirtualTextureRegion
    {
        uint32_t X, Y, Width, Height;
    };

    enum class VirtualTextureBlockFormat { BC1, BC3, BC4, BC5, BC7 };

    struct RENDERCORE_API VirtualTextureUpload
    {
        static bool ValidateBlocks(VirtualTextureBlockFormat format, uint32_t tile, uint32_t border, uint32_t pitch, size_t bytes);
        static bool ValidateImage(const VirtualTexturePageData& image);
        static bool GenerateMips(std::vector<VirtualTexturePageData>& images, uint32_t count);
        static bool ExtractPage(const VirtualTexturePageData& image, uint32_t tile, uint32_t border,
            VirtualTextureAddressMode mode, uint32_t x, uint32_t y, VirtualTexturePageData& page);
    };
}
