#include "codec_common.h"

#include <DirectXTex.h>

#include <algorithm>
#include <cstring>

namespace lime {

namespace {

bool IsFloatDxgiFormat(DXGI_FORMAT fmt) {
    switch (fmt) {
        case DXGI_FORMAT_R32G32B32A32_FLOAT:
        case DXGI_FORMAT_R32G32B32_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R32G32_FLOAT:
        case DXGI_FORMAT_R11G11B10_FLOAT:
        case DXGI_FORMAT_R16_FLOAT:
        case DXGI_FORMAT_R32_FLOAT:
        case DXGI_FORMAT_R9G9B9E5_SHAREDEXP:
        case DXGI_FORMAT_BC6H_UF16:
        case DXGI_FORMAT_BC6H_SF16:
            return true;
        default:
            return false;
    }
}

bool DecodeDdsScratchImage(const DirectX::ScratchImage& loaded, int maxExtent, DecodedImage& outImage) {
    const DirectX::Image* baseImg = loaded.GetImage(0, 0, 0);
    if (!baseImg || !baseImg->pixels) return false;

    if (baseImg->width == 0 || baseImg->height == 0 ||
        baseImg->width > static_cast<size_t>(kMaxDimension) ||
        baseImg->height > static_cast<size_t>(kMaxDimension)) {
        return false;
    }
    const uint64_t totalPixels =
        static_cast<uint64_t>(baseImg->width) * static_cast<uint64_t>(baseImg->height);
    if (totalPixels > kMaxPixels) {
        return false;
    }

    DirectX::Image view = *baseImg;
    if (DirectX::IsTypeless(view.format)) {
        DXGI_FORMAT resolved = DirectX::MakeTypelessUNORM(view.format);
        if (DirectX::IsTypeless(resolved)) {
            resolved = DirectX::MakeTypelessFLOAT(view.format);
        }
        view.format = resolved;
    }

    DirectX::ScratchImage stage1;
    const DirectX::Image* cur = &view;

    if (DirectX::IsPlanar(cur->format)) {
        if (FAILED(DirectX::ConvertToSinglePlane(*cur, stage1))) {
            return false;
        }
        cur = stage1.GetImage(0, 0, 0);
        if (!cur || !cur->pixels) return false;
    }

    const bool sourceHasAlpha = DirectX::HasAlpha(cur->format);
    const bool sourceIsHdr = IsFloatDxgiFormat(cur->format);

    DirectX::ScratchImage stage2;
    if (DirectX::IsCompressed(cur->format)) {
        // DXGI_FORMAT_UNKNOWN preserves _SRGB vs UNORM vs FLOAT accurately (e.g., BC7_UNORM_SRGB -> R8G8B8A8_UNORM_SRGB,
        // BC7_UNORM -> R8G8B8A8_UNORM, BC6H -> R16G16B16A16_FLOAT).
        if (FAILED(DirectX::Decompress(*cur, DXGI_FORMAT_UNKNOWN, stage2))) {
            return false;
        }
        cur = stage2.GetImage(0, 0, 0);
        if (!cur || !cur->pixels) return false;
    }

    const int width = static_cast<int>(cur->width);
    const int height = static_cast<int>(cur->height);

    outImage.width = width;
    outImage.height = height;
    outImage.bgra.resize(static_cast<size_t>(width) * height * 4);
    bool anyTransparent = false;

    if (sourceIsHdr || IsFloatDxgiFormat(cur->format)) {
        DirectX::ScratchImage fltStage;
        if (cur->format != DXGI_FORMAT_R32G32B32A32_FLOAT) {
            if (FAILED(DirectX::Convert(
                    *cur,
                    DXGI_FORMAT_R32G32B32A32_FLOAT,
                    DirectX::TEX_FILTER_DEFAULT,
                    DirectX::TEX_THRESHOLD_DEFAULT,
                    fltStage))) {
                return false;
            }
            cur = fltStage.GetImage(0, 0, 0);
            if (!cur || !cur->pixels) return false;
        }

        for (int y = 0; y < height; ++y) {
            const auto* srcRow = reinterpret_cast<const float*>(cur->pixels + static_cast<size_t>(y) * cur->rowPitch);
            uint8_t* dstRow = outImage.bgra.data() + static_cast<size_t>(y) * width * 4;
            ConvertLinearRgbaFloatRowToPremulBgra8(
                srcRow,
                dstRow,
                width,
                sourceHasAlpha,
                /*inputPremultiplied=*/false,
                anyTransparent);
        }
    } else {
        // Match sRGB-ness of the source format so DirectXTex does NOT apply unintended
        // sRGB->linear or linear->sRGB gamma shifts on UNORM / UNORM_SRGB textures!
        const DXGI_FORMAT targetFmt = DirectX::IsSRGB(cur->format)
            ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB
            : DXGI_FORMAT_B8G8R8A8_UNORM;

        DirectX::ScratchImage bgraStage;
        if (cur->format != targetFmt) {
            if (FAILED(DirectX::Convert(
                    *cur,
                    targetFmt,
                    DirectX::TEX_FILTER_DEFAULT,
                    DirectX::TEX_THRESHOLD_DEFAULT,
                    bgraStage))) {
                return false;
            }
            cur = bgraStage.GetImage(0, 0, 0);
            if (!cur || !cur->pixels) return false;
        }

        for (int y = 0; y < height; ++y) {
            const uint8_t* srcRow = cur->pixels + static_cast<size_t>(y) * cur->rowPitch;
            uint8_t* dstRow = outImage.bgra.data() + static_cast<size_t>(y) * width * 4;

            if (!sourceHasAlpha) {
                for (int x = 0; x < width; ++x) {
                    dstRow[x * 4 + 0] = srcRow[x * 4 + 0];
                    dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
                    dstRow[x * 4 + 2] = srcRow[x * 4 + 2];
                    dstRow[x * 4 + 3] = 255;
                }
            } else {
                for (int x = 0; x < width; ++x) {
                    const uint8_t b = srcRow[x * 4 + 0];
                    const uint8_t g = srcRow[x * 4 + 1];
                    const uint8_t r = srcRow[x * 4 + 2];
                    const uint8_t a = srcRow[x * 4 + 3];

                    if (a == 255) {
                        dstRow[x * 4 + 0] = b;
                        dstRow[x * 4 + 1] = g;
                        dstRow[x * 4 + 2] = r;
                        dstRow[x * 4 + 3] = 255;
                    } else if (a == 0) {
                        anyTransparent = true;
                        dstRow[x * 4 + 0] = 0;
                        dstRow[x * 4 + 1] = 0;
                        dstRow[x * 4 + 2] = 0;
                        dstRow[x * 4 + 3] = 0;
                    } else {
                        anyTransparent = true;
                        dstRow[x * 4 + 0] = static_cast<uint8_t>((static_cast<uint32_t>(b) * a + 127u) / 255u);
                        dstRow[x * 4 + 1] = static_cast<uint8_t>((static_cast<uint32_t>(g) * a + 127u) / 255u);
                        dstRow[x * 4 + 2] = static_cast<uint8_t>((static_cast<uint32_t>(r) * a + 127u) / 255u);
                        dstRow[x * 4 + 3] = a;
                    }
                }
            }
        }
    }

    outImage.hasAlpha = anyTransparent;
    return DownscalePremulBgraIfNeeded(outImage, maxExtent);
}

} // namespace

bool GetDdsInfoFromPath(const wchar_t* path, int& outWidth, int& outHeight) {
    if (!path || !*path) return false;

    DirectX::TexMetadata meta{};
    HRESULT hr = DirectX::GetMetadataFromDDSFile(path, DirectX::DDS_FLAGS_NONE, meta);
    if (FAILED(hr)) {
        hr = DirectX::GetMetadataFromDDSFile(
            path,
            DirectX::DDS_FLAGS_BAD_DXTN_TAILS | DirectX::DDS_FLAGS_LEGACY_DWORD,
            meta);
        if (FAILED(hr)) return false;
    }

    if (meta.width == 0 || meta.height == 0 ||
        meta.width > static_cast<size_t>(kMaxDimension) ||
        meta.height > static_cast<size_t>(kMaxDimension)) {
        return false;
    }

    outWidth = static_cast<int>(meta.width);
    outHeight = static_cast<int>(meta.height);
    return true;
}

bool DecodeDdsFromPath(const wchar_t* path, int maxExtent, DecodedImage& outImage) {
    if (!path || !*path) return false;

    DirectX::TexMetadata meta{};
    DirectX::ScratchImage img;
    HRESULT hr = DirectX::LoadFromDDSFile(path, DirectX::DDS_FLAGS_NONE, &meta, img);
    if (FAILED(hr)) {
        hr = DirectX::LoadFromDDSFile(
            path,
            DirectX::DDS_FLAGS_BAD_DXTN_TAILS | DirectX::DDS_FLAGS_LEGACY_DWORD,
            &meta,
            img);
        if (FAILED(hr)) return false;
    }

    return DecodeDdsScratchImage(img, maxExtent, outImage);
}

bool DecodeDdsFromMemory(const uint8_t* data, size_t size, int maxExtent, DecodedImage& outImage) {
    if (!IsDdsMagic(data, size)) return false;

    DirectX::TexMetadata meta{};
    DirectX::ScratchImage img;
    HRESULT hr = DirectX::LoadFromDDSMemory(data, size, DirectX::DDS_FLAGS_NONE, &meta, img);
    if (FAILED(hr)) {
        hr = DirectX::LoadFromDDSMemory(
            data,
            size,
            DirectX::DDS_FLAGS_BAD_DXTN_TAILS | DirectX::DDS_FLAGS_LEGACY_DWORD,
            &meta,
            img);
        if (FAILED(hr)) return false;
    }

    return DecodeDdsScratchImage(img, maxExtent, outImage);
}

} // namespace lime
