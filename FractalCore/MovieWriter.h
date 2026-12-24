#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Fractal
{
    enum class MovieCodec
    {
        H264,
        Hevc
    };

    struct EncodedAacTrack;

    // Color-tagged H.264 / HEVC MP4 writer: hardware-accelerated Media Foundation
    // encoding with software MFT fallback, optional AAC-LC audio track muxing,
    // full-range BT.709/sRGB color metadata, and 64-bit media sizes and sample offsets.
    class MovieWriter
    {
    public:
        MovieWriter(
            const std::wstring& path,
            int width,
            int height,
            int fps,
            MovieCodec codec = MovieCodec::H264,
            const std::atomic<bool>* cancelToken = nullptr);
        ~MovieWriter();
        MovieWriter(const MovieWriter&) = delete;
        MovieWriter& operator=(const MovieWriter&) = delete;
        void WriteFrame(const std::vector<uint32_t>& bgra);
        void SetAudioTrack(const EncodedAacTrack& audioTrack);
        void Finish();
        MovieCodec ActiveCodec() const noexcept;
    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
}
