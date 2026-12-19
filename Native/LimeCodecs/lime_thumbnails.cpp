#include "codec_common.h"

#include <windows.h>
#include <objidl.h>
#include <propsys.h>
#include <thumbcache.h>
#include <unknwn.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

namespace {

// {8F4E2B7A-9C31-4D56-B2E0-7A1C4E9F3B12}
constexpr GUID CLSID_LimeThumbnailProvider = {
    0x8f4e2b7a, 0x9c31, 0x4d56, { 0xb2, 0xe0, 0x7a, 0x1c, 0x4e, 0x9f, 0x3b, 0x12 }
};

constexpr size_t kMaxThumbnailInputBytes = 256ULL * 1024ULL * 1024ULL; // 256 MB cap
constexpr UINT kMaxThumbnailExtent = 4096;

volatile LONG g_dllRefCount = 0;

class LimeThumbnailProvider final : public IInitializeWithStream, public IThumbnailProvider {
public:
    LimeThumbnailProvider() : m_refCount(1), m_initialized(false) {
        InterlockedIncrement(&g_dllRefCount);
    }

    ~LimeThumbnailProvider() {
        InterlockedDecrement(&g_dllRefCount);
    }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;

        if (IsEqualIID(riid, __uuidof(IUnknown)) || IsEqualIID(riid, __uuidof(IThumbnailProvider))) {
            *ppv = static_cast<IThumbnailProvider*>(this);
        } else if (IsEqualIID(riid, __uuidof(IInitializeWithStream))) {
            *ppv = static_cast<IInitializeWithStream*>(this);
        } else {
            return E_NOINTERFACE;
        }

        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&m_refCount));
    }

    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG count = static_cast<ULONG>(InterlockedDecrement(&m_refCount));
        if (count == 0) {
            delete this;
        }
        return count;
    }

    // IInitializeWithStream
    IFACEMETHODIMP Initialize(IStream* pstream, DWORD /*grfMode*/) override {
        if (!pstream) return E_INVALIDARG;
        if (m_initialized) return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);

        try {
            STATSTG stg{};
            size_t reserveSize = 0;
            if (SUCCEEDED(pstream->Stat(&stg, STATFLAG_NONAME))) {
                if (stg.cbSize.QuadPart > kMaxThumbnailInputBytes) {
                    return E_FAIL;
                }
                reserveSize = static_cast<size_t>(stg.cbSize.QuadPart);
            }

            LARGE_INTEGER zero{};
            pstream->Seek(zero, STREAM_SEEK_SET, nullptr);

            m_data.clear();
            if (reserveSize > 0) {
                m_data.reserve(std::min<size_t>(reserveSize, 64ULL * 1024ULL * 1024ULL));
            }

            uint8_t chunk[65536];
            for (;;) {
                ULONG cbRead = 0;
                const HRESULT hr = pstream->Read(chunk, sizeof(chunk), &cbRead);
                if (FAILED(hr)) {
                    m_data.clear();
                    return hr;
                }
                if (cbRead == 0) {
                    break;
                }
                if (m_data.size() + cbRead > kMaxThumbnailInputBytes) {
                    m_data.clear();
                    return E_FAIL;
                }
                m_data.insert(m_data.end(), chunk, chunk + cbRead);
                if (hr == S_FALSE) {
                    break;
                }
            }

            if (m_data.size() < 4 ||
                (!lime::IsExrMagic(m_data.data(), m_data.size()) &&
                 !lime::IsDdsMagic(m_data.data(), m_data.size()))) {
                m_data.clear();
                return E_FAIL;
            }

            m_initialized = true;
            return S_OK;
        } catch (const std::bad_alloc&) {
            m_data.clear();
            return E_OUTOFMEMORY;
        } catch (...) {
            m_data.clear();
            return E_FAIL;
        }
    }

    // IThumbnailProvider
    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP* phbmp, WTS_ALPHATYPE* pdwAlpha) override {
        if (!phbmp || !pdwAlpha) return E_POINTER;
        *phbmp = nullptr;
        *pdwAlpha = WTSAT_UNKNOWN;

        if (!m_initialized || m_data.empty()) {
            return E_UNEXPECTED;
        }

        try {
            const int maxExtent = (cx == 0)
                ? 256
                : static_cast<int>(std::min<UINT>(cx, kMaxThumbnailExtent));

            lime::DecodedImage img;
            if (!lime::DecodeImageFromMemory(m_data.data(), m_data.size(), maxExtent, img) ||
                img.width <= 0 || img.height <= 0 || img.bgra.empty()) {
                return E_FAIL;
            }

            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = img.width;
            bmi.bmiHeader.biHeight = -img.height; // top-down 32-bit DIB
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;

            void* bits = nullptr;
            HBITMAP hbmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!hbmp || !bits) {
                if (hbmp) DeleteObject(hbmp);
                return E_OUTOFMEMORY;
            }

            std::memcpy(bits, img.bgra.data(), img.bgra.size());
            *phbmp = hbmp;
            *pdwAlpha = img.hasAlpha ? WTSAT_ARGB : WTSAT_RGB;
            return S_OK;
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        } catch (...) {
            return E_FAIL;
        }
    }

private:
    volatile LONG m_refCount;
    bool m_initialized;
    std::vector<uint8_t> m_data;
};

class LimeClassFactory final : public IClassFactory {
public:
    LimeClassFactory() : m_refCount(1) {
        InterlockedIncrement(&g_dllRefCount);
    }

    ~LimeClassFactory() {
        InterlockedDecrement(&g_dllRefCount);
    }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;

        if (IsEqualIID(riid, __uuidof(IUnknown)) || IsEqualIID(riid, __uuidof(IClassFactory))) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&m_refCount));
    }

    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG count = static_cast<ULONG>(InterlockedDecrement(&m_refCount));
        if (count == 0) {
            delete this;
        }
        return count;
    }

    // IClassFactory
    IFACEMETHODIMP CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (pUnkOuter != nullptr) return CLASS_E_NOAGGREGATION;

        auto* provider = new (std::nothrow) LimeThumbnailProvider();
        if (!provider) return E_OUTOFMEMORY;

        const HRESULT hr = provider->QueryInterface(riid, ppv);
        provider->Release();
        return hr;
    }

    IFACEMETHODIMP LockServer(BOOL fLock) override {
        if (fLock) {
            InterlockedIncrement(&g_dllRefCount);
        } else {
            InterlockedDecrement(&g_dllRefCount);
        }
        return S_OK;
    }

private:
    volatile LONG m_refCount;
};

} // namespace

BOOL APIENTRY DllMain(HMODULE hinstDLL, DWORD fdwReason, LPVOID /*lpvReserved*/) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;

    if (!IsEqualCLSID(rclsid, CLSID_LimeThumbnailProvider)) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    auto* factory = new (std::nothrow) LimeClassFactory();
    if (!factory) return E_OUTOFMEMORY;

    const HRESULT hr = factory->QueryInterface(riid, ppv);
    factory->Release();
    return hr;
}

STDAPI DllCanUnloadNow() {
    return (g_dllRefCount == 0) ? S_OK : S_FALSE;
}
