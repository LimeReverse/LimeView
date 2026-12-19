#include "codec_common.h"

#include <windows.h>
#include <openexr.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace lime {

namespace {

// ---------------------------------------------------------------------------
// Custom thread-safe I/O streams for OpenEXRCore (Unicode Win32 file & memory)
// ---------------------------------------------------------------------------

struct ExrFileReader {
    HANDLE hFile = INVALID_HANDLE_VALUE;
    int64_t fileSize = 0;
    CRITICAL_SECTION cs{};
    bool csInit = false;

    ExrFileReader() {
        InitializeCriticalSection(&cs);
        csInit = true;
    }

    ~ExrFileReader() {
        if (hFile != INVALID_HANDLE_VALUE) {
            CloseHandle(hFile);
            hFile = INVALID_HANDLE_VALUE;
        }
        if (csInit) {
            DeleteCriticalSection(&cs);
            csInit = false;
        }
    }

    bool Open(const wchar_t* path) {
        hFile = CreateFileW(
            path,
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS,
            nullptr);
        if (hFile == INVALID_HANDLE_VALUE) return false;

        LARGE_INTEGER sz{};
        if (!GetFileSizeEx(hFile, &sz) || sz.QuadPart <= 0) {
            CloseHandle(hFile);
            hFile = INVALID_HANDLE_VALUE;
            return false;
        }
        fileSize = static_cast<int64_t>(sz.QuadPart);
        return true;
    }
};

int64_t FileSizeFn(exr_const_context_t /*ctxt*/, void* userdata) {
    auto* r = static_cast<ExrFileReader*>(userdata);
    return r ? r->fileSize : -1;
}

int64_t FileReadFn(
    exr_const_context_t /*ctxt*/,
    void* userdata,
    void* buffer,
    uint64_t sz,
    uint64_t offset,
    exr_stream_error_func_ptr_t /*error_cb*/) {

    auto* r = static_cast<ExrFileReader*>(userdata);
    if (!r || r->hFile == INVALID_HANDLE_VALUE || !buffer) return -1;
    if (offset >= static_cast<uint64_t>(r->fileSize)) return 0;

    const uint64_t avail = static_cast<uint64_t>(r->fileSize) - offset;
    const uint64_t want = std::min(sz, avail);
    if (want == 0) return 0;

    EnterCriticalSection(&r->cs);

    LARGE_INTEGER pos{};
    pos.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(r->hFile, pos, nullptr, FILE_BEGIN)) {
        LeaveCriticalSection(&r->cs);
        return -1;
    }

    uint8_t* dst = static_cast<uint8_t*>(buffer);
    uint64_t totalRead = 0;
    while (totalRead < want) {
        const uint64_t rem = want - totalRead;
        const DWORD chunk = static_cast<DWORD>(std::min<uint64_t>(rem, 0x40000000ULL));
        DWORD got = 0;
        if (!ReadFile(r->hFile, dst + totalRead, chunk, &got, nullptr)) {
            LeaveCriticalSection(&r->cs);
            return -1;
        }
        if (got == 0) break;
        totalRead += got;
    }

    LeaveCriticalSection(&r->cs);
    return static_cast<int64_t>(totalRead);
}

struct ExrMemReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
};

int64_t MemSizeFn(exr_const_context_t /*ctxt*/, void* userdata) {
    auto* r = static_cast<ExrMemReader*>(userdata);
    return r ? static_cast<int64_t>(r->size) : -1;
}

int64_t MemReadFn(
    exr_const_context_t /*ctxt*/,
    void* userdata,
    void* buffer,
    uint64_t sz,
    uint64_t offset,
    exr_stream_error_func_ptr_t /*error_cb*/) {

    auto* r = static_cast<ExrMemReader*>(userdata);
    if (!r || !r->data || !buffer) return -1;
    if (offset >= r->size) return 0;

    const uint64_t avail = static_cast<uint64_t>(r->size) - offset;
    const uint64_t toCopy = std::min(sz, avail);
    if (toCopy > 0) {
        std::memcpy(buffer, r->data + offset, static_cast<size_t>(toCopy));
    }
    return static_cast<int64_t>(toCopy);
}

void SilentExrError(exr_const_context_t /*ctxt*/, exr_result_t /*code*/, const char* /*msg*/) {
    // Suppress default stderr logging inside GUI / Explorer host processes.
}

struct ExrContextGuard {
    exr_context_t ctxt = nullptr;
    ~ExrContextGuard() {
        if (ctxt) {
            exr_finish(&ctxt);
        }
    }
};

// ---------------------------------------------------------------------------
// MultiLayer / MultiPart channel selection
// ---------------------------------------------------------------------------

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool EndsWithAscii(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool ContainsAnyTechAovKeyword(const std::string& lowerLayer) {
    static const char* const kTechKeywords[] = {
        "crypto", "depth", "normal", "vector", "position", "mist", "uv", "motion", "object", "material"
    };
    for (const char* kw : kTechKeywords) {
        if (lowerLayer.find(kw) != std::string::npos) return true;
    }
    return false;
}

struct SelectedChannels {
    int partIndex = -1;
    int priority = std::numeric_limits<int>::max();
    bool isGrayscale = false;
    bool hasAlpha = false;
    std::string chR;
    std::string chG;
    std::string chB;
    std::string chA;
};

struct LayerGroup {
    std::string prefix;
    std::string upperR, upperG, upperB, upperA, upperY;
    std::string lowerR, lowerG, lowerB, lowerA, lowerY;
};

int ScoreRgbLayerPrefix(const std::string& prefix, bool exactUppercase) {
    const std::string lower = ToLowerAscii(prefix);
    if (lower.empty()) return exactUppercase ? 0 : 11;
    if (lower == "complete.combined") return 1;
    if (lower == "viewlayer.combined") return 2;
    if (lower == "renderlayer.combined") return 3;
    if (lower == "composite.combined" || lower == "composite") return 4;
    if (lower == "beauty.combined" || lower == "beauty") return 5;
    if (lower == "rgba") return 6;
    if (lower == "image") return 7;
    if (lower == "color") return 8;
    if (EndsWithAscii(lower, ".combined")) return 9;

    const bool isTech = ContainsAnyTechAovKeyword(lower);
    if (exactUppercase) {
        return isTech ? 15 : 10;
    }
    return isTech ? 17 : 12;
}

bool SelectBestChannelsInPart(exr_const_context_t ctxt, int partIndex, SelectedChannels& out) {
    exr_storage_t storage = EXR_STORAGE_LAST_TYPE;
    if (exr_get_storage(ctxt, partIndex, &storage) != EXR_ERR_SUCCESS) return false;
    if (storage != EXR_STORAGE_SCANLINE && storage != EXR_STORAGE_TILED) return false;

    const exr_attr_chlist_t* chlist = nullptr;
    if (exr_get_channels(ctxt, partIndex, &chlist) != EXR_ERR_SUCCESS ||
        !chlist || chlist->num_channels <= 0) {
        return false;
    }

    std::vector<LayerGroup> groups;
    auto findOrAddGroup = [&](const std::string& prefix) -> LayerGroup& {
        for (auto& g : groups) {
            if (g.prefix == prefix) return g;
        }
        groups.push_back(LayerGroup{prefix});
        return groups.back();
    };

    std::string firstChannelName;
    for (int i = 0; i < chlist->num_channels; ++i) {
        const char* rawName = chlist->entries[i].name.str;
        if (!rawName || !*rawName) continue;

        std::string fullName(rawName);
        if (firstChannelName.empty()) firstChannelName = fullName;

        std::string prefix;
        std::string leaf;
        const size_t dot = fullName.rfind('.');
        if (dot != std::string::npos) {
            prefix = fullName.substr(0, dot);
            leaf = fullName.substr(dot + 1);
        } else {
            leaf = fullName;
        }

        LayerGroup& g = findOrAddGroup(prefix);
        const std::string leafLower = ToLowerAscii(leaf);

        if (leaf == "R") { if (g.upperR.empty()) g.upperR = fullName; }
        else if (leaf == "G") { if (g.upperG.empty()) g.upperG = fullName; }
        else if (leaf == "B") { if (g.upperB.empty()) g.upperB = fullName; }
        else if (leaf == "A") { if (g.upperA.empty()) g.upperA = fullName; }
        else if (leaf == "Y") { if (g.upperY.empty()) g.upperY = fullName; }
        else if (leafLower == "r" || leafLower == "red") { if (g.lowerR.empty()) g.lowerR = fullName; }
        else if (leafLower == "g" || leafLower == "green") { if (g.lowerG.empty()) g.lowerG = fullName; }
        else if (leafLower == "b" || leafLower == "blue") { if (g.lowerB.empty()) g.lowerB = fullName; }
        else if (leafLower == "a" || leafLower == "alpha") { if (g.lowerA.empty()) g.lowerA = fullName; }
        else if (leafLower == "y" || leafLower == "luma") { if (g.lowerY.empty()) g.lowerY = fullName; }
    }

    SelectedChannels best;
    for (const auto& g : groups) {
        const bool hasUpperRgb = !g.upperR.empty() && !g.upperG.empty() && !g.upperB.empty();
        const std::string r = !g.upperR.empty() ? g.upperR : g.lowerR;
        const std::string gr = !g.upperG.empty() ? g.upperG : g.lowerG;
        const std::string b = !g.upperB.empty() ? g.upperB : g.lowerB;
        const std::string a = !g.upperA.empty() ? g.upperA : g.lowerA;

        if (!r.empty() && !gr.empty() && !b.empty()) {
            const int prio = ScoreRgbLayerPrefix(g.prefix, hasUpperRgb);
            if (prio < best.priority) {
                best.partIndex = partIndex;
                best.priority = prio;
                best.isGrayscale = false;
                best.hasAlpha = !a.empty();
                best.chR = r;
                best.chG = gr;
                best.chB = b;
                best.chA = a;
            }
            continue;
        }

        const std::string y = !g.upperY.empty() ? g.upperY : g.lowerY;
        if (!y.empty()) {
            const int prio = g.prefix.empty() ? 20 : 21;
            if (prio < best.priority) {
                best.partIndex = partIndex;
                best.priority = prio;
                best.isGrayscale = true;
                best.hasAlpha = !a.empty();
                best.chR = y;
                best.chG.clear();
                best.chB.clear();
                best.chA = a;
            }
        }
    }

    if (best.partIndex < 0 && !firstChannelName.empty()) {
        best.partIndex = partIndex;
        best.priority = 30;
        best.isGrayscale = true;
        best.hasAlpha = false;
        best.chR = firstChannelName;
    }

    if (best.partIndex < 0) return false;
    out = std::move(best);
    return true;
}

bool SelectBestPartAndChannels(exr_const_context_t ctxt, SelectedChannels& out) {
    int partCount = 0;
    if (exr_get_count(ctxt, &partCount) != EXR_ERR_SUCCESS || partCount <= 0) {
        return false;
    }

    SelectedChannels best;
    for (int p = 0; p < partCount; ++p) {
        SelectedChannels cand;
        if (SelectBestChannelsInPart(ctxt, p, cand)) {
            if (cand.priority < best.priority) {
                best = std::move(cand);
            }
        }
    }

    if (best.partIndex < 0) return false;
    out = std::move(best);
    return true;
}

// ---------------------------------------------------------------------------
// Core EXR decoding pipeline (scanline & tiled, selective channels)
// ---------------------------------------------------------------------------

bool GetExrDimensionsFromContext(exr_const_context_t ctxt, int& outWidth, int& outHeight) {
    SelectedChannels sel;
    int partIdx = 0;
    if (SelectBestPartAndChannels(ctxt, sel)) {
        partIdx = sel.partIndex;
    }

    exr_attr_box2i_t dw{};
    if (exr_get_data_window(ctxt, partIdx, &dw) != EXR_ERR_SUCCESS) {
        return false;
    }

    const int64_t w = static_cast<int64_t>(dw.max.x) - static_cast<int64_t>(dw.min.x) + 1;
    const int64_t h = static_cast<int64_t>(dw.max.y) - static_cast<int64_t>(dw.min.y) + 1;
    if (w <= 0 || h <= 0 || w > kMaxDimension || h > kMaxDimension) {
        return false;
    }

    outWidth = static_cast<int>(w);
    outHeight = static_cast<int>(h);
    return true;
}

bool DecodeExrContext(exr_const_context_t ctxt, int maxExtent, DecodedImage& outImage) {
    SelectedChannels sel;
    if (!SelectBestPartAndChannels(ctxt, sel)) {
        return false;
    }

    const int partIdx = sel.partIndex;

    exr_attr_box2i_t dw{};
    if (exr_get_data_window(ctxt, partIdx, &dw) != EXR_ERR_SUCCESS) {
        return false;
    }

    const int64_t w64 = static_cast<int64_t>(dw.max.x) - static_cast<int64_t>(dw.min.x) + 1;
    const int64_t h64 = static_cast<int64_t>(dw.max.y) - static_cast<int64_t>(dw.min.y) + 1;
    if (w64 <= 0 || h64 <= 0 || w64 > kMaxDimension || h64 > kMaxDimension) {
        return false;
    }
    const uint64_t totalPixels = static_cast<uint64_t>(w64) * static_cast<uint64_t>(h64);
    if (totalPixels > kMaxPixels) {
        return false;
    }

    const int width = static_cast<int>(w64);
    const int height = static_cast<int>(h64);

    exr_storage_t storage = EXR_STORAGE_LAST_TYPE;
    if (exr_get_storage(ctxt, partIdx, &storage) != EXR_ERR_SUCCESS) {
        return false;
    }
    if (storage != EXR_STORAGE_SCANLINE && storage != EXR_STORAGE_TILED) {
        return false;
    }

    // Float32 RGBA staging buffer (R, G, B, A)
    std::vector<float> rgba(static_cast<size_t>(totalPixels) * 4, 0.0f);

    // Reusable per-channel chunk scratch buffers (slots 0=R/Y, 1=G, 2=B, 3=A)
    std::vector<float> chanBuf[4];

    exr_decode_pipeline_t decoder = EXR_DECODE_PIPELINE_INITIALIZER;
    bool decoderInit = false;
    int decodedChunks = 0;

    auto decodeOneChunk = [&](const exr_chunk_info_t& cinfo, int dstStartX, int dstStartY) -> bool {
        if (cinfo.width <= 0 || cinfo.height <= 0) return false;

        exr_result_t rv = decoderInit
            ? exr_decoding_update(ctxt, partIdx, &cinfo, &decoder)
            : exr_decoding_initialize(ctxt, partIdx, &cinfo, &decoder);
        if (rv != EXR_ERR_SUCCESS) return false;
        decoderInit = true;

        int slotChanIdx[4] = {-1, -1, -1, -1};
        int slotW[4] = {0, 0, 0, 0};
        int slotH[4] = {0, 0, 0, 0};
        int slotXSamp[4] = {1, 1, 1, 1};
        int slotYSamp[4] = {1, 1, 1, 1};

        for (int c = 0; c < decoder.channel_count; ++c) {
            exr_coding_channel_info_t& ch = decoder.channels[c];
            int slot = -1;
            if (ch.channel_name) {
                if (sel.chR == ch.channel_name) slot = 0;
                else if (!sel.isGrayscale && sel.chG == ch.channel_name) slot = 1;
                else if (!sel.isGrayscale && sel.chB == ch.channel_name) slot = 2;
                else if (sel.hasAlpha && sel.chA == ch.channel_name) slot = 3;
            }

            if (slot >= 0 && ch.width > 0 && ch.height > 0) {
                const size_t needed = static_cast<size_t>(ch.width) * static_cast<size_t>(ch.height);
                if (chanBuf[slot].size() < needed) {
                    chanBuf[slot].resize(needed);
                }
                ch.decode_to_ptr = reinterpret_cast<uint8_t*>(chanBuf[slot].data());
                ch.user_bytes_per_element = static_cast<int16_t>(sizeof(float));
                ch.user_data_type = EXR_PIXEL_FLOAT;
                ch.user_pixel_stride = static_cast<int32_t>(sizeof(float));
                ch.user_line_stride = static_cast<int64_t>(ch.width) * static_cast<int64_t>(sizeof(float));

                slotChanIdx[slot] = c;
                slotW[slot] = ch.width;
                slotH[slot] = ch.height;
                slotXSamp[slot] = ch.x_samples > 0 ? ch.x_samples : 1;
                slotYSamp[slot] = ch.y_samples > 0 ? ch.y_samples : 1;
            } else {
                // Skip unneeded AOV / Cryptomatte channels completely!
                ch.decode_to_ptr = nullptr;
                ch.user_bytes_per_element = 0;
                ch.user_pixel_stride = 0;
                ch.user_line_stride = 0;
            }
        }

        if (exr_decoding_choose_default_routines(ctxt, partIdx, &decoder) != EXR_ERR_SUCCESS) {
            return false;
        }
        if (exr_decoding_run(ctxt, partIdx, &decoder) != EXR_ERR_SUCCESS) {
            return false;
        }

        const bool fastUnSubsampled =
            (slotXSamp[0] == 1 && slotYSamp[0] == 1 &&
             slotXSamp[1] == 1 && slotYSamp[1] == 1 &&
             slotXSamp[2] == 1 && slotYSamp[2] == 1 &&
             slotXSamp[3] == 1 && slotYSamp[3] == 1);

        const int cw = cinfo.width;
        const int ch = cinfo.height;

        if (fastUnSubsampled && !sel.isGrayscale &&
            slotChanIdx[0] >= 0 && slotChanIdx[1] >= 0 && slotChanIdx[2] >= 0 &&
            slotW[0] == cw && slotH[0] == ch &&
            slotW[1] == cw && slotH[1] == ch &&
            slotW[2] == cw && slotH[2] == ch &&
            (!sel.hasAlpha || (slotChanIdx[3] >= 0 && slotW[3] == cw && slotH[3] == ch))) {

            const float* srcR = chanBuf[0].data();
            const float* srcG = chanBuf[1].data();
            const float* srcB = chanBuf[2].data();
            const float* srcA = (sel.hasAlpha && slotChanIdx[3] >= 0) ? chanBuf[3].data() : nullptr;

            for (int cy = 0; cy < ch; ++cy) {
                const int dstY = dstStartY + cy;
                if (dstY < 0 || dstY >= height) continue;

                const int xBegin = std::max(0, -dstStartX);
                const int xEnd = std::min(cw, width - dstStartX);
                if (xBegin >= xEnd) continue;

                float* dstRow = rgba.data() + (static_cast<size_t>(dstY) * width + (dstStartX + xBegin)) * 4;
                const size_t srcOff = static_cast<size_t>(cy) * cw + xBegin;

                if (srcA) {
                    for (int i = 0; i < (xEnd - xBegin); ++i) {
                        dstRow[i * 4 + 0] = srcR[srcOff + i];
                        dstRow[i * 4 + 1] = srcG[srcOff + i];
                        dstRow[i * 4 + 2] = srcB[srcOff + i];
                        dstRow[i * 4 + 3] = srcA[srcOff + i];
                    }
                } else {
                    for (int i = 0; i < (xEnd - xBegin); ++i) {
                        dstRow[i * 4 + 0] = srcR[srcOff + i];
                        dstRow[i * 4 + 1] = srcG[srcOff + i];
                        dstRow[i * 4 + 2] = srcB[srcOff + i];
                        dstRow[i * 4 + 3] = 1.0f;
                    }
                }
            }
        } else {
            auto sampleSlot = [&](int slot, int cx, int cy, float fallback) -> float {
                if (slotChanIdx[slot] < 0 || slotW[slot] <= 0 || slotH[slot] <= 0) return fallback;
                const int sx = std::min(cx / slotXSamp[slot], slotW[slot] - 1);
                const int sy = std::min(cy / slotYSamp[slot], slotH[slot] - 1);
                return chanBuf[slot][static_cast<size_t>(sy) * slotW[slot] + sx];
            };

            for (int cy = 0; cy < ch; ++cy) {
                const int dstY = dstStartY + cy;
                if (dstY < 0 || dstY >= height) continue;

                for (int cx = 0; cx < cw; ++cx) {
                    const int dstX = dstStartX + cx;
                    if (dstX < 0 || dstX >= width) continue;

                    float* dstPx = rgba.data() + (static_cast<size_t>(dstY) * width + dstX) * 4;
                    if (sel.isGrayscale) {
                        const float v = sampleSlot(0, cx, cy, 0.0f);
                        dstPx[0] = v;
                        dstPx[1] = v;
                        dstPx[2] = v;
                        dstPx[3] = sel.hasAlpha ? sampleSlot(3, cx, cy, 1.0f) : 1.0f;
                    } else {
                        dstPx[0] = sampleSlot(0, cx, cy, 0.0f);
                        dstPx[1] = sampleSlot(1, cx, cy, 0.0f);
                        dstPx[2] = sampleSlot(2, cx, cy, 0.0f);
                        dstPx[3] = sel.hasAlpha ? sampleSlot(3, cx, cy, 1.0f) : 1.0f;
                    }
                }
            }
        }

        ++decodedChunks;
        return true;
    };

    if (storage == EXR_STORAGE_SCANLINE) {
        int32_t linesPerChunk = 1;
        if (exr_get_scanlines_per_chunk(ctxt, partIdx, &linesPerChunk) != EXR_ERR_SUCCESS ||
            linesPerChunk <= 0) {
            linesPerChunk = 1;
        }

        for (int64_t y = dw.min.y; y <= dw.max.y; y += linesPerChunk) {
            exr_chunk_info_t cinfo{};
            if (exr_read_scanline_chunk_info(ctxt, partIdx, static_cast<int>(y), &cinfo) != EXR_ERR_SUCCESS) {
                continue;
            }
            const int dstStartX = cinfo.start_x - dw.min.x;
            const int dstStartY = cinfo.start_y - dw.min.y;
            decodeOneChunk(cinfo, dstStartX, dstStartY);
        }
    } else {
        int32_t txCount = 0;
        int32_t tyCount = 0;
        int32_t tileW = 0;
        int32_t tileH = 0;
        if (exr_get_tile_counts(ctxt, partIdx, 0, 0, &txCount, &tyCount) != EXR_ERR_SUCCESS ||
            exr_get_tile_sizes(ctxt, partIdx, 0, 0, &tileW, &tileH) != EXR_ERR_SUCCESS ||
            txCount <= 0 || tyCount <= 0 || tileW <= 0 || tileH <= 0) {
            if (decoderInit) exr_decoding_destroy(ctxt, &decoder);
            return false;
        }

        for (int32_t ty = 0; ty < tyCount; ++ty) {
            for (int32_t tx = 0; tx < txCount; ++tx) {
                exr_chunk_info_t cinfo{};
                if (exr_read_tile_chunk_info(ctxt, partIdx, tx, ty, 0, 0, &cinfo) != EXR_ERR_SUCCESS) {
                    continue;
                }
                const int dstStartX = tx * tileW;
                const int dstStartY = ty * tileH;
                decodeOneChunk(cinfo, dstStartX, dstStartY);
            }
        }
    }

    if (decoderInit) {
        exr_decoding_destroy(ctxt, &decoder);
    }

    if (decodedChunks == 0) {
        return false;
    }

    outImage.width = width;
    outImage.height = height;
    outImage.bgra.resize(static_cast<size_t>(totalPixels) * 4);
    bool anyTransparent = false;

    for (int y = 0; y < height; ++y) {
        ConvertLinearRgbaFloatRowToPremulBgra8(
            rgba.data() + static_cast<size_t>(y) * width * 4,
            outImage.bgra.data() + static_cast<size_t>(y) * width * 4,
            width,
            sel.hasAlpha,
            /*inputPremultiplied=*/true,
            anyTransparent);
    }

    outImage.hasAlpha = anyTransparent;
    return DownscalePremulBgraIfNeeded(outImage, maxExtent);
}

} // namespace

bool GetExrInfoFromPath(const wchar_t* path, int& outWidth, int& outHeight) {
    if (!path || !*path) return false;

    ExrFileReader reader;
    if (!reader.Open(path)) return false;

    exr_context_initializer_t init = EXR_DEFAULT_CONTEXT_INITIALIZER;
    init.error_handler_fn = SilentExrError;
    init.user_data = &reader;
    init.size_fn = FileSizeFn;
    init.read_fn = FileReadFn;

    ExrContextGuard guard;
    if (exr_start_read(&guard.ctxt, "<file.exr>", &init) != EXR_ERR_SUCCESS || !guard.ctxt) {
        return false;
    }

    return GetExrDimensionsFromContext(guard.ctxt, outWidth, outHeight);
}

bool DecodeExrFromPath(const wchar_t* path, int maxExtent, DecodedImage& outImage) {
    if (!path || !*path) return false;

    ExrFileReader reader;
    if (!reader.Open(path)) return false;

    exr_context_initializer_t init = EXR_DEFAULT_CONTEXT_INITIALIZER;
    init.error_handler_fn = SilentExrError;
    init.user_data = &reader;
    init.size_fn = FileSizeFn;
    init.read_fn = FileReadFn;

    ExrContextGuard guard;
    if (exr_start_read(&guard.ctxt, "<file.exr>", &init) != EXR_ERR_SUCCESS || !guard.ctxt) {
        return false;
    }

    return DecodeExrContext(guard.ctxt, maxExtent, outImage);
}

bool DecodeExrFromMemory(const uint8_t* data, size_t size, int maxExtent, DecodedImage& outImage) {
    if (!IsExrMagic(data, size)) return false;

    ExrMemReader reader{data, size};

    exr_context_initializer_t init = EXR_DEFAULT_CONTEXT_INITIALIZER;
    init.error_handler_fn = SilentExrError;
    init.user_data = &reader;
    init.size_fn = MemSizeFn;
    init.read_fn = MemReadFn;

    ExrContextGuard guard;
    if (exr_start_read(&guard.ctxt, "<mem.exr>", &init) != EXR_ERR_SUCCESS || !guard.ctxt) {
        return false;
    }

    return DecodeExrContext(guard.ctxt, maxExtent, outImage);
}

} // namespace lime
