#include "codec_common.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>

namespace lime {

namespace {

enum class FormatKind {
    Unknown,
    Exr,
    Dds,
};

inline uint8_t Float01ToByte(float x) {
    if (!std::isfinite(x) || x <= 0.0f) return 0;
    if (x >= 1.0f) return 255;
    int v = static_cast<int>(x * 255.0f + 0.5f);
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

inline float SanitizeNonNegative(float x) {
    if (!std::isfinite(x) || x <= 0.0f) return 0.0f;
    return x;
}

FormatKind DetectFormatByExtension(const wchar_t* path) {
    if (!path) return FormatKind::Unknown;
    const wchar_t* dot = wcsrchr(path, L'.');
    if (!dot) return FormatKind::Unknown;

    auto ieq = [](const wchar_t* a, const wchar_t* b) {
        while (*a && *b) {
            if (std::towlower(*a) != std::towlower(*b)) return false;
            ++a;
            ++b;
        }
        return *a == 0 && *b == 0;
    };

    if (ieq(dot, L".exr")) return FormatKind::Exr;
    if (ieq(dot, L".dds")) return FormatKind::Dds;
    return FormatKind::Unknown;
}

FormatKind DetectFormatFromPath(const wchar_t* path) {
    if (!path || !*path) return FormatKind::Unknown;

    HANDLE hFile = CreateFileW(
        path,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);

    if (hFile != INVALID_HANDLE_VALUE) {
        uint8_t magic[4] = {};
        DWORD bytesRead = 0;
        BOOL ok = ReadFile(hFile, magic, sizeof(magic), &bytesRead, nullptr);
        CloseHandle(hFile);

        if (ok && bytesRead == 4) {
            if (IsExrMagic(magic, 4)) return FormatKind::Exr;
            if (IsDdsMagic(magic, 4)) return FormatKind::Dds;
        }
    }

    return DetectFormatByExtension(path);
}

} // namespace

bool IsExrMagic(const uint8_t* data, size_t size) {
    return data != nullptr && size >= 4 &&
           data[0] == 0x76 && data[1] == 0x2F && data[2] == 0x31 && data[3] == 0x01;
}

bool IsDdsMagic(const uint8_t* data, size_t size) {
    return data != nullptr && size >= 4 &&
           data[0] == 'D' && data[1] == 'D' && data[2] == 'S' && data[3] == ' ';
}

float LinearToSrgb(float x) {
    if (!std::isfinite(x) || x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    if (x <= 0.0031308f) return x * 12.92f;
    return 1.055f * std::powf(x, 1.0f / 2.4f) - 0.055f;
}

void ConvertLinearRgbaFloatRowToPremulBgra8(
    const float* rgbaRow,
    uint8_t* dstBgraRow,
    int width,
    bool sourceHasAlpha,
    bool inputPremultiplied,
    bool& anyTransparent) {

    for (int x = 0; x < width; ++x) {
        const float r = SanitizeNonNegative(rgbaRow[x * 4 + 0]);
        const float g = SanitizeNonNegative(rgbaRow[x * 4 + 1]);
        const float b = SanitizeNonNegative(rgbaRow[x * 4 + 2]);
        uint8_t* dst = dstBgraRow + static_cast<size_t>(x) * 4;

        if (!sourceHasAlpha) {
            dst[0] = Float01ToByte(LinearToSrgb(b));
            dst[1] = Float01ToByte(LinearToSrgb(g));
            dst[2] = Float01ToByte(LinearToSrgb(r));
            dst[3] = 255;
            continue;
        }

        float a = rgbaRow[x * 4 + 3];
        if (!std::isfinite(a) || a <= 0.0f) {
            a = 0.0f;
        } else if (a > 1.0f) {
            a = 1.0f;
        }

        uint8_t outR = 0;
        uint8_t outG = 0;
        uint8_t outB = 0;
        uint8_t outA = 0;

        if (inputPremultiplied) {
            if (a > 1e-4f) {
                const float invA = 1.0f / a;
                const float rs = LinearToSrgb(r * invA);
                const float gs = LinearToSrgb(g * invA);
                const float bs = LinearToSrgb(b * invA);

                outA = Float01ToByte(a);
                outR = std::min(Float01ToByte(rs * a), outA);
                outG = std::min(Float01ToByte(gs * a), outA);
                outB = std::min(Float01ToByte(bs * a), outA);
            } else if (r > 0.0f || g > 0.0f || b > 0.0f) {
                // Emissive / additive glow with near-zero alpha: preserve visible glow
                // while maintaining strict premultiplied alpha invariant (B,G,R <= A).
                outR = Float01ToByte(LinearToSrgb(r));
                outG = Float01ToByte(LinearToSrgb(g));
                outB = Float01ToByte(LinearToSrgb(b));
                outA = std::max(outR, std::max(outG, outB));
            }
        } else {
            const float rs = LinearToSrgb(r);
            const float gs = LinearToSrgb(g);
            const float bs = LinearToSrgb(b);

            outA = Float01ToByte(a);
            outR = std::min(Float01ToByte(rs * a), outA);
            outG = std::min(Float01ToByte(gs * a), outA);
            outB = std::min(Float01ToByte(bs * a), outA);
        }

        if (outA < 255) {
            anyTransparent = true;
        }

        dst[0] = outB;
        dst[1] = outG;
        dst[2] = outR;
        dst[3] = outA;
    }
}

bool DownscalePremulBgraIfNeeded(DecodedImage& img, int maxExtent) {
    if (img.width <= 0 || img.height <= 0) return false;
    if (maxExtent <= 0 || (img.width <= maxExtent && img.height <= maxExtent)) {
        return true;
    }

    int dstW = img.width;
    int dstH = img.height;
    if (img.width >= img.height) {
        dstW = maxExtent;
        dstH = std::max(1, static_cast<int>(std::llround(
            static_cast<double>(img.height) * maxExtent / img.width)));
    } else {
        dstH = maxExtent;
        dstW = std::max(1, static_cast<int>(std::llround(
            static_cast<double>(img.width) * maxExtent / img.height)));
    }

    const int srcW = img.width;
    const int srcH = img.height;
    const uint8_t* src = img.bgra.data();

    std::vector<uint8_t> dst(static_cast<size_t>(dstW) * dstH * 4);
    const double scaleX = static_cast<double>(srcW) / dstW;
    const double scaleY = static_cast<double>(srcH) / dstH;
    bool anyTransparent = false;

    for (int dy = 0; dy < dstH; ++dy) {
        const double sy0 = dy * scaleY;
        const double sy1 = std::min(static_cast<double>(srcH), (dy + 1) * scaleY);
        const int iy0 = static_cast<int>(std::floor(sy0));
        const int iy1 = std::min(srcH - 1, static_cast<int>(std::ceil(sy1)) - 1);

        for (int dx = 0; dx < dstW; ++dx) {
            const double sx0 = dx * scaleX;
            const double sx1 = std::min(static_cast<double>(srcW), (dx + 1) * scaleX);
            const int ix0 = static_cast<int>(std::floor(sx0));
            const int ix1 = std::min(srcW - 1, static_cast<int>(std::ceil(sx1)) - 1);

            double sumB = 0.0;
            double sumG = 0.0;
            double sumR = 0.0;
            double sumA = 0.0;
            double totalWeight = 0.0;

            for (int sy = iy0; sy <= iy1; ++sy) {
                const double wy = std::min(sy1, static_cast<double>(sy + 1)) -
                                  std::max(sy0, static_cast<double>(sy));
                if (wy <= 0.0) continue;

                const uint8_t* srcRow = src + static_cast<size_t>(sy) * srcW * 4;
                for (int sx = ix0; sx <= ix1; ++sx) {
                    const double wx = std::min(sx1, static_cast<double>(sx + 1)) -
                                      std::max(sx0, static_cast<double>(sx));
                    if (wx <= 0.0) continue;

                    const double w = wx * wy;
                    const uint8_t* p = srcRow + static_cast<size_t>(sx) * 4;
                    sumB += p[0] * w;
                    sumG += p[1] * w;
                    sumR += p[2] * w;
                    sumA += p[3] * w;
                    totalWeight += w;
                }
            }

            uint8_t* out = dst.data() + (static_cast<size_t>(dy) * dstW + dx) * 4;
            if (totalWeight > 0.0) {
                auto roundByte = [&](double val) -> uint8_t {
                    int iv = static_cast<int>(val / totalWeight + 0.5);
                    if (iv < 0) return 0;
                    if (iv > 255) return 255;
                    return static_cast<uint8_t>(iv);
                };

                const uint8_t a = roundByte(sumA);
                const uint8_t b = std::min(roundByte(sumB), a);
                const uint8_t g = std::min(roundByte(sumG), a);
                const uint8_t r = std::min(roundByte(sumR), a);
                if (a < 255) anyTransparent = true;

                out[0] = b;
                out[1] = g;
                out[2] = r;
                out[3] = a;
            } else {
                out[0] = out[1] = out[2] = out[3] = 0;
                anyTransparent = true;
            }
        }
    }

    img.bgra = std::move(dst);
    img.width = dstW;
    img.height = dstH;
    img.hasAlpha = anyTransparent;
    return true;
}

bool GetImageInfoFromPath(const wchar_t* path, int& outWidth, int& outHeight) {
    outWidth = 0;
    outHeight = 0;
    switch (DetectFormatFromPath(path)) {
        case FormatKind::Exr:
            return GetExrInfoFromPath(path, outWidth, outHeight);
        case FormatKind::Dds:
            return GetDdsInfoFromPath(path, outWidth, outHeight);
        default:
            return false;
    }
}

bool DecodeImageFromPath(const wchar_t* path, int maxExtent, DecodedImage& outImage) {
    switch (DetectFormatFromPath(path)) {
        case FormatKind::Exr:
            return DecodeExrFromPath(path, maxExtent, outImage);
        case FormatKind::Dds:
            return DecodeDdsFromPath(path, maxExtent, outImage);
        default:
            return false;
    }
}

bool DecodeImageFromMemory(const uint8_t* data, size_t size, int maxExtent, DecodedImage& outImage) {
    if (!data || size < 4) return false;
    if (IsExrMagic(data, size)) {
        return DecodeExrFromMemory(data, size, maxExtent, outImage);
    }
    if (IsDdsMagic(data, size)) {
        return DecodeDdsFromMemory(data, size, maxExtent, outImage);
    }
    return false;
}

} // namespace lime
