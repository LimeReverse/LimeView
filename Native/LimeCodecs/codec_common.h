#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lime {

constexpr int kMaxDimension = 65536;
constexpr uint64_t kMaxPixels = 256ULL * 1024ULL * 1024ULL; // 256M pixels (~1 GB BGRA8888 max)

struct DecodedImage {
    std::vector<uint8_t> bgra; // tightly packed BGRA8888, premultiplied alpha (B,G,R <= A)
    int width = 0;
    int height = 0;
    bool hasAlpha = false;     // true if any pixel has A < 255
};

// Magic header checks
bool IsExrMagic(const uint8_t* data, size_t size);
bool IsDdsMagic(const uint8_t* data, size_t size);

// Scene-linear float [0, 1] -> sRGB OETF [0, 1] (clamps NaN/Inf/negative to 0, >1 to 1)
float LinearToSrgb(float x);

// Converts a row of RGBA float32 pixels to tightly packed premultiplied BGRA8888.
// When inputPremultiplied is true (OpenEXR), unpremultiplies by A before sRGB OETF,
// then premultiplies in sRGB space; emissive pixels (A <= 1e-4 && max(RGB) > 0) keep
// their sRGB color with A = max(R_srgb, G_srgb, B_srgb) so B,G,R <= A always holds.
void ConvertLinearRgbaFloatRowToPremulBgra8(
    const float* rgbaRow,
    uint8_t* dstBgraRow,
    int width,
    bool sourceHasAlpha,
    bool inputPremultiplied,
    bool& anyTransparent);

// Area-box downscale of premultiplied BGRA8888 image when maxExtent > 0 and max(w, h) > maxExtent.
bool DownscalePremulBgraIfNeeded(DecodedImage& img, int maxExtent);

// Format-specific decoders (implemented in exr_decoder.cpp and dds_decoder.cpp)
bool GetExrInfoFromPath(const wchar_t* path, int& outWidth, int& outHeight);
bool DecodeExrFromPath(const wchar_t* path, int maxExtent, DecodedImage& outImage);
bool DecodeExrFromMemory(const uint8_t* data, size_t size, int maxExtent, DecodedImage& outImage);

bool GetDdsInfoFromPath(const wchar_t* path, int& outWidth, int& outHeight);
bool DecodeDdsFromPath(const wchar_t* path, int maxExtent, DecodedImage& outImage);
bool DecodeDdsFromMemory(const uint8_t* data, size_t size, int maxExtent, DecodedImage& outImage);

// Unified dispatchers (magic-byte detection with extension fallback)
bool GetImageInfoFromPath(const wchar_t* path, int& outWidth, int& outHeight);
bool DecodeImageFromPath(const wchar_t* path, int maxExtent, DecodedImage& outImage);
bool DecodeImageFromMemory(const uint8_t* data, size_t size, int maxExtent, DecodedImage& outImage);

} // namespace lime
