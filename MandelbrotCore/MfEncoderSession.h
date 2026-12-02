#pragma once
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
#include "VideoBitstream.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace Mandelbrot::detail
{
    void CheckMf(HRESULT hr, const char* context = "Movie video encoding failed");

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
                CheckMf(MFStartup(MF_VERSION), "Media Foundation initialization failed");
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

    // Data-driven codec table replacing scattered H.264/HEVC branches across MFT negotiation and Annex-B parsing.
    struct MovieCodecDescriptor
    {
        MovieCodec codec;
        MovieCodec fallbackCodec;
        GUID mfSubtype;
        bool hasMpeg2Profile;
        UINT32 mpeg2Profile;
        uint8_t (*extractNalType)(uint8_t firstByte) noexcept;
        bool (*isParamNal)(uint8_t nalType) noexcept;
        bool (*isAudNal)(uint8_t nalType) noexcept;
        bool (*isKeyNal)(uint8_t nalType) noexcept;
        uint8_t vpsNalType;
        uint8_t spsNalType;
        uint8_t ppsNalType;
        std::vector<uint8_t> (*patchSps)(const uint8_t* data, size_t len, int width, int height);
    };

    const MovieCodecDescriptor& GetMovieCodecDescriptor(MovieCodec codec) noexcept;

    struct MfEncoderCallbacks
    {
        std::function<void(MovieCodec, IMFSample*)> onEncodedSample;
        std::function<void(MovieCodec, const uint8_t*, size_t)> onSequenceHeader;
        std::function<void()> onClearSequenceHeaders;
    };

    // Manages Media Foundation video encoder MFT discovery, D3D11/DXGI attachment,
    // input/output type negotiation, async/sync event loops, and stream drain/teardown.
    class MfEncoderSession
    {
    public:
        MfEncoderSession(
            int width,
            int height,
            int fps,
            MovieCodec requestedCodec,
            const std::atomic<bool>* cancelToken,
            MfEncoderCallbacks callbacks);
        ~MfEncoderSession() noexcept;

        MfEncoderSession(const MfEncoderSession&) = delete;
        MfEncoderSession& operator=(const MfEncoderSession&) = delete;

        MovieCodec ActiveCodec() const noexcept { return m_activeCodec; }
        int CodedWidth() const noexcept { return m_codedW; }
        int CodedHeight() const noexcept { return m_codedH; }
        bool IsCanceled() const noexcept;

        bool SubmitNv12Sample(IMFSample* sample);
        void DrainAndEndStreaming();

    private:
        class AsyncEventWaiter;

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

        bool ConfigureAsyncAndD3D(IMFTransform* candidate, bool hw, bool& outIsAsync, bool& outD3dAttached) noexcept;
        bool ConfigureMftTypes(IMFTransform* candidate, DWORD candIn, DWORD candOut, MovieCodec codec, int tryW, int tryH);
        bool TryInitEncoder(MovieCodec codec, bool hw);
        void UpdateOutputStreamInfo();
        void CaptureSequenceHeader();
        void RenegotiateOutputType(const char* errorContext);
        bool PullOneOutput(const char* errorContext, bool* outIncomplete = nullptr);
        void PullOneAsyncOutput();
        bool GetNextAsyncEvent(IMFMediaEvent** outEvent, const char* context);
        bool WaitAsyncInputReady();
        void DrainSyncOutputs();

        // Member declaration order enforces reverse teardown:
        // pendingEventWaiter -> eventGen -> mft -> chosenActivate -> D3D/DXGI -> mfSession -> comInit.
        ScopedComInit m_comInit;
        MediaFoundationSession m_mfSession;
        Microsoft::WRL::ComPtr<ID3D11Device> m_d3dDevice;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_d3dContext;
        Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> m_dxgiManager;
        ScopedActivate m_chosenActivate;
        Microsoft::WRL::ComPtr<IMFTransform> m_mft;
        Microsoft::WRL::ComPtr<IMFMediaEventGenerator> m_eventGen;
        Microsoft::WRL::ComPtr<AsyncEventWaiter> m_pendingEventWaiter;

        MfEncoderCallbacks m_callbacks;
        const std::atomic<bool>* m_cancelToken{ nullptr };
        int m_width{};
        int m_height{};
        int m_codedW{};
        int m_codedH{};
        int m_fps{};
        MovieCodec m_activeCodec{ MovieCodec::H264 };
        bool m_isAsync{};
        bool m_d3dManagerAttached{};
        bool m_providesSamples{};
        bool m_streamingStarted{};
        DWORD m_inId{};
        DWORD m_outId{};
        DWORD m_outBufSize{};
        uint32_t m_needInputCount{};
    };
}
