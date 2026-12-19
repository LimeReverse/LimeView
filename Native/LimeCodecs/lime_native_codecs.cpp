#include "codec_common.h"

#include <cstdlib>
#include <cstring>
#include <exception>

extern "C" {

int __cdecl LimeGetImageInfo(const wchar_t* path, int* outWidth, int* outHeight) {
    if (!path || !*path || !outWidth || !outHeight) {
        return -1;
    }

    *outWidth = 0;
    *outHeight = 0;

    try {
        int w = 0;
        int h = 0;
        if (!lime::GetImageInfoFromPath(path, w, h) || w <= 0 || h <= 0) {
            return -2;
        }
        *outWidth = w;
        *outHeight = h;
        return 0;
    } catch (...) {
        return -4;
    }
}

int __cdecl LimeDecodeImage(
    const wchar_t* path,
    int maxExtent,
    uint8_t** outBgra,
    int* outWidth,
    int* outHeight) {

    if (!path || !*path || !outBgra || !outWidth || !outHeight) {
        return -1;
    }

    *outBgra = nullptr;
    *outWidth = 0;
    *outHeight = 0;

    try {
        lime::DecodedImage img;
        if (!lime::DecodeImageFromPath(path, maxExtent, img) ||
            img.width <= 0 || img.height <= 0 || img.bgra.empty()) {
            return -2;
        }

        const size_t byteCount = img.bgra.size();
        auto* buf = static_cast<uint8_t*>(std::malloc(byteCount));
        if (!buf) {
            return -3;
        }

        std::memcpy(buf, img.bgra.data(), byteCount);
        *outBgra = buf;
        *outWidth = img.width;
        *outHeight = img.height;
        return 0;
    } catch (...) {
        return -4;
    }
}

void __cdecl LimeFreeBuffer(uint8_t* ptr) {
    std::free(ptr);
}

} // extern "C"
