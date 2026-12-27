#include "MovieWriter.h"
#include "AudioTrack.h"
#include "MfEncoderSession.h"
#include "Mp4Muxer.h"
#include "VideoBitstream.h"

#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "ole32.lib")

namespace Fractal
{
    using Microsoft::WRL::ComPtr;
    using namespace detail;

    struct MovieWriter::Impl
    {
        Mp4FileWriter muxer;
        int width{};
        int height{};
        int fps{};
        bool finished{};
        uint64_t submittedFrames{};

        std::vector<uint8_t> vps;
        std::vector<uint8_t> sps;
        std::vector<uint8_t> pps;
        std::optional<EncodedAacTrack> pendingAudioTrack;
        std::vector<std::pair<const uint8_t*, size_t>> scratchNalus;
        std::vector<uint8_t> scratchMp4Sample;

        // Declared last so MfEncoderSession tears down MFT/callbacks before muxer or scratch buffers.
        MfEncoderSession encoder;

        Impl(
            const std::wstring& path,
            int w,
            int h,
            int rate,
            MovieCodec requestedCodec,
            const std::atomic<bool>* cancel)
            : width(w)
            , height(h)
            , fps(rate)
            , encoder(
                w,
                h,
                rate,
                requestedCodec,
                cancel,
                MfEncoderCallbacks{
                    [this](MovieCodec codec, IMFSample* sample) { HandleEncodedSample(codec, sample); },
                    [this](MovieCodec codec, const uint8_t* blob, size_t len) { AbsorbSequenceHeaderBlob(codec, blob, len); },
                    [this]() { vps.clear(); sps.clear(); pps.clear(); }
                })
        {
            muxer.Open(path, encoder.ActiveCodec());
        }

        void AbsorbParamNal(MovieCodec codec, const uint8_t* p, size_t n)
        {
            if (n == 0) return;
            const auto& desc = GetMovieCodecDescriptor(codec);
            const uint8_t nalType = desc.extractNalType(p[0]);
            if (nalType == desc.vpsNalType)
            {
                vps.assign(p, p + n);
            }
            else if (nalType == desc.spsNalType)
            {
                sps = desc.patchSps(p, n, width, height);
            }
            else if (nalType == desc.ppsNalType)
            {
                pps.assign(p, p + n);
            }
        }

        void AbsorbSequenceHeaderBlob(MovieCodec codec, const uint8_t* blob, size_t len)
        {
            SplitAnnexB(blob, len, scratchNalus);
            for (const auto& [ptr, n] : scratchNalus)
            {
                AbsorbParamNal(codec, ptr, n);
            }
        }

        void HandleEncodedSample(MovieCodec codec, IMFSample* sample)
        {
            if (!sample) return;
            ComPtr<IMFMediaBuffer> buf;
            CheckMf(sample->ConvertToContiguousBuffer(&buf));
            BYTE* raw = nullptr;
            DWORD len = 0;
            CheckMf(buf->Lock(&raw, nullptr, &len));
            struct UnlockGuard { IMFMediaBuffer* b; ~UnlockGuard() { b->Unlock(); } } unlock{ buf.Get() };
            if (len == 0) return;

            SplitAnnexB(raw, len, scratchNalus);

            const auto& desc = GetMovieCodecDescriptor(codec);
            scratchMp4Sample.clear();
            scratchMp4Sample.reserve(static_cast<size_t>(len) + 16);
            bool isKey = false;
            UINT32 cleanPoint = 0;
            if (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &cleanPoint)) && cleanPoint != 0)
                isKey = true;

            for (const auto& [ptr, n] : scratchNalus)
            {
                const uint8_t nalType = desc.extractNalType(ptr[0]);
                if (desc.isParamNal(nalType))
                {
                    AbsorbParamNal(codec, ptr, n);
                    continue;
                }
                if (desc.isAudNal(nalType)) continue;
                if (desc.isKeyNal(nalType)) isKey = true;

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

        void Write(const std::vector<uint32_t>& pixels)
        {
            if (encoder.IsCanceled()) return;
            if (finished || pixels.size() != static_cast<size_t>(width) * height)
                throw std::invalid_argument("Movie frame dimensions do not match the stream.");
            if (submittedFrames == 3600ULL * 120ULL)
                throw std::runtime_error("Movie exceeds the supported duration.");

            ScopedThreadComGuard threadCom;
            if (!threadCom.Ok()) CheckMf(threadCom.status, "COM initialization failed");

            const int codedW = encoder.CodedWidth();
            const int codedH = encoder.CodedHeight();
            const DWORD nv12Bytes = static_cast<DWORD>(static_cast<size_t>(codedW) * codedH * 3 / 2);
            ComPtr<IMFMediaBuffer> buffer;
            CheckMf(MFCreateAlignedMemoryBuffer(nv12Bytes, MF_16_BYTE_ALIGNMENT, &buffer));

            BYTE* dst = nullptr;
            CheckMf(buffer->Lock(&dst, nullptr, nullptr));
            ConvertBgraToNv12FullRangeBT709(pixels.data(), width, height, dst, codedW, codedH);
            CheckMf(buffer->Unlock());
            CheckMf(buffer->SetCurrentLength(nv12Bytes));

            ComPtr<IMFSample> sample;
            CheckMf(MFCreateSample(&sample));
            CheckMf(sample->AddBuffer(buffer.Get()));
            const LONGLONG startTicks = static_cast<LONGLONG>(submittedFrames * 10'000'000ULL / static_cast<uint64_t>(fps));
            const LONGLONG nextTicks = static_cast<LONGLONG>((submittedFrames + 1) * 10'000'000ULL / static_cast<uint64_t>(fps));
            CheckMf(sample->SetSampleTime(startTicks));
            CheckMf(sample->SetSampleDuration(nextTicks - startTicks));

            if (encoder.SubmitNv12Sample(sample.Get()))
            {
                ++submittedFrames;
            }
        }

        void SetAudioTrack(const EncodedAacTrack& track)
        {
            if (finished || track.Empty()) return;
            pendingAudioTrack = track;
        }

        void Finish()
        {
            if (finished || encoder.IsCanceled()) return;
            if (submittedFrames == 0) throw std::runtime_error("Cannot save a movie with no frames.");

            ScopedThreadComGuard threadCom;
            if (!threadCom.Ok()) CheckMf(threadCom.status, "COM initialization failed");

            encoder.DrainAndEndStreaming();
            if (encoder.IsCanceled()) return;

            Mp4AudioConfig audioCfg{};
            const Mp4AudioConfig* audioCfgPtr = nullptr;
            if (pendingAudioTrack && !pendingAudioTrack->Empty())
            {
                for (const auto& frame : pendingAudioTrack->frames)
                {
                    muxer.WriteAudioSample(frame.data.data(), frame.data.size(), frame.durationSamples);
                }
                audioCfg.sampleRate = pendingAudioTrack->sampleRate;
                audioCfg.channels = pendingAudioTrack->channels;
                audioCfg.avgBitrate = pendingAudioTrack->avgBitrate;
                audioCfg.maxBitrate = pendingAudioTrack->maxBitrate;
                audioCfg.audioSpecificConfig = pendingAudioTrack->audioSpecificConfig;
                audioCfgPtr = &audioCfg;
            }

            muxer.Finalize(width, height, fps, encoder.ActiveCodec(), vps, sps, pps, audioCfgPtr);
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
        : m_impl(std::make_unique<Impl>(path, width, height, fps, codec, cancelToken))
    {
    }

    MovieWriter::~MovieWriter() = default;
    void MovieWriter::WriteFrame(const std::vector<uint32_t>& bgra) { m_impl->Write(bgra); }
    void MovieWriter::SetAudioTrack(const EncodedAacTrack& audioTrack) { m_impl->SetAudioTrack(audioTrack); }
    void MovieWriter::Finish() { m_impl->Finish(); }
    MovieCodec MovieWriter::ActiveCodec() const noexcept { return m_impl->encoder.ActiveCodec(); }
}
