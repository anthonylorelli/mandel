#include "MfEncoderSession.h"

#include <algorithm>
#include <array>
#include <chrono>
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

namespace Mandelbrot::detail
{
    using Microsoft::WRL::ComPtr;

    namespace
    {
        constexpr DWORD kDefaultOutputBufferBytes = 4 * 1024 * 1024;
        constexpr DWORD kMaxOutputBufferBytes = 64 * 1024 * 1024;
        constexpr auto kAsyncEventTimeout = std::chrono::seconds(30);

        uint8_t ExtractH264NalType(uint8_t firstByte) noexcept { return firstByte & 0x1Fu; }
        bool IsH264ParamNal(uint8_t t) noexcept { return t == 7u || t == 8u; }
        bool IsH264AudNal(uint8_t t) noexcept { return t == 9u; }
        bool IsH264KeyNal(uint8_t t) noexcept { return t == 5u; }

        uint8_t ExtractHevcNalType(uint8_t firstByte) noexcept { return (firstByte >> 1) & 0x3Fu; }
        bool IsHevcParamNal(uint8_t t) noexcept { return t == 32u || t == 33u || t == 34u; }
        bool IsHevcAudNal(uint8_t t) noexcept { return t == 35u; }
        bool IsHevcKeyNal(uint8_t t) noexcept { return t >= 16u && t <= 21u; }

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

    void CheckMf(HRESULT hr, const char* context)
    {
        if (FAILED(hr))
        {
            std::ostringstream text;
            text << context << " (0x" << std::hex << static_cast<uint32_t>(hr) << ").";
            throw std::runtime_error(text.str());
        }
    }

    const MovieCodecDescriptor& GetMovieCodecDescriptor(MovieCodec codec) noexcept
    {
        static const MovieCodecDescriptor kH264Desc{
            MovieCodec::H264,
            MovieCodec::Hevc,
            MFVideoFormat_H264,
            true,
            static_cast<UINT32>(eAVEncH264VProfile_High),
            &ExtractH264NalType,
            &IsH264ParamNal,
            &IsH264AudNal,
            &IsH264KeyNal,
            0xFFu,
            7u,
            8u,
            &PatchH264Sps
        };
        static const MovieCodecDescriptor kHevcDesc{
            MovieCodec::Hevc,
            MovieCodec::H264,
            MFVideoFormat_HEVC,
            false,
            0u,
            &ExtractHevcNalType,
            &IsHevcParamNal,
            &IsHevcAudNal,
            &IsHevcKeyNal,
            32u,
            33u,
            34u,
            &PatchHevcSps
        };
        return (codec == MovieCodec::Hevc) ? kHevcDesc : kH264Desc;
    }

    // Self-contained COM callback for BeginGetEvent/EndGetEvent so cancellation or timeout
    // teardown in MfEncoderSession cannot dangle if MF delivers a late callback.
    class MfEncoderSession::AsyncEventWaiter final : public IMFAsyncCallback
    {
    public:
        AsyncEventWaiter()
            : m_event(CreateEventW(nullptr, TRUE, FALSE, nullptr))
        {
            if (!m_event)
            {
                CheckMf(HRESULT_FROM_WIN32(GetLastError()), "Failed to create encoder event handle");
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

    MfEncoderSession::MfEncoderSession(
        int width,
        int height,
        int fps,
        MovieCodec requestedCodec,
        const std::atomic<bool>* cancelToken,
        MfEncoderCallbacks callbacks)
        : m_callbacks(std::move(callbacks))
        , m_cancelToken(cancelToken)
        , m_width(width)
        , m_height(height)
        , m_fps(fps)
        , m_activeCodec(requestedCodec)
        , m_outBufSize(kDefaultOutputBufferBytes)
    {
        if (!m_comInit.Ok()) CheckMf(m_comInit.status, "COM initialization failed");
        if (width < 2 || height < 2 || (width & 1) != 0 || (height & 1) != 0 ||
            width > 7680 || height > 4320 || fps < 1 || fps > 120)
        {
            throw std::invalid_argument(
                "Invalid movie writer dimensions or frame rate (4:2:0 encoding requires even dimensions >= 2x2).");
        }
        m_mfSession.Start();

        if (SUCCEEDED(D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &m_d3dDevice, nullptr, &m_d3dContext)))
        {
            ComPtr<ID3D10Multithread> multithread;
            if (SUCCEEDED(m_d3dDevice.As(&multithread)))
                multithread->SetMultithreadProtected(TRUE);
            UINT resetToken = 0;
            if (SUCCEEDED(MFCreateDXGIDeviceManager(&resetToken, &m_dxgiManager)))
                m_dxgiManager->ResetDevice(m_d3dDevice.Get(), resetToken);
        }

        // Honor the requested codec (HW then SW) before falling back to the alternate codec
        // (e.g., 8K H.264 requests still fall through to HEVC HW/SW when H.264 rejects 8K).
        const MovieCodec alternateCodec = GetMovieCodecDescriptor(requestedCodec).fallbackCodec;
        if (!TryInitEncoder(requestedCodec, true) &&
            !TryInitEncoder(requestedCodec, false) &&
            !TryInitEncoder(alternateCodec, true) &&
            !TryInitEncoder(alternateCodec, false))
        {
            throw std::runtime_error("No compatible H.264 or HEVC encoder is available for the requested movie dimensions.");
        }
    }

    MfEncoderSession::~MfEncoderSession() noexcept
    {
        ScopedThreadComGuard threadCom;
        if (m_mft)
        {
            if (m_streamingStarted)
            {
                m_mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
                m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
            }
            if (m_d3dManagerAttached)
            {
                m_mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
            }
        }
        if (m_pendingEventWaiter) m_pendingEventWaiter->Abandon();
        m_pendingEventWaiter.Reset();
        m_eventGen.Reset();
        m_mft.Reset();
        m_chosenActivate.Reset();
        m_dxgiManager.Reset();
        m_d3dContext.Reset();
        m_d3dDevice.Reset();
    }

    bool MfEncoderSession::IsCanceled() const noexcept
    {
        return m_cancelToken != nullptr && m_cancelToken->load(std::memory_order_acquire);
    }

    bool MfEncoderSession::ConfigureAsyncAndD3D(
        IMFTransform* candidate, bool hw, bool& outIsAsync, bool& outD3dAttached) noexcept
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
        if (hw && d3dAware != 0 && m_dxgiManager)
        {
            if (SUCCEEDED(candidate->ProcessMessage(
                    MFT_MESSAGE_SET_D3D_MANAGER,
                    reinterpret_cast<ULONG_PTR>(m_dxgiManager.Get()))))
            {
                outD3dAttached = true;
            }
        }
        return true;
    }

    bool MfEncoderSession::ConfigureMftTypes(
        IMFTransform* candidate, DWORD candIn, DWORD candOut, MovieCodec codec, int tryW, int tryH)
    {
        const auto& desc = GetMovieCodecDescriptor(codec);
        const uint64_t pixelsPerSec = static_cast<uint64_t>(tryW) * tryH * m_fps;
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
            outType->SetGUID(MF_MT_SUBTYPE, desc.mfSubtype);
            outType->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
            outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            outType->SetUINT32(MF_MT_MAX_KEYFRAME_SPACING, static_cast<UINT32>(std::max(1, m_fps * 2)));
            MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, static_cast<UINT32>(tryW), static_cast<UINT32>(tryH));
            MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(m_fps), 1u);
            MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1u, 1u);
            if (withProfile && desc.hasMpeg2Profile)
                outType->SetUINT32(MF_MT_MPEG2_PROFILE, desc.mpeg2Profile);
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
        MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, static_cast<UINT32>(m_fps), 1u);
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

    bool MfEncoderSession::TryInitEncoder(MovieCodec codec, bool hw)
    {
        const auto& desc = GetMovieCodecDescriptor(codec);
        const int minDim = hw ? 96 : 64;
        const int evenW = std::max(minDim, (m_width + 1) & ~1);
        const int evenH = std::max(minDim, (m_height + 1) & ~1);
        const int mbW = (evenW + 15) & ~15;
        const int mbH = (evenH + 15) & ~15;

        MFT_REGISTER_TYPE_INFO outInfo{ MFMediaType_Video, desc.mfSubtype };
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
                    if (m_pendingEventWaiter) m_pendingEventWaiter->Abandon();
                    m_pendingEventWaiter.Reset();
                    m_eventGen.Reset();
                    m_mft.Reset();
                    candidate.Reset();
                    m_codedW = 0;
                    m_codedH = 0;
                    m_isAsync = false;
                    m_d3dManagerAttached = false;
                    m_providesSamples = false;
                    m_streamingStarted = false;
                    m_inId = 0;
                    m_outId = 0;
                    m_outBufSize = kDefaultOutputBufferBytes;
                    if (m_callbacks.onClearSequenceHeaders)
                    {
                        m_callbacks.onClearSequenceHeaders();
                    }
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

                m_codedW = tryW;
                m_codedH = tryH;
                m_activeCodec = codec;
                m_isAsync = candAsync;
                m_d3dManagerAttached = candD3dAttached;
                m_inId = candIn;
                m_outId = candOut;
                m_mft = candidate;
                m_eventGen = candEventGen;

                UpdateOutputStreamInfo();
                CaptureSequenceHeader();
                if (FAILED(m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)))
                {
                    rejectCandidate();
                    continue;
                }
                candStreamingStarted = true;
                if (FAILED(m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0)))
                {
                    rejectCandidate();
                    continue;
                }
                m_streamingStarted = true;

                activates.list[i]->AddRef();
                m_chosenActivate.Reset(activates.list[i]);
                return true;
            }
        }

        return false;
    }

    void MfEncoderSession::UpdateOutputStreamInfo()
    {
        MFT_OUTPUT_STREAM_INFO osi{};
        if (SUCCEEDED(m_mft->GetOutputStreamInfo(m_outId, &osi)))
        {
            m_providesSamples =
                (osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
            const DWORD minFallback = static_cast<DWORD>(
                std::max<size_t>(kDefaultOutputBufferBytes, static_cast<size_t>(m_codedW) * m_codedH));
            m_outBufSize = std::max<DWORD>(osi.cbSize, minFallback);
        }
    }

    void MfEncoderSession::CaptureSequenceHeader()
    {
        ComPtr<IMFMediaType> curOut;
        if (FAILED(m_mft->GetOutputCurrentType(m_outId, &curOut))) return;
        UINT32 blobLen = 0;
        if (FAILED(curOut->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &blobLen)) || blobLen == 0) return;
        std::vector<uint8_t> blob(blobLen);
        if (FAILED(curOut->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, blob.data(), blobLen, &blobLen))) return;
        if (m_callbacks.onSequenceHeader)
        {
            m_callbacks.onSequenceHeader(m_activeCodec, blob.data(), blobLen);
        }
    }

    void MfEncoderSession::RenegotiateOutputType(const char* errorContext)
    {
        const GUID wantSubtype = GetMovieCodecDescriptor(m_activeCodec).mfSubtype;
        ComPtr<IMFMediaType> prevOut;
        m_mft->GetOutputCurrentType(m_outId, &prevOut);

        ComPtr<IMFMediaType> chosenOut;
        for (DWORD idx = 0;; ++idx)
        {
            ComPtr<IMFMediaType> avail;
            if (FAILED(m_mft->GetOutputAvailableType(m_outId, idx, &avail))) break;
            GUID sub{};
            if (SUCCEEDED(avail->GetGUID(MF_MT_SUBTYPE, &sub)) && sub == wantSubtype)
            {
                chosenOut = avail;
                break;
            }
        }
        if (!chosenOut) CheckMf(MF_E_INVALIDMEDIATYPE, errorContext);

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
                if (SUCCEEDED(m_mft->SetOutputType(m_outId, enriched.Get(), 0)))
                {
                    UpdateOutputStreamInfo();
                    CaptureSequenceHeader();
                    return;
                }
            }
        }

        CheckMf(m_mft->SetOutputType(m_outId, chosenOut.Get(), 0), errorContext);
        UpdateOutputStreamInfo();
        CaptureSequenceHeader();
    }

    // Pulls a single output buffer from the MFT. Returns false if the MFT needs more input
    // or (in async mode) just completed stream-change renegotiation awaiting the next event.
    bool MfEncoderSession::PullOneOutput(const char* errorContext, bool* outIncomplete)
    {
        if (outIncomplete) *outIncomplete = false;
        for (int attempt = 0; attempt < 5; ++attempt)
        {
            MFT_OUTPUT_DATA_BUFFER odb{};
            odb.dwStreamID = m_outId;
            ComPtr<IMFSample> allocSample;
            if (!m_providesSamples)
            {
                ComPtr<IMFMediaBuffer> obuf;
                CheckMf(MFCreateMemoryBuffer(m_outBufSize, &obuf));
                CheckMf(MFCreateSample(&allocSample));
                CheckMf(allocSample->AddBuffer(obuf.Get()));
                odb.pSample = allocSample.Get();
            }

            DWORD status = 0;
            const HRESULT hr = m_mft->ProcessOutput(0, 1, &odb, &status);
            if (odb.pEvents) odb.pEvents->Release();
            struct SampleReleaseGuard
            {
                bool release;
                IMFSample* s;
                ~SampleReleaseGuard() { if (release && s) s->Release(); }
            } relGuard{ m_providesSamples, odb.pSample };

            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return false;
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
            {
                RenegotiateOutputType(errorContext);
                // Per the Media Foundation async MFT protocol, never invoke ProcessOutput
                // a second time for the same METransformHaveOutput event after a stream change.
                if (m_isAsync) return false;
                continue;
            }
            if (!m_providesSamples &&
                (hr == MF_E_BUFFERTOOSMALL || hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)) &&
                m_outBufSize < kMaxOutputBufferBytes)
            {
                const DWORD prevSize = m_outBufSize;
                UpdateOutputStreamInfo();
                m_outBufSize = std::min<DWORD>(
                    kMaxOutputBufferBytes,
                    std::max<DWORD>(m_outBufSize, prevSize * 2));
                continue;
            }
            CheckMf(hr, errorContext);
            if (odb.pSample && (odb.dwStatus & MFT_OUTPUT_DATA_BUFFER_NO_SAMPLE) == 0 && m_callbacks.onEncodedSample)
            {
                m_callbacks.onEncodedSample(m_activeCodec, odb.pSample);
            }
            if (outIncomplete)
            {
                *outIncomplete = (odb.dwStatus & MFT_OUTPUT_DATA_BUFFER_INCOMPLETE) != 0;
            }
            return true;
        }
        CheckMf(E_FAIL, errorContext);
        return false;
    }

    void MfEncoderSession::PullOneAsyncOutput()
    {
        bool incomplete = false;
        do
        {
            if (!PullOneOutput("Hardware video encoder output failed", &incomplete)) break;
        } while (incomplete && !IsCanceled());
    }

    // Waits for the next async MFT event with cancellation polling and a watchdog timeout.
    // Returns false if canceled before an event arrived.
    bool MfEncoderSession::GetNextAsyncEvent(IMFMediaEvent** outEvent, const char* context)
    {
        if (IsCanceled()) return false;
        if (!m_pendingEventWaiter)
        {
            ComPtr<AsyncEventWaiter> waiter;
            waiter.Attach(new AsyncEventWaiter());
            CheckMf(m_eventGen->BeginGetEvent(waiter.Get(), nullptr), context);
            m_pendingEventWaiter = std::move(waiter);
        }

        const auto deadline = std::chrono::steady_clock::now() + kAsyncEventTimeout;
        for (;;)
        {
            if (IsCanceled())
            {
                m_pendingEventWaiter->Abandon();
                m_pendingEventWaiter.Reset();
                return false;
            }
            const DWORD waitRes = WaitForSingleObject(m_pendingEventWaiter->EventHandle(), 50);
            if (waitRes == WAIT_OBJECT_0)
            {
                ComPtr<IMFAsyncResult> result = m_pendingEventWaiter->TakeResult();
                m_pendingEventWaiter.Reset();
                CheckMf(m_eventGen->EndGetEvent(result.Get(), outEvent), context);
                return true;
            }
            if (waitRes != WAIT_TIMEOUT)
            {
                const DWORD err = GetLastError();
                m_pendingEventWaiter->Abandon();
                m_pendingEventWaiter.Reset();
                CheckMf(HRESULT_FROM_WIN32(err), context);
            }
            if (std::chrono::steady_clock::now() >= deadline)
            {
                m_pendingEventWaiter->Abandon();
                m_pendingEventWaiter.Reset();
                throw std::runtime_error(std::string(context) + " (timed out waiting for encoder event).");
            }
        }
    }

    bool MfEncoderSession::WaitAsyncInputReady()
    {
        auto processEvent = [&](IMFMediaEvent* ev)
        {
            MediaEventType met = MEUnknown;
            CheckMf(ev->GetType(&met));
            HRESULT evStatus = S_OK;
            ev->GetStatus(&evStatus);
            CheckMf(evStatus, "Hardware video encoder reported error");
            if (met == METransformNeedInput) ++m_needInputCount;
            else if (met == METransformHaveOutput) PullOneAsyncOutput();
            else if (met == MEError) CheckMf(E_FAIL, "Hardware video encoder stream error");
        };

        while (m_needInputCount == 0)
        {
            ComPtr<IMFMediaEvent> ev;
            if (!GetNextAsyncEvent(&ev, "Hardware video encoder event wait failed")) return false;
            processEvent(ev.Get());
            if (IsCanceled()) return false;
        }

        // Drain any immediately queued events only while no BeginGetEvent is outstanding.
        while (!m_pendingEventWaiter && !IsCanceled())
        {
            ComPtr<IMFMediaEvent> ev;
            const HRESULT hr = m_eventGen->GetEvent(MF_EVENT_FLAG_NO_WAIT, &ev);
            if (hr == MF_E_NO_EVENTS_AVAILABLE) break;
            CheckMf(hr, "Hardware video encoder event poll failed");
            if (!ev) break;
            processEvent(ev.Get());
        }
        return !IsCanceled();
    }

    void MfEncoderSession::DrainSyncOutputs()
    {
        while (!IsCanceled() && PullOneOutput("Video encoder ProcessOutput failed"))
        {
        }
    }

    bool MfEncoderSession::SubmitNv12Sample(IMFSample* sample)
    {
        if (IsCanceled()) return false;
        if (m_isAsync)
        {
            if (!WaitAsyncInputReady()) return false;
            --m_needInputCount;
            CheckMf(m_mft->ProcessInput(m_inId, sample, 0), "Hardware video encoder input failed");
            return true;
        }
        HRESULT hr = m_mft->ProcessInput(m_inId, sample, 0);
        if (hr == MF_E_NOTACCEPTING)
        {
            DrainSyncOutputs();
            if (IsCanceled()) return false;
            hr = m_mft->ProcessInput(m_inId, sample, 0);
        }
        CheckMf(hr, "Video encoder ProcessInput failed");
        DrainSyncOutputs();
        return true;
    }

    void MfEncoderSession::DrainAndEndStreaming()
    {
        if (IsCanceled()) return;
        // Per Media Foundation spec, ulParam for MFT_MESSAGE_NOTIFY_END_OF_STREAM must be 0.
        CheckMf(m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0));
        CheckMf(m_mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
        if (m_isAsync)
        {
            for (;;)
            {
                ComPtr<IMFMediaEvent> ev;
                if (!GetNextAsyncEvent(&ev, "Hardware video encoder drain failed")) return;
                MediaEventType met = MEUnknown;
                CheckMf(ev->GetType(&met));
                HRESULT evStatus = S_OK;
                ev->GetStatus(&evStatus);
                CheckMf(evStatus, "Hardware video encoder drain error");
                if (met == METransformHaveOutput) PullOneAsyncOutput();
                else if (met == METransformDrainComplete) break;
                else if (met == MEError) CheckMf(E_FAIL, "Hardware video encoder failed during drain");
                if (IsCanceled()) return;
            }
        }
        else
        {
            DrainSyncOutputs();
            if (IsCanceled()) return;
        }
        m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        m_streamingStarted = false;
    }
}
