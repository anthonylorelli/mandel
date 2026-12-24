#pragma once

#include "ColorTheme.h"
#include "PaletteSettings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Fractal
{
    enum class AudioReactivityPreset
    {
        BeatPulse = 0,
        Ambient = 1,
        ReliefSculpt = 2,
        JuliaDance = 3,
        Custom = 4
    };

    inline constexpr std::array<AudioReactivityPreset, 5> GetAllAudioReactivityPresets() noexcept
    {
        return {
            AudioReactivityPreset::BeatPulse,
            AudioReactivityPreset::Ambient,
            AudioReactivityPreset::ReliefSculpt,
            AudioReactivityPreset::JuliaDance,
            AudioReactivityPreset::Custom
        };
    }

    const wchar_t* GetAudioPresetName(AudioReactivityPreset preset) noexcept;
    const char* GetAudioPresetToken(AudioReactivityPreset preset) noexcept;
    bool TryParseAudioPreset(std::string_view token, AudioReactivityPreset& outPreset) noexcept;
    bool TryParseAudioPreset(std::wstring_view token, AudioReactivityPreset& outPreset) noexcept;

    struct AudioReactivitySettings
    {
        static constexpr float MinSensitivity = 0.1f;
        static constexpr float MaxSensitivity = 3.0f;
        static constexpr float MinSmoothing = 0.0f;
        static constexpr float MaxSmoothing = 0.92f;

        AudioReactivityPreset preset{ AudioReactivityPreset::BeatPulse };
        float sensitivity{ 1.0f };
        float smoothing{ 0.30f };
        float phaseAmount{ 0.85f };
        float frequencyAmount{ 0.35f };
        float lightingStrengthAmount{ 0.70f };
        float lightingAzimuthAmount{ 0.30f };
        float zoomSurgeAmount{ 0.75f };
        float juliaAmount{ 0.35f };
        bool showViewportSpectrum{ true };

        static AudioReactivitySettings FromPreset(AudioReactivityPreset preset) noexcept;
        void ApplyPreset(AudioReactivityPreset targetPreset) noexcept;
        void Sanitize() noexcept;
        bool HasPaletteOrLightingModulation() const noexcept;
        bool HasAnyVisualModulation(bool isJulia) const noexcept;
    };

    struct AudioFrameMetrics
    {
        static constexpr size_t kSpectrumBars = 32;

        float bass{ 0.0f };       // 20 - 250 Hz normalized [0, 1]
        float mid{ 0.0f };        // 250 - 2000 Hz normalized [0, 1]
        float treble{ 0.0f };     // 2000 - 12000 Hz normalized [0, 1]
        float rms{ 0.0f };        // Overall loudness [0, 1]
        float beat{ 0.0f };       // Exponentially decaying beat/onset impulse [0, 1]
        bool beatTriggered{ false };
        bool silent{ true };
        std::array<float, kSpectrumBars> spectrum{};
        std::array<float, kSpectrumBars> peakHold{};
    };

    struct AudioModulationState
    {
        float phaseDelta{ 0.0f };             // Additive phase shift in [0, 1)
        float frequencyScale{ 1.0f };         // Multiplier on base frequency
        float lightStrengthScale{ 1.0f };     // Multiplier on base 3D lighting strength
        float lightAzimuthDeltaDeg{ 0.0f };   // Additive light angle shift in [0, 360)
        double zoomSpeedMultiplier{ 1.0 };    // Multiplier on live / movie zoom speed
        double juliaOffsetX{ 0.0 };           // Bounded perturbation around base Julia Re(c)
        double juliaOffsetY{ 0.0 };           // Bounded perturbation around base Julia Im(c)
        double juliaTourSpeedMultiplier{ 1.0 }; // Multiplier on Julia random tour speed
    };

    // Apply non-destructive audio modulation onto a base PaletteSettings copy.
    PaletteSettings ApplyAudioModulationToPalette(
        const PaletteSettings& base,
        const AudioModulationState& mod) noexcept;

    // Portable 2048-point Hann-windowed Radix-2 FFT analyzer with logarithmic 32-bar spectrum,
    // adaptive AGC + silence gate, spectral-flux beat detector, and frame-rate-independent smoothing.
    class AudioSpectrumAnalyzer
    {
    public:
        static constexpr size_t kFftSize = 2048;
        static constexpr size_t kHalfBins = kFftSize / 2;

        AudioSpectrumAnalyzer();

        void Reset() noexcept;
        void PushSamples(const float* monoSamples, size_t count, uint32_t sampleRate) noexcept;
        AudioFrameMetrics Analyze(double dtSeconds, float smoothing) noexcept;
        uint32_t SampleRate() const noexcept { return m_sampleRate; }

    private:
        struct BinRange
        {
            size_t start{ 1 };
            size_t end{ 2 };
            float tilt{ 1.0f };
        };

        void RebuildFrequencyBins(uint32_t sampleRate) noexcept;
        void RunFftInPlace() noexcept;

        std::array<float, kFftSize> m_window{};
        std::array<float, kFftSize> m_twiddleCos{};
        std::array<float, kFftSize> m_twiddleSin{};
        std::array<uint16_t, kFftSize> m_bitRev{};

        std::array<float, kFftSize> m_ring{};
        size_t m_ringWritePos{ 0 };
        size_t m_samplesAccumulated{ 0 };
        uint32_t m_sampleRate{ 48000 };
        uint32_t m_configuredSampleRate{ 0 };

        std::array<float, kFftSize> m_fftRe{};
        std::array<float, kFftSize> m_fftIm{};
        std::array<float, kHalfBins + 1> m_mag{};
        std::array<float, kHalfBins + 1> m_prevMag{};
        bool m_hasPrevMag{ false };

        std::array<BinRange, AudioFrameMetrics::kSpectrumBars> m_barRanges{};
        BinRange m_bassRange{};
        BinRange m_midRange{};
        BinRange m_trebleRange{};
        size_t m_fluxEndBin{ 16 };

        float m_agcPeak{ 0.25f };
        float m_fluxAvg{ 0.0f };
        double m_beatCooldown{ 0.0 };
        float m_beatEnvelope{ 0.0f };

        float m_smoothBass{ 0.0f };
        float m_smoothMid{ 0.0f };
        float m_smoothTreble{ 0.0f };
        float m_smoothRms{ 0.0f };
        std::array<float, AudioFrameMetrics::kSpectrumBars> m_smoothBars{};
        std::array<float, AudioFrameMetrics::kSpectrumBars> m_peakHold{};
    };

    // Converts smoothed AudioFrameMetrics into bounded, non-destructive visual modulation state.
    class AudioModulationEvaluator
    {
    public:
        void Reset() noexcept;
        AudioModulationState Step(
            const AudioFrameMetrics& metrics,
            const AudioReactivitySettings& settings,
            double dtSeconds) noexcept;
        const AudioModulationState& Current() const noexcept { return m_state; }

    private:
        double m_phaseAccum{ 0.0 };
        double m_azimuthAccum{ 0.0 };
        double m_juliaAngle{ 0.0 };
        double m_juliaRadiusSmooth{ 0.0 };
        AudioModulationState m_state{};
    };

    // Renders a palette-colored 32-bar spectrum meter with peak hold caps and beat glow
    // into a premultiplied BGRA buffer (transparent background where empty).
    void RenderSpectrumBarsBgra(
        const AudioFrameMetrics& metrics,
        const ColorTheme& theme,
        float phaseOffset,
        bool invertPalette,
        uint32_t* destBgra,
        int width,
        int height,
        bool darkBackdrop = true) noexcept;
}
