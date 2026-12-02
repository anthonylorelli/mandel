#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <oaidl.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <strmif.h>
#include <codecapi.h>
#include <d3d11.h>
#include <wrl/client.h>

#include "MovieWriter.h"
#include "Mp4Muxer.h"
#include "VideoBitstream.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <utility>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

namespace Mandelbrot
{
    using Microsoft::WRL::ComPtr;
    using namespace detail;

    namespace
    {
        constexpr DWORD kDefaultOutputBufferBytes = 4 * 1024 * 1024;
        constexpr DWORD kMaxOutputBufferBytes = 64 * 1024 * 1024;
        constexpr auto kAsyncEventTimeout = std::chrono::seconds(30);

        void Check(HRESULT hr, const char* context = "Movie video encoding failed")
        {
            if (FAILED(hr))
            {
                std::ostringstream text;
                text << context << " (0x" << std::hex << static_cast<uint32_t>(hr) << ").";
                throw std::runtime_error(text.str());
            }
        }

        struct ScopedComInit
        {
            HRESULT status{ CoInitializeEx(nullptr, COINIT_MULTITHREADED) };
            DWORD ownerThread{ GetCurrentThreadId() };

            bool Ok() const noexcept
            {
                return SUCCEEDED(status) || status == RPC_E_CHANGED_MODE;
            }

            ~ScopedComInit() noexcept
            {
                if (SUCCEEDED(status) && GetCurrentThreadId() == ownerThread)
                {
                    CoUninitialize();
                }
            }
        };

        // Ensures the calling thread has an initialized COM apartment without churning
        // CoInitializeEx/CoUninitialize on every encoded frame when already initialized.
        struct ScopedThreadComGuard
        {
            HRESULT status{ S_OK };
            bool initializedHere{ false };
            DWORD ownerThread{ GetCurrentThreadId() };

            ScopedThreadComGuard() noexcept
            {
                APTTYPE aptType{};
                APTTYPEQUALIFIER aptQual{};
                if (SUCCEEDED(CoGetApartmentType(&aptType, &aptQual)))
                {
                    return;
                }
                status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (SUCCEEDED(status))
                {
                    initializedHere = true;
                }
            }

            bool Ok() const noexcept
            {
                return SUCCEEDED(status) || status == RPC_E_CHANGED_MODE;
            }

            ~ScopedThreadComGuard() noexcept
            {
                if (initializedHere && GetCurrentThreadId() == ownerThread)
                {
                    CoUninitialize();
                }
            }
        };

        struct MediaFoundationSession
        {
            bool started{ false };

            void Start()
            {
                if (!started)
                {
                    Check(MFStartup(MF_VERSION), "Media Foundation initialization failed");
                    started = true;
                }
            }

            ~MediaFoundationSession() noexcept
            {
                if (started)
                {
                    MFShutdown();
                }
            }
        };

        struct ScopedActivate
        {
            IMFActivate* activate{ nullptr };

            void Reset(IMFActivate* next = nullptr) noexcept
            {
                if (activate)
                {
                    activate->ShutdownObject();
                    activate->Release();
                }
                activate = next;
            }

            ~ScopedActivate() noexcept { Reset(); }
        };

        struct ActivateListGuard
        {
            IMFActivate** list{ nullptr };
            UINT32 count{ 0 };

            ~ActivateListGuard() noexcept
            {
                if (list)
                {
                    for (UINT32 i = 0; i < count; ++i)
                    {
                        if (list[i]) list[i]->Release();
                    }
                    CoTaskMemFree(list);
                }
            }
        };

        // Self-contained COM callback for BeginGetEvent/EndGetEvent so cancellation or timeout
        // teardown in MovieWriter::Impl cannot dangle if MF delivers a late callback.
        class AsyncEventWaiter final : public IMFAsyncCallback
        {
        public:
            AsyncEventWaiter()
                : m_event(CreateEventW(nullptr, TRUE, FALSE, nullptr))
            {
                if (!m_event)
                {
                    Check(HRESULT_FROM_WIN32(GetLastError()), "Failed to create encoder event handle");
                }
            }

            ~AsyncEventWaiter() noexcept
            {
                if (m_event) CloseHandle(m_event);
            }

            STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
            {
                if (!ppv) return E_POINTER;
                if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFAsyncCallback))
                {
                    *ppv = static_cast<IMFAsyncCallback*>(this);
                    AddRef();
                    return S_OK;
                }
                *ppv = nullptr;
                return E_NOINTERFACE;
            }

            STDMETHODIMP_(ULONG) AddRef() override
            {
                return m_refCount.fetch_add(1, std::memory_order_relaxed) + 1;
            }

            STDMETHODIMP_(ULONG) Release() override
            {
                const ULONG remaining = m_refCount.fetch_sub(1, std::memory_order_acq_rel) - 1;
                if (remaining == 0) delete this;
                return remaining;
            }

            STDMETHODIMP GetParameters(DWORD* pdwFlags, DWORD* pdwQueue) override
            {
                if (!pdwFlags || !pdwQueue) return E_POINTER;
                *pdwFlags = 0;
                *pdwQueue = MFASYNC_CALLBACK_QUEUE_MULTITHREADED;
                return S_OK;
            }

            STDMETHODIMP Invoke(IMFAsyncResult* pAsyncResult) override
            {
                {
                    std::lock_guard lock(m_mutex);
                    if (!m_abandoned)
                    {
                        m_result = pAsyncResult;
                    }
                }
                SetEvent(m_event);
                return S_OK;
            }

            void Abandon() noexcept
            {
                ComPtr<IMFAsyncResult> stale;
                {
                    std::lock_guard lock(m_mutex);
                    m_abandoned = true;
                    stale = std::move(m_result);
                }
                SetEvent(m_event);
            }

            HANDLE EventHandle() const noexcept { return m_event; }

            ComPtr<IMFAsyncResult> TakeResult()
            {
                std::lock_guard lock(m_mutex);
                return std::move(m_result);
            }

        private:
            std::atomic<ULONG> m_refCount{ 1 };
            std::mutex m_mutex;
            HANDLE m_event{ nullptr };
            bool m_abandoned{ false };
            ComPtr<IMFAsyncResult> m_result;
        };

        void CopyAttributeIfMissing(IMFAttributes* src, IMFAttributes* dst, REFGUID key) noexcept
        {
            if (!src || !dst) return;
            PROPVARIANT item{};
            PropVariantInit(&item);
            if (FAILED(dst->GetItem(key, nullptr)) && SUCCEEDED(src->GetItem(key, &item)))
            {
                dst->SetItem(key, item);
            }
            PropVariantClear(&item);
        }

        void ConfigureCodecApiProperties(IMFTransform* candidate) noexcept
        {
            ComPtr<ICodecAPI> codecApi;
            if (FAILED(candidate->QueryInterface(IID_PPV_ARGS(&codecApi))) || !codecApi) return;

            VARIANT bFrames{};
            bFrames.vt = VT_UI4;
            bFrames.ulVal = 0;
            codecApi->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &bFrames);

            VARIANT lowLat{};
            lowLat.vt = VT_BOOL;
            lowLat.boolVal = VARIANT_TRUE;
            codecApi->SetValue(&CODECAPI_AVEncCommonLowLatency, &lowLat);
        }
    }

    struct MovieWriter::Impl
    {
        // Member declaration order enforces reverse teardown:
        // pendingEventWaiter -> eventGen -> mft -> chosenActivate -> D3D/DXGI -> mfSession -> comInit.
        ScopedComInit comInit;
        MediaFoundationSession mfSession;
        ComPtr<ID3D11Device> d3dDevice;
        ComPtr<ID3D11DeviceContext> d3dContext;
        ComPtr<IMFDXGIDeviceManager> dxgiManager;
        ScopedActivate chosenActivate;
        ComPtr<IMFTransform> mft;
        ComPtr<IMFMediaEventGenerator> eventGen;
        ComPtr<AsyncEventWaiter> pendingEventWaiter;

        Mp4FileWriter muxer;
        const std::atomic<bool>* cancelToken{ nullptr };
        int width{}, height{}, codedW{}, codedH{}, fps{};
        MovieCodec activeCodec{ MovieCodec::H264 };
        bool isAsync{};
        bool d3dManagerAttached{};
        bool providesSamples{};
        bool streamingStarted{};
        bool finished{};
        DWORD inId{}, outId{};
        DWORD outBufSize{ kDefaultOutputBufferBytes };
        uint32_t needInputCount{};
        uint64_t submittedFrames{};

        std::vector<uint8_t> vps, sps, pps;
        std::vector<std::pair<const uint8_t*, size_t>> scratchNalus;
        std::vector<uint8_t> scratchMp4Sample;

        bool IsCanceled() const noexcept
        {
            return cancelToken != nullptr && cancelToken->load(std::memory_order_acquire);
        }

        bool ConfigureAsyncAndD3D(IMFTransform* candidate, bool hw, bool& outIsAsync, bool& outD3dAttached) noexcept
        {
            outIsAsync = false;
            outD3dAttached = false;
            ComPtr<IMFAttributes> attrs;
            if (FAILED(candidate->GetAttributes(&attrs)) || !attrs)
            {
                // Synchronous MFTs may legitimately omit attributes; async MFTs expose IMFMediaEventGenerator.
                ComPtr<IMFMediaEventGenerator> probeGen;
                if (SUCCEEDED(candidate->QueryInterface(IID_PPV_ARGS(&probeGen))))
                {
                    return false;
                }
                return true;
            }

            UINT32 asyncFlag = 0;
            attrs->GetUINT32(MF_TRANSFORM_ASYNC, &asyncFlag);
            if (asyncFlag != 0)
            {
                if (FAILED(attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE)))
                {
                    return false;
                }
                outIsAsync = true;
            }

            UINT32 d3dAware = 0;
            attrs->GetUINT32(MF_SA_D3D11_AWARE, &d3dAware);
            if (hw && d3dAware != 0 && dxgiManager)
            {
                if (SUCCEEDED(candidate->ProcessMessage(
                        MFT_MESSAGE_SET_D3D_MANAGER,
                        reinterpret_cast<ULONG_PTR>(dxgiManager.Get()))))
                {
                    outD3dAttached = true;
                }
            }
            return true;
        }

        bool ConfigureMftTypes(IMFTransform* candidate, DWORD candIn, DWORD candOut, MovieCodec codec, int tryW, int tryH)
        {
            const GUID subtype = (codec == MovieCodec::Hevc) ? MFVideoFormat_HEVC : MFVideoFormat_H264;
            const uint64_t pixelsPerSec = static_cast<uint64_t>(tryW) * tryH * fps;
            const UINT32 idealBitrate = static_cast<UINT32>(
                std::clamp<uint64_t>(pixelsPerSec * 3 / 5, 6'000'000ULL, 150'000'000ULL));
            const std::array<UINT32, 3> bitrateCandidates{{
                idealBitrate,
                std::min<UINT32>(idealBitrate, 100'000'000u),
                std::min<UINT32>(idealBitrate, 50'000'000u)}};

            auto buildOutput = [&](UINT32 bitrate, bool withProfile, bool withColor) -> ComPtr<IMFMediaType>
            {
                ComPtr<IMFMediaType> outType;
                if (FAILED(MFCreateMediaType(&outType))) return {};
                outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                outType->SetGUID(MF_MT_SUBTYPE, subtype);
                outType->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
                outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                outType->SetUINT32(MF_MT_MAX_KEYFRAME_SPACING, static_cast<UINT32>(std::max(1, fps * 2)));
                MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(tryW), static_cast<UINT32>(tryH));
                MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1u);
                MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1u, 1u);
                if (withProfile && codec == MovieCodec::H264)
                    outType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
                if (withColor)
                {
                    outType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
                    outType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
                    outType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
                    outType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);
                }
                return outType;
            };

            bool outputConfigured = false;
            UINT32 prevBitrate = 0;
            for (UINT32 bitrate : bitrateCandidates)
            {
                if (bitrate == prevBitrate) continue;
                prevBitrate = bitrate;
                for (auto [withProf, withColor] : {
                    std::pair{true, true}, std::pair{false, true}, std::pair{true, false}, std::pair{false, false}})
                {
                    auto outType = buildOutput(bitrate, withProf, withColor);
                    if (outType && SUCCEEDED(candidate->SetOutputType(candOut, outType.Get(), 0)))
                    {
                        outputConfigured = true;
                        break;
                    }
                }
                if (outputConfigured) break;
            }
            if (!outputConfigured) return false;

            ComPtr<IMFMediaType> inType;
            if (FAILED(MFCreateMediaType(&inType))) return false;
            inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
            inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
            inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(tryW), static_cast<UINT32>(tryH));
            MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(fps), 1u);
            MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1u, 1u);
            inType->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
            inType->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
            inType->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
            inType->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_0_255);

            if (FAILED(candidate->SetInputType(candIn, inType.Get(), 0)))
            {
                inType->DeleteItem(MF_MT_VIDEO_NOMINAL_RANGE);
                if (FAILED(candidate->SetInputType(candIn, inType.Get(), 0)))
                    return false;
            }
            return true;
        }

        bool TryInitEncoder(MovieCodec codec, bool hw)
        {
            const GUID subtype = (codec == MovieCodec::Hevc) ? MFVideoFormat_HEVC : MFVideoFormat_H264;
            const int minDim = hw ? 96 : 64;
            const int evenW = std::max(minDim, (width + 1) & ~1);
            const int evenH = std::max(minDim, (height + 1) & ~1);
            const int mbW = (evenW + 15) & ~15;
            const int mbH = (evenH + 15) & ~15;

            MFT_REGISTER_TYPE_INFO outInfo{ MFMediaType_Video, subtype };
            const UINT32 flags = hw
                ? (MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER)
                : (MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER);
            ActivateListGuard activates;
            if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, nullptr, &outInfo, &activates.list, &activates.count)) ||
                activates.count == 0)
            {
                return false;
            }

            const std::array<std::pair<int, int>, 2> dimCandidates{{{evenW, evenH}, {mbW, mbH}}};
            const size_t numDimCandidates = (evenW == mbW && evenH == mbH) ? 1u : 2u;

            for (UINT32 i = 0; i < activates.count; ++i)
            {
                for (size_t d = 0; d < numDimCandidates; ++d)
                {
                    const auto [tryW, tryH] = dimCandidates[d];
                    ComPtr<IMFTransform> candidate;
                    if (FAILED(activates.list[i]->ActivateObject(IID_PPV_ARGS(&candidate))))
                        break;

                    bool candAsync = false;
                    bool candD3dAttached = false;
                    bool candStreamingStarted = false;

                    auto rejectCandidate = [&]()
                    {
                        if (candidate)
                        {
                            if (candStreamingStarted)
                            {
                                candidate->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
                            }
                            if (candD3dAttached)
                            {
                                candidate->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
                            }
                        }
                        if (pendingEventWaiter) pendingEventWaiter->Abandon();
                        pendingEventWaiter.Reset();
                        eventGen.Reset();
                        mft.Reset();
                        candidate.Reset();
                        codedW = 0;
                        codedH = 0;
                        isAsync = false;
                        d3dManagerAttached = false;
                        providesSamples = false;
                        streamingStarted = false;
                        inId = 0;
                        outId = 0;
                        outBufSize = kDefaultOutputBufferBytes;
                        vps.clear();
                        sps.clear();
                        pps.clear();
                        activates.list[i]->ShutdownObject();
                    };

                    if (!ConfigureAsyncAndD3D(candidate.Get(), hw, candAsync, candD3dAttached))
                    {
                        rejectCandidate();
                        continue;
                    }

                    DWORD candIn = 0, candOut = 0;
                    if (FAILED(candidate->GetStreamIDs(1, &candIn, 1, &candOut)))
                    {
                        candIn = 0;
                        candOut = 0;
                    }

                    ConfigureCodecApiProperties(candidate.Get());

                    if (!ConfigureMftTypes(candidate.Get(), candIn, candOut, codec, tryW, tryH))
                    {
                        rejectCandidate();
                        continue;
                    }

                    // Re-apply low-latency / zero-B-frame hints after type negotiation in case
                    // the MFT resets codec properties when output/input media types are set.
                    ConfigureCodecApiProperties(candidate.Get());

                    ComPtr<IMFMediaEventGenerator> candEventGen;
                    if (candAsync && FAILED(candidate.As(&candEventGen)))
                    {
                        rejectCandidate();
                        continue;
                    }

                    codedW = tryW;
                    codedH = tryH;
                    activeCodec = codec;
                    isAsync = candAsync;
                    d3dManagerAttached = candD3dAttached;
                    inId = candIn;
                    outId = candOut;
                    mft = candidate;
                    eventGen = candEventGen;

                    UpdateOutputStreamInfo();
                    CaptureSequenceHeader();
                    if (FAILED(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)))
                    {
                        rejectCandidate();
                        continue;
                    }
                    candStreamingStarted = true;
                    if (FAILED(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)))
                    {
                        rejectCandidate();
                        continue;
                    }
                    streamingStarted = true;

                    activates.list[i]->AddRef();
                    chosenActivate.Reset(activates.list[i]);
                    return true;
                }
            }

            return false;
        }

        void UpdateOutputStreamInfo()
        {
            MFT_OUTPUT_STREAM_INFO osi{};
            if (SUCCEEDED(mft->GetOutputStreamInfo(outId, &osi)))
            {
                providesSamples = (osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
                const DWORD minFallback = static_cast<DWORD>(std::max<size_t>(kDefaultOutputBufferBytes, static_cast<size_t>(codedW) * codedH));
                outBufSize = std::max<DWORD>(osi.cbSize, minFallback);
            }
        }

        void AbsorbParamNal(const uint8_t* p, size_t n)
        {
            if (n == 0) return;
            if (activeCodec == MovieCodec::H264)
            {
                const uint8_t nalType = p[0] & 0x1Fu;
                if (nalType == 7) sps = PatchH264Sps(p, n, width, height);
                else if (nalType == 8) pps.assign(p, p + n);
            }
            else
            {
                const uint8_t nalType = (p[0] >> 1) & 0x3Fu;
                if (nalType == 32) vps.assign(p, p + n);
                else if (nalType == 33) sps = PatchHevcSps(p, n, width, height);
                else if (nalType == 34) pps.assign(p, p + n);
            }
        }

        void CaptureSequenceHeader()
        {
            ComPtr<IMFMediaType> curOut;
            if (FAILED(mft->GetOutputCurrentType(outId, &curOut))) return;
            UINT32 blobLen = 0;
            if (FAILED(curOut->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &blobLen)) || blobLen == 0) return;
            std::vector<uint8_t> blob(blobLen);
            if (FAILED(curOut->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, blob.data(), blobLen, &blobLen))) return;
            SplitAnnexB(blob.data(), blobLen, scratchNalus);
            for (const auto& [ptr, len] : scratchNalus)
                AbsorbParamNal(ptr, len);
        }

        void HandleEncodedSample(IMFSample* sample)
        {
            if (!sample) return;
            ComPtr<IMFMediaBuffer> buf;
            Check(sample->ConvertToContiguousBuffer(&buf));
            BYTE* raw = nullptr;
            DWORD len = 0;
            Check(buf->Lock(&raw, nullptr, &len));
            struct UnlockGuard { IMFMediaBuffer* b; ~UnlockGuard() { b->Unlock(); } } unlock{ buf.Get() };
            if (len == 0) return;

            SplitAnnexB(raw, len, scratchNalus);

            scratchMp4Sample.clear();
            scratchMp4Sample.reserve(static_cast<size_t>(len) + 16);
            bool isKey = false;
            UINT32 cleanPoint = 0;
            if (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &cleanPoint)) && cleanPoint != 0)
                isKey = true;

            for (const auto& [ptr, n] : scratchNalus)
            {
                if (activeCodec == MovieCodec::H264)
                {
                    const uint8_t nalType = ptr[0] & 0x1Fu;
                    if (nalType == 7 || nalType == 8) { AbsorbParamNal(ptr, n); continue; }
                    if (nalType == 9) continue;
                    if (nalType == 5) isKey = true;
                }
                else
                {
                    const uint8_t nalType = (ptr[0] >> 1) & 0x3Fu;
                    if (nalType == 32 || nalType == 33 || nalType == 34) { AbsorbParamNal(ptr, n); continue; }
                    if (nalType == 35) continue;
                    if (nalType >= 16 && nalType <= 21) isKey = true;
                }

                const uint32_t sz = static_cast<uint32_t>(n);
                scratchMp4Sample.push_back(static_cast<uint8_t>(sz >> 24));
                scratchMp4Sample.push_back(static_cast<uint8_t>(sz >> 16));
                scratchMp4Sample.push_back(static_cast<uint8_t>(sz >> 8));
                scratchMp4Sample.push_back(static_cast<uint8_t>(sz));
                scratchMp4Sample.insert(scratchMp4Sample.end(), ptr, ptr + n);
            }

            if (scratchMp4Sample.empty()) return;
            if (!muxer.HasSamples()) isKey = true;

            const int64_t dtsIndex = static_cast<int64_t>(muxer.SampleCount());
            int64_t ptsIndex = dtsIndex;
            LONGLONG sampleTime = 0;
            if (SUCCEEDED(sample->GetSampleTime(&sampleTime)))
                ptsIndex = std::llround(static_cast<double>(sampleTime) * fps / 10'000'000.0);

            muxer.WriteSample(
                scratchMp4Sample.data(),
                scratchMp4Sample.size(),
                static_cast<int32_t>(ptsIndex - dtsIndex),
                isKey);
        }

        void RenegotiateOutputType(const char* errorContext)
        {
            const GUID wantSubtype = (activeCodec == MovieCodec::Hevc) ? MFVideoFormat_HEVC : MFVideoFormat_H264;
            ComPtr<IMFMediaType> prevOut;
            mft->GetOutputCurrentType(outId, &prevOut);

            ComPtr<IMFMediaType> chosenOut;
            for (DWORD idx = 0;; ++idx)
            {
                ComPtr<IMFMediaType> avail;
                if (FAILED(mft->GetOutputAvailableType(outId, idx, &avail))) break;
                GUID sub{};
                if (SUCCEEDED(avail->GetGUID(MF_MT_SUBTYPE, &sub)) && sub == wantSubtype)
                {
                    chosenOut = avail;
                    break;
                }
            }
            if (!chosenOut) Check(MF_E_INVALIDMEDIATYPE, errorContext);

            // Preserve configured color/frame-size/frame-rate/profile/bitrate attributes if the new type omits them.
            if (prevOut)
            {
                ComPtr<IMFMediaType> enriched;
                if (SUCCEEDED(MFCreateMediaType(&enriched)) && SUCCEEDED(chosenOut->CopyAllItems(enriched.Get())))
                {
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_FRAME_SIZE);
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_INTERLACE_MODE);
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_MPEG2_PROFILE);
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_AVG_BITRATE);
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_FRAME_RATE);
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_PIXEL_ASPECT_RATIO);
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_VIDEO_PRIMARIES);
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_TRANSFER_FUNCTION);
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_YUV_MATRIX);
                    CopyAttributeIfMissing(prevOut.Get(), enriched.Get(), MF_MT_VIDEO_NOMINAL_RANGE);
                    if (SUCCEEDED(mft->SetOutputType(outId, enriched.Get(), 0)))
                    {
                        UpdateOutputStreamInfo();
                        CaptureSequenceHeader();
                        return;
                    }
                }
            }

            Check(mft->SetOutputType(outId, chosenOut.Get(), 0), errorContext);
            UpdateOutputStreamInfo();
            CaptureSequenceHeader();
        }

        // Pulls a single output buffer from the MFT. Returns false if the MFT needs more input
        // or (in async mode) just completed stream-change renegotiation awaiting the next event.
        bool PullOneOutput(const char* errorContext, bool* outIncomplete = nullptr)
        {
            if (outIncomplete) *outIncomplete = false;
            for (int attempt = 0; attempt < 5; ++attempt)
            {
                MFT_OUTPUT_DATA_BUFFER odb{};
                odb.dwStreamID = outId;
                ComPtr<IMFSample> allocSample;
                if (!providesSamples)
                {
                    ComPtr<IMFMediaBuffer> obuf;
                    Check(MFCreateMemoryBuffer(outBufSize, &obuf));
                    Check(MFCreateSample(&allocSample));
                    Check(allocSample->AddBuffer(obuf.Get()));
                    odb.pSample = allocSample.Get();
                }

                DWORD status = 0;
                const HRESULT hr = mft->ProcessOutput(0, 1, &odb, &status);
                if (odb.pEvents) odb.pEvents->Release();
                struct SampleReleaseGuard
                {
                    bool release;
                    IMFSample* s;
                    ~SampleReleaseGuard() { if (release && s) s->Release(); }
                } relGuard{ providesSamples, odb.pSample };

                if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return false;
                if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
                {
                    RenegotiateOutputType(errorContext);
                    // Per the Media Foundation async MFT protocol, never invoke ProcessOutput
                    // a second time for the same METransformHaveOutput event after a stream change.
                    if (isAsync) return false;
                    continue;
                }
                if (!providesSamples &&
                    (hr == MF_E_BUFFERTOOSMALL || hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)) &&
                    outBufSize < kMaxOutputBufferBytes)
                {
                    const DWORD prevSize = outBufSize;
                    UpdateOutputStreamInfo();
                    outBufSize = std::min<DWORD>(
                        kMaxOutputBufferBytes,
                        std::max<DWORD>(outBufSize, prevSize * 2));
                    continue;
                }
                Check(hr, errorContext);
                if (odb.pSample && (odb.dwStatus & MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE) == 0)
                {
                    HandleEncodedSample(odb.pSample);
                }
                if (outIncomplete)
                {
                    *outIncomplete = (odb.dwStatus & MFT_OUTPUT_DATA_BUFFER_INCOMPLETE) != 0;
                }
                return true;
            }
            Check(E_FAIL, errorContext);
            return false;
        }

        void PullOneAsyncOutput()
        {
            bool incomplete = false;
            do
            {
                if (!PullOneOutput("Hardware video encoder output failed", &incomplete)) break;
            } while (incomplete && !IsCanceled());
        }

        // Waits for the next async MFT event with cancellation polling and a watchdog timeout.
        // Returns false if canceled before an event arrived.
        bool GetNextAsyncEvent(IMFMediaEvent** outEvent, const char* context)
        {
            if (IsCanceled()) return false;
            if (!pendingEventWaiter)
            {
                ComPtr<AsyncEventWaiter> waiter;
                waiter.Attach(new AsyncEventWaiter());
                Check(eventGen->BeginGetEvent(waiter.Get(), nullptr), context);
                pendingEventWaiter = std::move(waiter);
            }

            const auto deadline = std::chrono::steady_clock::now() + kAsyncEventTimeout;
            for (;;)
            {
                if (IsCanceled())
                {
                    pendingEventWaiter->Abandon();
                    pendingEventWaiter.Reset();
                    return false;
                }
                const DWORD waitRes = WaitForSingleObject(pendingEventWaiter->EventHandle(), 50);
                if (waitRes == WAIT_OBJECT_0)
                {
                    ComPtr<IMFAsyncResult> result = pendingEventWaiter->TakeResult();
                    pendingEventWaiter.Reset();
                    Check(eventGen->EndGetEvent(result.Get(), outEvent), context);
                    return true;
                }
                if (waitRes != WAIT_TIMEOUT)
                {
                    const DWORD err = GetLastError();
                    pendingEventWaiter->Abandon();
                    pendingEventWaiter.Reset();
                    Check(HRESULT_FROM_WIN32(err), context);
                }
                if (std::chrono::steady_clock::now() >= deadline)
                {
                    pendingEventWaiter->Abandon();
                    pendingEventWaiter.Reset();
                    throw std::runtime_error(std::string(context) + " (timed out waiting for encoder event).");
                }
            }
        }

        bool WaitAsyncInputReady()
        {
            auto processEvent = [&](IMFMediaEvent* ev)
            {
                MediaEventType met = MEUnknown;
                Check(ev->GetType(&met));
                HRESULT evStatus = S_OK;
                ev->GetStatus(&evStatus);
                Check(evStatus, "Hardware video encoder reported error");
                if (met == METransformNeedInput) ++needInputCount;
                else if (met == METransformHaveOutput) PullOneAsyncOutput();
                else if (met == MEError) Check(E_FAIL, "Hardware video encoder stream error");
            };

            while (needInputCount == 0)
            {
                ComPtr<IMFMediaEvent> ev;
                if (!GetNextAsyncEvent(&ev, "Hardware video encoder event wait failed")) return false;
                processEvent(ev.Get());
                if (IsCanceled()) return false;
            }

            // Drain any immediately queued events only while no BeginGetEvent is outstanding.
            while (!pendingEventWaiter && !IsCanceled())
            {
                ComPtr<IMFMediaEvent> ev;
                const HRESULT hr = eventGen->GetEvent(MF_EVENT_FLAG_NO_WAIT, &ev);
                if (hr == MF_E_NO_EVENTS_AVAILABLE) break;
                Check(hr, "Hardware video encoder event poll failed");
                if (!ev) break;
                processEvent(ev.Get());
            }
            return !IsCanceled();
        }

        void DrainSyncOutputs()
        {
            while (!IsCanceled() && PullOneOutput("Video encoder ProcessOutput failed"))
            {
            }
        }

        Impl(
            const std::wstring& path,
            int w,
            int h,
            int rate,
            MovieCodec requestedCodec,
            const std::atomic<bool>* cancel)
            : cancelToken(cancel), width(w), height(h), fps(rate), activeCodec(requestedCodec)
        {
            if (!comInit.Ok()) Check(comInit.status, "COM initialization failed");
            if (w < 2 || h < 2 || (w & 1) != 0 || (h & 1) != 0 ||
                w > 7680 || h > 4320 || rate < 1 || rate > 120)
            {
                throw std::invalid_argument(
                    "Invalid movie writer dimensions or frame rate (4:2:0 encoding requires even dimensions >= 2x2).");
            }
            mfSession.Start();

            if (SUCCEEDED(D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr, 0, D3D11_SDK_VERSION, &d3dDevice, nullptr, &d3dContext)))
            {
                ComPtr<ID3D10Multithread> multithread;
                if (SUCCEEDED(d3dDevice.As(&multithread)))
                    multithread->SetMultithreadProtected(TRUE);
                UINT resetToken = 0;
                if (SUCCEEDED(MFCreateDXGIDeviceManager(&resetToken, &dxgiManager)))
                    dxgiManager->ResetDevice(d3dDevice.Get(), resetToken);
            }

            // Honor the requested codec (HW then SW) before falling back to the alternate codec
            // (e.g., 8K H.264 requests still fall through to HEVC HW/SW when H.264 rejects 8K).
            const MovieCodec alternateCodec = (requestedCodec == MovieCodec::Hevc)
                ? MovieCodec::H264
                : MovieCodec::Hevc;
            if (!TryInitEncoder(requestedCodec, true) &&
                !TryInitEncoder(requestedCodec, false) &&
                !TryInitEncoder(alternateCodec, true) &&
                !TryInitEncoder(alternateCodec, false))
            {
                throw std::runtime_error("No compatible H.264 or HEVC encoder is available for the requested movie dimensions.");
            }

            muxer.Open(path, activeCodec);
        }

        ~Impl() noexcept
        {
            ScopedThreadComGuard threadCom;
            if (mft)
            {
                if (streamingStarted && !finished)
                {
                    mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
                    mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
                }
                if (d3dManagerAttached)
                {
                    mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
                }
            }
            if (pendingEventWaiter) pendingEventWaiter->Abandon();
            pendingEventWaiter.Reset();
            eventGen.Reset();
            mft.Reset();
            chosenActivate.Reset();
            dxgiManager.Reset();
            d3dContext.Reset();
            d3dDevice.Reset();
        }

        void Write(const std::vector<uint32_t>& pixels)
        {
            if (IsCanceled()) return;
            if (finished || pixels.size() != static_cast<size_t>(width) * height)
                throw std::invalid_argument("Movie frame dimensions do not match the stream.");
            if (submittedFrames == 3600ULL * 120ULL)
                throw std::runtime_error("Movie exceeds the supported duration.");

            ScopedThreadComGuard threadCom;
            if (!threadCom.Ok()) Check(threadCom.status, "COM initialization failed");
            const DWORD nv12Bytes = static_cast<DWORD>(static_cast<size_t>(codedW) * codedH * 3 / 2);
            ComPtr<IMFMediaBuffer> buffer;
            Check(MFCreateAlignedMemoryBuffer(nv12Bytes, MF_16_BYTE_ALIGNMENT, &buffer));

            BYTE* dst = nullptr;
            Check(buffer->Lock(&dst, nullptr, nullptr));
            ConvertBgraToNv12FullRangeBT709(pixels.data(), width, height, dst, codedW, codedH);
            Check(buffer->Unlock());
            Check(buffer->SetCurrentLength(nv12Bytes));

            ComPtr<IMFSample> sample;
            Check(MFCreateSample(&sample));
            Check(sample->AddBuffer(buffer.Get()));
            const LONGLONG startTicks = static_cast<LONGLONG>(submittedFrames * 10'000'000ULL / static_cast<uint64_t>(fps));
            const LONGLONG nextTicks = static_cast<LONGLONG>((submittedFrames + 1) * 10'000'000ULL / static_cast<uint64_t>(fps));
            Check(sample->SetSampleTime(startTicks));
            Check(sample->SetSampleDuration(nextTicks - startTicks));

            if (isAsync)
            {
                if (!WaitAsyncInputReady()) return;
                --needInputCount;
                Check(mft->ProcessInput(inId, sample.Get(), 0), "Hardware video encoder input failed");
                ++submittedFrames;
            }
            else
            {
                HRESULT hr = mft->ProcessInput(inId, sample.Get(), 0);
                if (hr == MF_E_NOTACCEPTING)
                {
                    DrainSyncOutputs();
                    if (IsCanceled()) return;
                    hr = mft->ProcessInput(inId, sample.Get(), 0);
                }
                Check(hr, "Video encoder ProcessInput failed");
                ++submittedFrames;
                DrainSyncOutputs();
            }
        }

        void Finish()
        {
            if (finished || IsCanceled()) return;
            if (submittedFrames == 0) throw std::runtime_error("Cannot save a movie with no frames.");

            ScopedThreadComGuard threadCom;
            if (!threadCom.Ok()) Check(threadCom.status, "COM initialization failed");
            // Per Media Foundation spec, ulParam for MFT_MESSAGE_NOTIFY_END_OF_STREAM must be 0.
            Check(mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0));
            Check(mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
            if (isAsync)
            {
                for (;;)
                {
                    ComPtr<IMFMediaEvent> ev;
                    if (!GetNextAsyncEvent(&ev, "Hardware video encoder drain failed")) return;
                    MediaEventType met = MEUnknown;
                    Check(ev->GetType(&met));
                    HRESULT evStatus = S_OK;
                    ev->GetStatus(&evStatus);
                    Check(evStatus, "Hardware video encoder drain error");
                    if (met == METransformHaveOutput) PullOneAsyncOutput();
                    else if (met == METransformDrainComplete) break;
                    else if (met == MEError) Check(E_FAIL, "Hardware video encoder failed during drain");
                    if (IsCanceled()) return;
                }
            }
            else
            {
                DrainSyncOutputs();
                if (IsCanceled()) return;
            }
            mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
            streamingStarted = false;

            muxer.Finalize(width, height, fps, activeCodec, vps, sps, pps);
            finished = true;
        }
    };

    MovieWriter::MovieWriter(
        const std::wstring& path,
        int width,
        int height,
        int fps,
        MovieCodec codec,
        const std::atomic<bool>* cancelToken)
        : m_impl(std::make_unique<Impl>(path, width, height, fps, codec, cancelToken)) {}
    MovieWriter::~MovieWriter() = default;
    void MovieWriter::WriteFrame(const std::vector<uint32_t>& bgra) { m_impl->Write(bgra); }
    void MovieWriter::Finish() { m_impl->Finish(); }
    MovieCodec MovieWriter::ActiveCodec() const noexcept { return m_impl->activeCodec; }
}
