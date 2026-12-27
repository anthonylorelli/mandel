#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Fractal
{
    struct AudioInputDevice
    {
        std::wstring id;          // Empty string represents Default System Audio (Loopback)
        std::wstring displayName; // Human-readable label shown in UI
        bool isLoopback{ true };  // true = WASAPI render loopback (eRender), false = capture input (eCapture)
        bool isDefault{ false };  // true = follows Windows default render endpoint automatically
    };

    // Enumerates available audio sources:
    // Entry 0 is always "Default System Audio (Loopback)", followed by active render
    // endpoints (loopback) and active capture endpoints (microphone / line-in).
    // Safe on headless systems with zero audio hardware.
    std::vector<AudioInputDevice> EnumerateAudioSources();

    // Real-time WASAPI audio capture engine (loopback & optional capture input) with
    // lock-free SPSC mono sample ring buffer and automatic default-device hot-swap.
    class AudioCaptureEngine
    {
    public:
        static constexpr size_t kRingCapacity = 32768; // ~682 ms at 48 kHz (power of 2)

        AudioCaptureEngine() = default;
        ~AudioCaptureEngine();

        AudioCaptureEngine(const AudioCaptureEngine&) = delete;
        AudioCaptureEngine& operator=(const AudioCaptureEngine&) = delete;

        // Starts capturing from the requested device (empty deviceId + isLoopback=true uses default loopback).
        // Returns true if the capture thread started and initialized the audio stream.
        bool Start(const std::wstring& deviceId, bool isLoopback);
        void Stop();

        bool IsRunning() const noexcept { return m_running.load(std::memory_order_acquire); }
        uint32_t SampleRate() const noexcept { return m_sampleRate.load(std::memory_order_acquire); }

        std::wstring ActiveDeviceLabel() const;
        std::wstring LastError() const;

        // Drains any newly captured mono float samples [-1, 1] without blocking the capture thread.
        size_t DrainSamples(std::vector<float>& outMono, uint32_t& outSampleRate);

    private:
        void PushMonoSamples(const float* samples, size_t count) noexcept;
        void PushSilenceSamples(size_t count) noexcept;
        void SetActiveDeviceLabel(std::wstring label);
        void SetLastError(std::wstring error);
        void CaptureThreadMain(std::wstring deviceId, bool isLoopback);

        std::array<float, kRingCapacity> m_ring{};
        std::atomic<uint32_t> m_writeIdx{ 0 };
        std::atomic<uint32_t> m_readIdx{ 0 };
        std::atomic<uint32_t> m_sampleRate{ 48000 };
        std::atomic<bool> m_stopRequested{ false };
        std::atomic<bool> m_running{ false };
        std::atomic<bool> m_initDone{ false };
        std::atomic<bool> m_initOk{ false };

        mutable std::mutex m_statusMutex;
        std::wstring m_activeDeviceLabel;
        std::wstring m_lastError;

        std::thread m_thread;
    };
}
