/*
 * jinlonapo.cpp - Windows Audio Processing Object (MFX APO) for Jinlon Speakers
 * Implements Psychoacoustic Bass Enhancer + Warmth EQ + 3-band DRC + Limiter
 * in audiodg.exe (user-mode).
 * Pure C++ COM with full COM aggregation and Free-Threaded Marshaler support;
 * zero ATL/MFC/WDK-lib dependencies.
 */
#define INITGUID
#include <windows.h>
#include <unknwn.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <AudioAPOTypes.h>
#include <AudioEngineBaseAPO.h>
#include <AudioEngineExtensionAPO.h>
#include <cstdint>
#include <cstring>
#include <new>
#include "drc.h"

// {7A4C8F21-9E3B-4D12-B65A-3C8E1D2F4A90}
DEFINE_GUID(CLSID_JinlonDrcApo,
    0x7a4c8f21, 0x9e3b, 0x4d12, 0xb6, 0x5a, 0x3c, 0x8e, 0x1d, 0x2f, 0x4a, 0x90);

// {B8D2C641-4F1E-4A93-8E72-5D91A3B4C5E6}
DEFINE_GUID(GUID_JinlonDrcEffect,
    0xb8d2c641, 0x4f1e, 0x4a93, 0x8e, 0x72, 0x5d, 0x91, 0xa3, 0xb4, 0xc5, 0xe6);

static volatile LONG g_dllRefs = 0;

static const APO_REG_PROPERTIES g_regProps = {
    CLSID_JinlonDrcApo,
    static_cast<APO_FLAG>(
        APO_FLAG_INPLACE |
        APO_FLAG_FRAMESPERSECOND_MUST_MATCH |
        APO_FLAG_BITSPERSAMPLE_MUST_MATCH),
    L"Jinlon Speaker DRC APO",
    L"Jinlon Windows Audio Contributors",
    1, 0,
    1, 1,
    1, 1,
    0xFFFFFFFF,
    1,
    { __uuidof(IAudioProcessingObject) }
};

class CJinlonDrcApo :
    public IAudioProcessingObject,
    public IAudioProcessingObjectRT,
    public IAudioProcessingObjectConfiguration,
    public IAudioSystemEffects2 {
public:
    class InnerUnknown : public IUnknown {
    public:
        explicit InnerUnknown(CJinlonDrcApo* parent) : parent_(parent) {}
        STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override {
            return parent_->NonDelegatingQueryInterface(riid, ppv);
        }
        STDMETHOD_(ULONG, AddRef)() override {
            return parent_->NonDelegatingAddRef();
        }
        STDMETHOD_(ULONG, Release)() override {
            return parent_->NonDelegatingRelease();
        }
    private:
        CJinlonDrcApo* parent_;
    };

    explicit CJinlonDrcApo(IUnknown* pOuter)
        : inner_(this), outer_(pOuter ? pOuter : &inner_),
          refCount_(1), initialized_(false), locked_(false), bypass_(false),
          isPcm32_(false), channels_(2), ftm_(nullptr) {
        InterlockedIncrement(&g_dllRefs);
        CoCreateFreeThreadedMarshaler(outer_, &ftm_);
        drc_.Configure(48000.0f);
    }

    ~CJinlonDrcApo() {
        if (ftm_) {
            ftm_->Release();
            ftm_ = nullptr;
        }
        InterlockedDecrement(&g_dllRefs);
    }

    // Non-delegating IUnknown (COM aggregation required by audiodg.exe)
    HRESULT NonDelegatingQueryInterface(REFIID riid, void** ppv) {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown)) {
            *ppv = static_cast<IUnknown*>(&inner_);
            NonDelegatingAddRef();
            return S_OK;
        }
        if (riid == __uuidof(IAudioProcessingObject)) {
            *ppv = static_cast<IAudioProcessingObject*>(this);
        } else if (riid == __uuidof(IAudioProcessingObjectRT)) {
            *ppv = static_cast<IAudioProcessingObjectRT*>(this);
        } else if (riid == __uuidof(IAudioProcessingObjectConfiguration)) {
            *ppv = static_cast<IAudioProcessingObjectConfiguration*>(this);
        } else if (riid == __uuidof(IAudioSystemEffects)) {
            *ppv = static_cast<IAudioSystemEffects*>(this);
        } else if (riid == __uuidof(IAudioSystemEffects2)) {
            *ppv = static_cast<IAudioSystemEffects2*>(this);
        } else if (riid == IID_IMarshal && ftm_) {
            return ftm_->QueryInterface(riid, ppv);
        } else {
            return E_NOINTERFACE;
        }
        outer_->AddRef();
        return S_OK;
    }

    ULONG NonDelegatingAddRef() {
        return static_cast<ULONG>(InterlockedIncrement(&refCount_));
    }

    ULONG NonDelegatingRelease() {
        ULONG r = static_cast<ULONG>(InterlockedDecrement(&refCount_));
        if (r == 0) delete this;
        return r;
    }

    // Delegating IUnknown
    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override {
        return outer_->QueryInterface(riid, ppv);
    }

    STDMETHOD_(ULONG, AddRef)() override {
        return outer_->AddRef();
    }

    STDMETHOD_(ULONG, Release)() override {
        return outer_->Release();
    }

    // IAudioProcessingObject
    STDMETHOD(Reset)() override {
        drc_.Reset();
        return S_OK;
    }

    STDMETHOD(GetLatency)(HNSTIME* pTime) override {
        if (!pTime) return E_POINTER;
        *pTime = 0;
        return S_OK;
    }

    STDMETHOD(GetRegistrationProperties)(APO_REG_PROPERTIES** ppRegProps) override {
        if (!ppRegProps) return E_POINTER;
        APO_REG_PROPERTIES* props = static_cast<APO_REG_PROPERTIES*>(CoTaskMemAlloc(sizeof(APO_REG_PROPERTIES)));
        if (!props) return E_OUTOFMEMORY;
        memcpy(props, &g_regProps, sizeof(APO_REG_PROPERTIES));
        *ppRegProps = props;
        return S_OK;
    }

    STDMETHOD(Initialize)(UINT32 cbDataSize, BYTE* pbyData) override {
        if (pbyData == nullptr || cbDataSize < sizeof(APOInitBaseStruct)) {
            return E_INVALIDARG;
        }
        const APOInitBaseStruct* base = reinterpret_cast<const APOInitBaseStruct*>(pbyData);
        if (base->clsid != CLSID_JinlonDrcApo) {
            return APOERR_INVALID_APO_CLSID;
        }
        if (cbDataSize >= sizeof(APOInitSystemEffects2)) {
            const APOInitSystemEffects2* init2 = reinterpret_cast<const APOInitSystemEffects2*>(pbyData);
            bypass_ = (init2->AudioProcessingMode == AUDIO_SIGNALPROCESSINGMODE_RAW);
        } else {
            bypass_ = false;
        }
        initialized_ = true;
        return S_OK;
    }

    static bool IsValidStereo32(IAudioMediaType* pFmt) {
        if (!pFmt) return false;
        UNCOMPRESSEDAUDIOFORMAT u = {};
        if (FAILED(pFmt->GetUncompressedAudioFormat(&u))) return false;
        bool okType = (u.guidFormatType == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) ||
                      (u.guidFormatType == KSDATAFORMAT_SUBTYPE_PCM);
        bool okBits = (u.dwValidBitsPerSample == 32) || (u.dwValidBitsPerSample == 24);
        return (okType &&
                u.dwBytesPerSampleContainer == 4 &&
                okBits &&
                u.dwSamplesPerFrame == 2 &&
                u.fFramesPerSecond >= 8000.0f &&
                u.fFramesPerSecond <= 192000.0f);
    }

    static bool FormatsMatch(IAudioMediaType* a, IAudioMediaType* b) {
        UNCOMPRESSEDAUDIOFORMAT ua = {}, ub = {};
        if (FAILED(a->GetUncompressedAudioFormat(&ua)) || FAILED(b->GetUncompressedAudioFormat(&ub))) {
            return false;
        }
        return ua.guidFormatType == ub.guidFormatType &&
               ua.dwSamplesPerFrame == ub.dwSamplesPerFrame &&
               ua.dwBytesPerSampleContainer == ub.dwBytesPerSampleContainer &&
               ua.dwValidBitsPerSample == ub.dwValidBitsPerSample &&
               ua.fFramesPerSecond == ub.fFramesPerSecond;
    }

    STDMETHOD(IsInputFormatSupported)(
        IAudioMediaType* pOutputFormat,
        IAudioMediaType* pRequestedInputFormat,
        IAudioMediaType** ppSupportedInputFormat) override {
        if (!pRequestedInputFormat) return E_POINTER;
        if (ppSupportedInputFormat) *ppSupportedInputFormat = nullptr;

        if (!IsValidStereo32(pRequestedInputFormat)) {
            if (pOutputFormat && IsValidStereo32(pOutputFormat) && ppSupportedInputFormat) {
                pOutputFormat->AddRef();
                *ppSupportedInputFormat = pOutputFormat;
                return S_FALSE;
            }
            return APOERR_FORMAT_NOT_SUPPORTED;
        }
        if (pOutputFormat && !FormatsMatch(pOutputFormat, pRequestedInputFormat)) {
            if (IsValidStereo32(pOutputFormat) && ppSupportedInputFormat) {
                pOutputFormat->AddRef();
                *ppSupportedInputFormat = pOutputFormat;
                return S_FALSE;
            }
            return APOERR_FORMAT_NOT_SUPPORTED;
        }
        if (ppSupportedInputFormat) {
            pRequestedInputFormat->AddRef();
            *ppSupportedInputFormat = pRequestedInputFormat;
        }
        return S_OK;
    }

    STDMETHOD(IsOutputFormatSupported)(
        IAudioMediaType* pInputFormat,
        IAudioMediaType* pRequestedOutputFormat,
        IAudioMediaType** ppSupportedOutputFormat) override {
        return IsInputFormatSupported(pInputFormat, pRequestedOutputFormat, ppSupportedOutputFormat);
    }

    STDMETHOD(GetInputChannelCount)(UINT32* pu32ChannelCount) override {
        if (!pu32ChannelCount) return E_POINTER;
        *pu32ChannelCount = channels_;
        return S_OK;
    }

    // IAudioProcessingObjectConfiguration
    STDMETHOD(LockForProcess)(
        UINT32 u32NumInputConnections,
        APO_CONNECTION_DESCRIPTOR** ppInputConnections,
        UINT32 u32NumOutputConnections,
        APO_CONNECTION_DESCRIPTOR** ppOutputConnections) override {
        if (!initialized_) return APOERR_NOT_INITIALIZED;
        if (locked_) return APOERR_ALREADY_UNLOCKED;
        if (u32NumInputConnections != 1 || u32NumOutputConnections != 1 ||
            !ppInputConnections || !ppOutputConnections ||
            !ppInputConnections[0] || !ppOutputConnections[0]) {
            return E_INVALIDARG;
        }
        IAudioMediaType* inFmt = ppInputConnections[0]->pFormat;
        IAudioMediaType* outFmt = ppOutputConnections[0]->pFormat;
        if (!IsValidStereo32(inFmt) || !IsValidStereo32(outFmt) || !FormatsMatch(inFmt, outFmt)) {
            return APOERR_FORMAT_NOT_SUPPORTED;
        }
        UNCOMPRESSEDAUDIOFORMAT u = {};
        if (SUCCEEDED(inFmt->GetUncompressedAudioFormat(&u))) {
            channels_ = u.dwSamplesPerFrame;
            isPcm32_ = (u.guidFormatType == KSDATAFORMAT_SUBTYPE_PCM);
            drc_.Configure(u.fFramesPerSecond);
        }
        locked_ = true;
        return S_OK;
    }

    STDMETHOD(UnlockForProcess)() override {
        if (!locked_) return APOERR_ALREADY_UNLOCKED;
        locked_ = false;
        return S_OK;
    }

    // IAudioProcessingObjectRT (real-time audio thread)
    STDMETHOD_(void, APOProcess)(
        UINT32 u32NumInputConnections,
        APO_CONNECTION_PROPERTY** ppInputConnections,
        UINT32 u32NumOutputConnections,
        APO_CONNECTION_PROPERTY** ppOutputConnections) override {
        if (u32NumInputConnections == 0 || u32NumOutputConnections == 0) return;
        APO_CONNECTION_PROPERTY* in = ppInputConnections[0];
        APO_CONNECTION_PROPERTY* out = ppOutputConnections[0];
        if (!in || !out) return;

        UINT32 frames = in->u32ValidFrameCount;
        out->u32ValidFrameCount = frames;
        out->u32BufferFlags = in->u32BufferFlags;

        if (in->u32BufferFlags == BUFFER_SILENT || frames == 0) {
            if (out->pBuffer != in->pBuffer && frames > 0) {
                memset(reinterpret_cast<void*>(out->pBuffer), 0, frames * 2 * sizeof(float));
            }
            return;
        }

        if (!isPcm32_) {
            float* src = reinterpret_cast<float*>(in->pBuffer);
            float* dst = reinterpret_cast<float*>(out->pBuffer);
            if (dst != src) {
                memcpy(dst, src, frames * 2 * sizeof(float));
            }
            if (!bypass_) {
                drc_.ProcessStereo(dst, frames);
            }
        } else {
            const int32_t* src = reinterpret_cast<const int32_t*>(in->pBuffer);
            int32_t* dst = reinterpret_cast<int32_t*>(out->pBuffer);
            if (bypass_) {
                if (dst != src) {
                    memcpy(dst, src, frames * 2 * sizeof(int32_t));
                }
                return;
            }
            constexpr float kToFloat = 1.0f / 2147483648.0f;
            constexpr float kToInt32 = 2147483647.0f;
            float tmp[512];
            UINT32 pos = 0;
            while (pos < frames) {
                UINT32 chunk = (frames - pos > 256) ? 256 : (frames - pos);
                for (UINT32 i = 0; i < chunk * 2; i++) {
                    tmp[i] = static_cast<float>(src[pos * 2 + i]) * kToFloat;
                }
                drc_.ProcessStereo(tmp, chunk);
                for (UINT32 i = 0; i < chunk * 2; i++) {
                    float s = tmp[i];
                    if (s > 1.0f) s = 1.0f; else if (s < -1.0f) s = -1.0f;
                    dst[pos * 2 + i] = static_cast<int32_t>(s * kToInt32);
                }
                pos += chunk;
            }
        }
    }

    STDMETHOD_(UINT32, CalcInputFrames)(UINT32 u32OutputFrameCount) override {
        return u32OutputFrameCount;
    }

    STDMETHOD_(UINT32, CalcOutputFrames)(UINT32 u32InputFrameCount) override {
        return u32InputFrameCount;
    }

    // IAudioSystemEffects2
    STDMETHOD(GetEffectsList)(LPGUID* ppEffectsIds, UINT* pcEffects, HANDLE Event) override {
        UNREFERENCED_PARAMETER(Event);
        if (!ppEffectsIds || !pcEffects) return E_POINTER;
        if (bypass_) {
            *ppEffectsIds = nullptr;
            *pcEffects = 0;
            return S_OK;
        }
        LPGUID list = static_cast<LPGUID>(CoTaskMemAlloc(sizeof(GUID)));
        if (!list) return E_OUTOFMEMORY;
        list[0] = GUID_JinlonDrcEffect;
        *ppEffectsIds = list;
        *pcEffects = 1;
        return S_OK;
    }

private:
    InnerUnknown inner_;
    IUnknown* outer_;
    volatile LONG refCount_;
    bool initialized_;
    bool locked_;
    bool bypass_;
    bool isPcm32_;
    UINT32 channels_;
    IUnknown* ftm_;
    jinlon::ThreeBandDrc drc_;
};

class CJinlonClassFactory : public IClassFactory {
public:
    CJinlonClassFactory() : refCount_(1) { InterlockedIncrement(&g_dllRefs); }
    ~CJinlonClassFactory() { InterlockedDecrement(&g_dllRefs); }

    STDMETHOD(QueryInterface)(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHOD_(ULONG, AddRef)() override { return static_cast<ULONG>(InterlockedIncrement(&refCount_)); }
    STDMETHOD_(ULONG, Release)() override {
        ULONG r = static_cast<ULONG>(InterlockedDecrement(&refCount_));
        if (r == 0) delete this;
        return r;
    }
    STDMETHOD(CreateInstance)(IUnknown* pOuter, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (pOuter && riid != __uuidof(IUnknown)) {
            return CLASS_E_NOAGGREGATION;
        }
        CJinlonDrcApo* obj = new (std::nothrow) CJinlonDrcApo(pOuter);
        if (!obj) return E_OUTOFMEMORY;
        HRESULT hr = obj->NonDelegatingQueryInterface(riid, ppv);
        obj->NonDelegatingRelease();
        return hr;
    }
    STDMETHOD(LockServer)(BOOL fLock) override {
        if (fLock) InterlockedIncrement(&g_dllRefs);
        else InterlockedDecrement(&g_dllRefs);
        return S_OK;
    }
private:
    volatile LONG refCount_;
};

extern "C" {

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID reserved) {
    UNREFERENCED_PARAMETER(reserved);
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hInst);
    }
    return TRUE;
}

STDAPI DllCanUnloadNow(void) {
    return (g_dllRefs == 0) ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (rclsid != CLSID_JinlonDrcApo) return CLASS_E_CLASSNOTAVAILABLE;
    CJinlonClassFactory* cf = new (std::nothrow) CJinlonClassFactory();
    if (!cf) return E_OUTOFMEMORY;
    HRESULT hr = cf->QueryInterface(riid, ppv);
    cf->Release();
    return hr;
}

} // extern "C"
