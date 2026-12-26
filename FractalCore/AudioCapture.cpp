#include "AudioCapture.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <propidl.h>
#include <wrl/client.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "mmdevapi.lib")
#endif

namespace Fractal
{
#ifdef _WIN32
    namespace
    {
        using Microsoft::WRL::ComPtr;

        // Avoids linking propsys.lib / INITGUID for PKEY_Device_FriendlyName and KS format GUIDs.
        constexpr PROPERTYKEY kDeviceFriendlyNameKey{
            { 0xa45c254eu, 0xdf1cu, 0x4efdu, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } },
            14u
        };
        constexpr GUID kSubtypeIeeeFloat{
            0x00000003u, 0x0000u, 0x0010u, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }
        };
        constexpr GUID kSubtypePcm{
            0x00000001u, 0x0000u, 0x0010u, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 }
        };

        struct ScopedAudioComMta
        {
            HRESULT hr{ S_OK };
            bool initializedHere{ false };

            ScopedAudioComMta() noexcept
            {
                APTTYPE aptType{};
                APTTYPEQUALIFIER aptQual{};
                if (SUCCEEDED(CoGetApartmentType(&aptType, &aptQual)))
                {
                    return;
                }
                hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (SUCCEEDED(hr))
                {
                    initializedHere = true;
                }
            }

            bool Ok() const noexcept
            {
                return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
            }

            ~ScopedAudioComMta() noexcept
            {
                if (initializedHere) CoUninitialize();
            }
        };

        std::wstring QueryDeviceFriendlyName(IMMDevice* device)
        {
            if (!device) return L"Audio Device";
            ComPtr<IPropertyStore> props;
            if (FAILED(device->OpenPropertyStore(STGM_READ, &props)) || !props)
            {
                return L"Audio Device";
            }
            PROPVARIANT var{};
            PropVariantInit(&var);
            std::wstring name = L"Audio Device";
            if (SUCCEEDED(props->GetValue(kDeviceFriendlyNameKey, &var)))
            {
                if (var.vt == VT_LPWSTR && var.pwszVal && var.pwszVal[0] != L'\0')
                {
                    name = var.pwszVal;
                }
            }
            PropVariantClear(&var);
            return name;
        }

        // Tracks default render device changes without dangling pointers back to the capture thread.
        class DefaultRenderNotificationClient final : public IMMNotificationClient
        {
        public:
            explicit DefaultRenderNotificationClient(std::shared_ptr<std::atomic<bool>> reopenFlag) noexcept
                : m_reopenFlag(std::move(reopenFlag))
            {
            }

            ULONG STDMETHODCALLTYPE AddRef() override
            {
                return static_cast<ULONG>(m_refCount.fetch_add(1, std::memory_order_relaxed) + 1);
            }

            ULONG STDMETHODCALLTYPE Release() override
            {
                const LONG remaining = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
                if (remaining == 0)
                {
                    delete this;
                    return 0;
                }
                return static_cast<ULONG>(remaining);
            }

            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override
            {
                if (!ppvObject) return E_POINTER;
                if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient))
                {
                    *ppvObject = static_cast<IMMNotificationClient*>(this);
                    AddRef();
                    return S_OK;
                }
                *ppvObject = nullptr;
                return E_NOINTERFACE;
            }

            HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
            HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
            HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
            HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

            HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override
            {
                if (flow == eRender && (role == eConsole || role == eMultimedia) && m_reopenFlag)
                {
                    m_reopenFlag->store(true, std::memory_order_release);
                }
                return S_OK;
            }

        private:
            std::atomic<LONG> m_refCount{ 1 };
            std::shared_ptr<std::atomic<bool>> m_reopenFlag;
        };

        enum class SampleEncoding
        {
            Float32,
            Pcm16,
            Pcm24,
            Pcm32,
            Unsupported
        };

        SampleEncoding DetectSampleEncoding(const WAVEFORMATEX* wfx) noexcept
        {
            if (!wfx || wfx->nChannels == 0 || wfx->nSamplesPerSec == 0)
            {
                return SampleEncoding::Unsupported;
            }
            if (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && wfx->wBitsPerSample == 32)
            {
                return SampleEncoding::Float32;
            }
            if (wfx->wFormatTag == WAVE_FORMAT_PCM)
            {
                if (wfx->wBitsPerSample == 16) return SampleEncoding::Pcm16;
                if (wfx->wBitsPerSample == 24) return SampleEncoding::Pcm24;
                if (wfx->wBitsPerSample == 32) return SampleEncoding::Pcm32;
            }
            if (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wfx->cbSize >= 22)
            {
                const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wfx);
                if (IsEqualGUID(ext->SubFormat, kSubtypeIeeeFloat) && wfx->wBitsPerSample == 32)
                {
                    return SampleEncoding::Float32;
                }
                if (IsEqualGUID(ext->SubFormat, kSubtypePcm))
                {
                    if (wfx->wBitsPerSample == 16) return SampleEncoding::Pcm16;
                    if (wfx->wBitsPerSample == 24) return SampleEncoding::Pcm24;
                    if (wfx->wBitsPerSample == 32) return SampleEncoding::Pcm32;
                }
            }
            return SampleEncoding::Unsupported;
        }

        void DownmixPacketToMono(
            const BYTE* raw,
            UINT32 frames,
            uint16_t channels,
            SampleEncoding encoding,
            std::vector<float>& scratchMono)
        {
            scratchMono.resize(frames);
            if (frames == 0 || channels == 0) return;
            const float invCh = 1.0f / static_cast<float>(channels);

            switch (encoding)
            {
            case SampleEncoding::Float32:
            {
                const auto* src = reinterpret_cast<const float*>(raw);
                for (UINT32 f = 0; f < frames; ++f)
                {
                    float sum = 0.0f;
                    const size_t base = static_cast<size_t>(f) * channels;
                    for (uint16_t c = 0; c < channels; ++c)
                    {
                        const float s = src[base + c];
                        sum += std::isfinite(s) ? s : 0.0f;
                    }
                    scratchMono[f] = sum * invCh;
                }
                break;
            }
            case SampleEncoding::Pcm16:
            {
                const auto* src = reinterpret_cast<const int16_t*>(raw);
                constexpr float kScale = 1.0f / 32768.0f;
                for (UINT32 f = 0; f < frames; ++f)
                {
                    float sum = 0.0f;
                    const size_t base = static_cast<size_t>(f) * channels;
                    for (uint16_t c = 0; c < channels; ++c)
                    {
                        sum += static_cast<float>(src[base + c]) * kScale;
                    }
                    scratchMono[f] = sum * invCh;
                }
                break;
            }
            case SampleEncoding::Pcm24:
            {
                constexpr float kScale = 1.0f / 8388608.0f;
                for (UINT32 f = 0; f < frames; ++f)
                {
                    float sum = 0.0f;
                    const BYTE* framePtr = raw + static_cast<size_t>(f) * channels * 3u;
                    for (uint16_t c = 0; c < channels; ++c)
                    {
                        const BYTE* p = framePtr + static_cast<size_t>(c) * 3u;
                        int32_t v = (static_cast<int32_t>(p[0])) |
                                    (static_cast<int32_t>(p[1]) << 8) |
                                    (static_cast<int32_t>(p[2]) << 16);
                        if (v & 0x00800000) v |= 0xFF000000;
                        sum += static_cast<float>(v) * kScale;
                    }
                    scratchMono[f] = sum * invCh;
                }
                break;
            }
            case SampleEncoding::Pcm32:
            {
                const auto* src = reinterpret_cast<const int32_t*>(raw);
                constexpr float kScale = 1.0f / 2147483648.0f;
                for (UINT32 f = 0; f < frames; ++f)
                {
                    float sum = 0.0f;
                    const size_t base = static_cast<size_t>(f) * channels;
                    for (uint16_t c = 0; c < channels; ++c)
                    {
                        sum += static_cast<float>(src[base + c]) * kScale;
                    }
                    scratchMono[f] = sum * invCh;
                }
                break;
            }
            case SampleEncoding::Unsupported:
            default:
                std::fill(scratchMono.begin(), scratchMono.end(), 0.0f);
                break;
            }
        }

        std::wstring FormatWasapiError(HRESULT hr, bool isLoopback)
        {
            if (hr == E_ACCESSDENIED && !isLoopback)
            {
                return L"Microphone access denied in Windows Privacy Settings — switch to System Audio Loopback.";
            }
            if (hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
            {
                return isLoopback
                    ? L"No active audio playback device found for loopback capture."
                    : L"Selected microphone or audio input device is not available.";
            }
            if (hr == AUDCLNT_E_DEVICE_IN_USE)
            {
                return L"Audio device is currently in exclusive use by another application.";
            }
            return isLoopback
                ? L"Unable to start system audio loopback capture."
                : L"Unable to start audio input capture.";
        }
    }
#endif

    std::vector<AudioInputDevice> EnumerateAudioSources()
    {
        std::vector<AudioInputDevice> devices;
        devices.push_back(AudioInputDevice{
            L"",
            L"Default System Audio (Loopback)",
            true,
            true
        });

#ifdef _WIN32
        ScopedAudioComMta com;
        if (!com.Ok()) return devices;

        ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(
                __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                IID_PPV_ARGS(&enumerator))) || !enumerator)
        {
            return devices;
        }

        auto appendFlow = [&](EDataFlow flow, bool isLoopback, const wchar_t* prefix)
        {
            ComPtr<IMMDeviceCollection> collection;
            if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection)) || !collection)
            {
                return;
            }
            UINT count = 0;
            if (FAILED(collection->GetCount(&count))) return;
            for (UINT i = 0; i < count; ++i)
            {
                ComPtr<IMMDevice> dev;
                if (FAILED(collection->Item(i, &dev)) || !dev) continue;
                LPWSTR rawId = nullptr;
                if (FAILED(dev->GetId(&rawId)) || !rawId) continue;
                std::wstring id(rawId);
                CoTaskMemFree(rawId);

                const std::wstring friendly = QueryDeviceFriendlyName(dev.Get());
                devices.push_back(AudioInputDevice{
                    std::move(id),
                    std::wstring(prefix) + friendly,
                    isLoopback,
                    false
                });
            }
        };

        appendFlow(eRender, true, L"Loopback: ");
        appendFlow(eCapture, false, L"Mic / Input: ");
#endif
        return devices;
    }

    AudioCaptureEngine::~AudioCaptureEngine()
    {
        Stop();
    }

    std::wstring AudioCaptureEngine::ActiveDeviceLabel() const
    {
        std::lock_guard lock(m_statusMutex);
        return m_activeDeviceLabel;
    }

    std::wstring AudioCaptureEngine::LastError() const
    {
        std::lock_guard lock(m_statusMutex);
        return m_lastError;
    }

    void AudioCaptureEngine::SetActiveDeviceLabel(std::wstring label)
    {
        std::lock_guard lock(m_statusMutex);
        m_activeDeviceLabel = std::move(label);
    }

    void AudioCaptureEngine::SetLastError(std::wstring error)
    {
        std::lock_guard lock(m_statusMutex);
        m_lastError = std::move(error);
    }

    void AudioCaptureEngine::PushMonoSamples(const float* samples, size_t count) noexcept
    {
        if (!samples || count == 0) return;
        const uint32_t write = m_writeIdx.load(std::memory_order_relaxed);
        const uint32_t read = m_readIdx.load(std::memory_order_acquire);
        const uint32_t used = write - read;
        const uint32_t freeSpace = (used < kRingCapacity) ? static_cast<uint32_t>(kRingCapacity - used) : 0u;
        const size_t toWrite = std::min<size_t>(count, freeSpace);
        if (toWrite == 0) return;

        // If more samples arrive than remaining free space, write the newest tail.
        const size_t srcOffset = count - toWrite;
        for (size_t i = 0; i < toWrite; ++i)
        {
            m_ring[(write + i) & (kRingCapacity - 1)] = samples[srcOffset + i];
        }
        m_writeIdx.store(write + static_cast<uint32_t>(toWrite), std::memory_order_release);
    }

    void AudioCaptureEngine::PushSilenceSamples(size_t count) noexcept
    {
        if (count == 0) return;
        const uint32_t write = m_writeIdx.load(std::memory_order_relaxed);
        const uint32_t read = m_readIdx.load(std::memory_order_acquire);
        const uint32_t used = write - read;
        const uint32_t freeSpace = (used < kRingCapacity) ? static_cast<uint32_t>(kRingCapacity - used) : 0u;
        const size_t toWrite = std::min<size_t>(count, freeSpace);
        for (size_t i = 0; i < toWrite; ++i)
        {
            m_ring[(write + i) & (kRingCapacity - 1)] = 0.0f;
        }
        if (toWrite > 0)
        {
            m_writeIdx.store(write + static_cast<uint32_t>(toWrite), std::memory_order_release);
        }
    }

    size_t AudioCaptureEngine::DrainSamples(std::vector<float>& outMono, uint32_t& outSampleRate)
    {
        outSampleRate = m_sampleRate.load(std::memory_order_acquire);
        const uint32_t write = m_writeIdx.load(std::memory_order_acquire);
        const uint32_t read = m_readIdx.load(std::memory_order_relaxed);
        const uint32_t available = write - read;
        if (available == 0)
        {
            outMono.clear();
            return 0;
        }
        const size_t count = std::min<size_t>(available, kRingCapacity);
        outMono.resize(count);
        for (size_t i = 0; i < count; ++i)
        {
            outMono[i] = m_ring[(read + i) & (kRingCapacity - 1)];
        }
        m_readIdx.store(read + static_cast<uint32_t>(count), std::memory_order_release);
        return count;
    }

    bool AudioCaptureEngine::Start(const std::wstring& deviceId, bool isLoopback)
    {
        Stop();

        m_writeIdx.store(0, std::memory_order_relaxed);
        m_readIdx.store(0, std::memory_order_relaxed);
        m_stopRequested.store(false, std::memory_order_release);
        m_initDone.store(false, std::memory_order_release);
        m_initOk.store(false, std::memory_order_release);
        SetLastError({});
        SetActiveDeviceLabel({});

#ifndef _WIN32
        (void)deviceId;
        (void)isLoopback;
        SetLastError(L"WASAPI live audio capture requires Windows.");
        return false;
#else
        m_thread = std::thread([this, deviceId, isLoopback]()
        {
            CaptureThreadMain(deviceId, isLoopback);
        });

        // Wait briefly for initial stream open so caller knows immediately whether capture succeeded.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!m_initDone.load(std::memory_order_acquire) &&
               std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        if (!m_initDone.load(std::memory_order_acquire))
        {
            SetLastError(L"Timed out while initializing audio capture device.");
            Stop();
            return false;
        }
        if (!m_initOk.load(std::memory_order_acquire))
        {
            Stop();
            return false;
        }
        return true;
#endif
    }

    void AudioCaptureEngine::Stop()
    {
        m_stopRequested.store(true, std::memory_order_release);
        if (m_thread.joinable())
        {
            m_thread.join();
        }
        m_running.store(false, std::memory_order_release);
    }

    void AudioCaptureEngine::CaptureThreadMain(std::wstring deviceId, bool isLoopback)
    {
#ifndef _WIN32
        (void)deviceId;
        (void)isLoopback;
        m_initOk.store(false, std::memory_order_release);
        m_initDone.store(true, std::memory_order_release);
#else
        ScopedAudioComMta com;
        if (!com.Ok())
        {
            SetLastError(L"Failed to initialize Windows COM for audio capture.");
            m_initOk.store(false, std::memory_order_release);
            m_initDone.store(true, std::memory_order_release);
            return;
        }

        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT hr = CoCreateInstance(
            __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
            IID_PPV_ARGS(&enumerator));
        if (FAILED(hr) || !enumerator)
        {
            SetLastError(L"Windows Core Audio device enumerator unavailable.");
            m_initOk.store(false, std::memory_order_release);
            m_initDone.store(true, std::memory_order_release);
            return;
        }

        const bool trackDefaultRender = isLoopback && deviceId.empty();
        auto reopenRequested = std::make_shared<std::atomic<bool>>(false);
        ComPtr<DefaultRenderNotificationClient> notifClient;
        bool notifRegistered = false;
        if (trackDefaultRender)
        {
            notifClient.Attach(new DefaultRenderNotificationClient(reopenRequested));
            if (SUCCEEDED(enumerator->RegisterEndpointNotificationCallback(notifClient.Get())))
            {
                notifRegistered = true;
            }
        }
        struct UnregisterGuard
        {
            IMMDeviceEnumerator* en{ nullptr };
            IMMNotificationClient* cl{ nullptr };
            bool active{ false };
            ~UnregisterGuard() noexcept
            {
                if (active && en && cl) en->UnregisterEndpointNotificationCallback(cl);
            }
        } notifGuard{ enumerator.Get(), notifClient.Get(), notifRegistered };

        bool firstOpen = true;
        std::vector<float> scratchMono;
        scratchMono.reserve(2048);

        while (!m_stopRequested.load(std::memory_order_acquire))
        {
            reopenRequested->store(false, std::memory_order_release);

            ComPtr<IMMDevice> device;
            if (deviceId.empty())
            {
                hr = enumerator->GetDefaultAudioEndpoint(isLoopback ? eRender : eCapture, eConsole, &device);
            }
            else
            {
                hr = enumerator->GetDevice(deviceId.c_str(), &device);
            }

            if (FAILED(hr) || !device)
            {
                SetLastError(FormatWasapiError(hr, isLoopback));
                if (firstOpen)
                {
                    m_initOk.store(false, std::memory_order_release);
                    m_initDone.store(true, std::memory_order_release);
                    return;
                }
                // Wait briefly and retry if hot-swapping default device.
                for (int i = 0; i < 20 && !m_stopRequested.load(std::memory_order_acquire); ++i)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(25));
                }
                continue;
            }

            ComPtr<IAudioClient> audioClient;
            hr = device->Activate(
                __uuidof(IAudioClient),
                CLSCTX_ALL,
                nullptr,
                reinterpret_cast<void**>(audioClient.GetAddressOf()));
            if (FAILED(hr) || !audioClient)
            {
                SetLastError(FormatWasapiError(hr, isLoopback));
                if (firstOpen)
                {
                    m_initOk.store(false, std::memory_order_release);
                    m_initDone.store(true, std::memory_order_release);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }

            WAVEFORMATEX* rawMixFmt = nullptr;
            hr = audioClient->GetMixFormat(&rawMixFmt);
            if (FAILED(hr) || !rawMixFmt)
            {
                SetLastError(FormatWasapiError(hr, isLoopback));
                if (firstOpen)
                {
                    m_initOk.store(false, std::memory_order_release);
                    m_initDone.store(true, std::memory_order_release);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }
            struct MixFmtGuard { WAVEFORMATEX* p; ~MixFmtGuard() noexcept { if (p) CoTaskMemFree(p); } } fmtGuard{ rawMixFmt };

            const SampleEncoding encoding = DetectSampleEncoding(rawMixFmt);
            if (encoding == SampleEncoding::Unsupported)
            {
                SetLastError(L"Audio endpoint format is not supported by WASAPI capture.");
                if (firstOpen)
                {
                    m_initOk.store(false, std::memory_order_release);
                    m_initDone.store(true, std::memory_order_release);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }

            struct EventGuard
            {
                HANDLE h{ nullptr };
                ~EventGuard() noexcept { if (h) CloseHandle(h); }
            } captureEvent{};

            bool useEventCallback = false;
            const REFERENCE_TIME bufferDuration = 1000000; // 100 ms shared buffer
            if (isLoopback)
            {
                hr = audioClient->Initialize(
                    AUDCLNT_SHAREMODE_SHARED,
                    AUDCLNT_STREAMFLAGS_LOOPBACK,
                    bufferDuration,
                    0,
                    rawMixFmt,
                    nullptr);
            }
            else
            {
                // Prefer shared event-driven capture for microphone/line-in inputs,
                // falling back to shared polling mode if the endpoint rejects event callbacks.
                captureEvent.h = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                if (captureEvent.h)
                {
                    hr = audioClient->Initialize(
                        AUDCLNT_SHAREMODE_SHARED,
                        AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                        bufferDuration,
                        0,
                        rawMixFmt,
                        nullptr);
                    if (SUCCEEDED(hr))
                    {
                        hr = audioClient->SetEventHandle(captureEvent.h);
                        if (SUCCEEDED(hr))
                        {
                            useEventCallback = true;
                        }
                    }
                }
                if (!useEventCallback && hr != E_ACCESSDENIED)
                {
                    audioClient.Reset();
                    hr = device->Activate(
                        __uuidof(IAudioClient),
                        CLSCTX_ALL,
                        nullptr,
                        reinterpret_cast<void**>(audioClient.GetAddressOf()));
                    if (SUCCEEDED(hr) && audioClient)
                    {
                        hr = audioClient->Initialize(
                            AUDCLNT_SHAREMODE_SHARED,
                            0u,
                            bufferDuration,
                            0,
                            rawMixFmt,
                            nullptr);
                    }
                }
            }
            if (FAILED(hr))
            {
                SetLastError(FormatWasapiError(hr, isLoopback));
                if (firstOpen)
                {
                    m_initOk.store(false, std::memory_order_release);
                    m_initDone.store(true, std::memory_order_release);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }

            ComPtr<IAudioCaptureClient> captureClient;
            hr = audioClient->GetService(
                __uuidof(IAudioCaptureClient),
                reinterpret_cast<void**>(captureClient.GetAddressOf()));
            if (FAILED(hr) || !captureClient)
            {
                SetLastError(FormatWasapiError(hr, isLoopback));
                if (firstOpen)
                {
                    m_initOk.store(false, std::memory_order_release);
                    m_initDone.store(true, std::memory_order_release);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }

            hr = audioClient->Start();
            if (FAILED(hr))
            {
                SetLastError(FormatWasapiError(hr, isLoopback));
                if (firstOpen)
                {
                    m_initOk.store(false, std::memory_order_release);
                    m_initDone.store(true, std::memory_order_release);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                continue;
            }

            const uint32_t sampleRate = rawMixFmt->nSamplesPerSec;
            const uint16_t channels = rawMixFmt->nChannels;
            m_sampleRate.store(sampleRate, std::memory_order_release);

            const std::wstring friendly = QueryDeviceFriendlyName(device.Get());
            SetActiveDeviceLabel(friendly + (isLoopback ? L" (Loopback)" : L" (Input)"));
            SetLastError({});
            m_running.store(true, std::memory_order_release);

            if (firstOpen)
            {
                firstOpen = false;
                m_initOk.store(true, std::memory_order_release);
                m_initDone.store(true, std::memory_order_release);
            }

            auto lastPacketTime = std::chrono::steady_clock::now();
            auto lastSilencePush = lastPacketTime;
            bool streamInvalidated = false;

            while (!m_stopRequested.load(std::memory_order_acquire) &&
                   !reopenRequested->load(std::memory_order_acquire))
            {
                UINT32 packetFrames = 0;
                hr = captureClient->GetNextPacketSize(&packetFrames);
                if (FAILED(hr))
                {
                    if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING)
                    {
                        streamInvalidated = true;
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    continue;
                }

                if (packetFrames == 0)
                {
                    const auto now = std::chrono::steady_clock::now();
                    if (now - lastPacketTime >= std::chrono::milliseconds(25))
                    {
                        const double silentDt = std::chrono::duration<double>(now - lastSilencePush).count();
                        if (silentDt >= 0.012)
                        {
                            const size_t silentFrames = static_cast<size_t>(
                                std::clamp(silentDt * static_cast<double>(sampleRate), 1.0, 2048.0));
                            PushSilenceSamples(silentFrames);
                            lastSilencePush = now;
                        }
                    }
                    if (useEventCallback && captureEvent.h)
                    {
                        WaitForSingleObject(captureEvent.h, 20u);
                    }
                    else
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds(8));
                    }
                    continue;
                }

                while (packetFrames > 0 && !m_stopRequested.load(std::memory_order_acquire))
                {
                    BYTE* data = nullptr;
                    UINT32 numFrames = 0;
                    DWORD flags = 0;
                    hr = captureClient->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
                    if (FAILED(hr))
                    {
                        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING)
                        {
                            streamInvalidated = true;
                        }
                        break;
                    }

                    if (numFrames > 0)
                    {
                        if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || !data)
                        {
                            PushSilenceSamples(numFrames);
                        }
                        else
                        {
                            DownmixPacketToMono(data, numFrames, channels, encoding, scratchMono);
                            PushMonoSamples(scratchMono.data(), scratchMono.size());
                        }
                        lastPacketTime = std::chrono::steady_clock::now();
                        lastSilencePush = lastPacketTime;
                    }

                    captureClient->ReleaseBuffer(numFrames);
                    if (streamInvalidated) break;

                    hr = captureClient->GetNextPacketSize(&packetFrames);
                    if (FAILED(hr))
                    {
                        if (hr == AUDCLNT_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_SERVICE_NOT_RUNNING)
                        {
                            streamInvalidated = true;
                        }
                        break;
                    }
                }

                if (streamInvalidated) break;
            }

            audioClient->Stop();

            if (!trackDefaultRender && streamInvalidated && !m_stopRequested.load(std::memory_order_acquire))
            {
                SetLastError(L"Audio device disconnected.");
                break;
            }
        }

        m_running.store(false, std::memory_order_release);
#endif
    }
}
