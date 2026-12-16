#include "VirtualTexture/VirtualTextureUpload.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace RenderCore
{
    bool VirtualTextureUpload::ValidateBlocks(VirtualTextureBlockFormat format, uint32_t tile, uint32_t border,
        uint32_t pitch, size_t bytes)
    {
        const auto side = uint64_t(tile) + 2ull * border;
        const uint32_t block = format == VirtualTextureBlockFormat::BC1 || format == VirtualTextureBlockFormat::BC4 ? 8 : 16;
        return tile && tile % 4 == 0 && border % 4 == 0 && pitch % block == 0 &&
            side / 4 * block <= pitch && bytes >= side / 4 * pitch;
    }

    bool VirtualTextureUpload::ValidateImage(const VirtualTexturePageData& image)
    {
        auto it = RHI::GFormatInfoMap.find(image.PixelFormat);
        if (!image.Width || !image.Height || it == RHI::GFormatInfoMap.end() || it->second.bIsDepth || !it->second.BytesPerPixel)
        {
            return false;
        }
        const uint64_t row = uint64_t(image.Width) * it->second.BytesPerPixel;
        return image.RowPitch >= row && uint64_t(image.RowPitch) * (image.Height - 1) + row <= image.Data.size();
    }

    static uint32_t AddressPixel(int64_t pixel, uint32_t size, VirtualTextureAddressMode mode)
    {
        if (mode == VirtualTextureAddressMode::Clamp)
        {
            return uint32_t(std::clamp<int64_t>(pixel, 0, size - 1));
        }
        const int64_t period = mode == VirtualTextureAddressMode::Repeat ? size : 2ll * size;
        pixel = (pixel % period + period) % period;
        return uint32_t(pixel < size ? pixel : period - 1 - pixel);
    }

    bool VirtualTextureUpload::ExtractPage(const VirtualTexturePageData& image, uint32_t tile, uint32_t border,
        VirtualTextureAddressMode mode, uint32_t x, uint32_t y, VirtualTexturePageData& page)
    {
        if (!ValidateImage(image) || !tile || uint64_t(tile) + 2ull * border > 16384 ||
            uint64_t(x) * tile >= image.Width || uint64_t(y) * tile >= image.Height)
        {
            return false;
        }
        const uint32_t side = tile + 2 * border;
        const uint32_t bytes = RHI::GFormatInfoMap.at(image.PixelFormat).BytesPerPixel;
        VirtualTexturePageData result{side, side, side * bytes, image.PixelFormat};
        result.Data.resize(size_t(result.RowPitch) * side);
        for (uint32_t j = 0; j < side; ++j)
        {
            const auto sy = AddressPixel(int64_t(y) * tile + j - border, image.Height, mode);
            const auto* row = image.Data.data() + size_t(sy) * image.RowPitch;
            for (uint32_t i = 0; i < side; ++i)
            {
                const auto sx = AddressPixel(int64_t(x) * tile + i - border, image.Width, mode);
                std::memcpy(result.Data.data() + size_t(j) * result.RowPitch + i * bytes, row + sx * bytes, bytes);
            }
        }
        page = std::move(result);
        return true;
    }

    static double Decode(uint8_t value, bool srgb)
    {
        const double c = value / 255.0;
        return !srgb ? c : (c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
    }

    static uint8_t Encode(double c, bool srgb)
    {
        if (srgb)
        {
            c = c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
        }
        return uint8_t(std::lround(std::clamp(c, 0.0, 1.0) * 255));
    }

    bool VirtualTextureUpload::GenerateMips(std::vector<VirtualTexturePageData>& images, uint32_t count)
    {
        if (images.empty() || count < images.size() || count > uint32_t(std::bit_width(std::max(images[0].Width, images[0].Height))))
        {
            return false;
        }
        const auto format = images.front().PixelFormat;
        for (uint32_t i = 0; i < images.size(); ++i)
        {
            const auto& image = images[i];
            if (!ValidateImage(image) || image.PixelFormat != format || image.Width != std::max(1u, images[0].Width >> i) ||
                image.Height != std::max(1u, images[0].Height >> i))
            {
                return false;
            }
        }
        const auto& info = RHI::GFormatInfoMap.at(format);
        const uint32_t bytes = info.BytesPerPixel;
        if (count > images.size() && (info.bIsFloat || bytes != info.NumComponents || bytes > 4))
        {
            return false;
        }
        while (images.size() < count)
        {
            const auto& src = images.back();
            const uint32_t w = std::max(1u, src.Width / 2);
            const uint32_t h = std::max(1u, src.Height / 2);
            VirtualTexturePageData dst{w, h, w * bytes, format};
            dst.Data.resize(size_t(dst.RowPitch) * h);
            // Area filtering retains odd last rows/columns in NPOT levels.
            const double dx = double(src.Width) / w, dy = double(src.Height) / h;
            for (uint32_t y = 0; y < h; ++y)
            {
                for (uint32_t x = 0; x < w; ++x)
                {
                    double sum[4]{};
                    const double x0 = x * dx, y0 = y * dy;
                    const double x1 = std::min(double(src.Width), (x + 1) * dx);
                    const double y1 = std::min(double(src.Height), (y + 1) * dy);
                    for (uint32_t j = uint32_t(y0); j < y1; ++j)
                    {
                        for (uint32_t i = uint32_t(x0); i < x1; ++i)
                        {
                            const double weight = (std::min(i + 1.0, x1) - std::max(double(i), x0)) *
                                (std::min(j + 1.0, y1) - std::max(double(j), y0));
                            auto* pixel = src.Data.data() + size_t(j) * src.RowPitch + i * bytes;
                            for (uint32_t c = 0; c < bytes; ++c)
                            {
                                sum[c] += weight * Decode(pixel[c], info.bIsSRGB && c < 3);
                            }
                        }
                    }
                    for (uint32_t c = 0; c < bytes; ++c)
                    {
                        dst.Data[size_t(y) * dst.RowPitch + x * bytes + c] = Encode(sum[c] / (dx * dy), info.bIsSRGB && c < 3);
                    }
                }
            }
            images.push_back(std::move(dst));
        }
        return true;
    }
}
