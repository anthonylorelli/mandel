#include "AudioReactivity.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cwctype>
#include <numbers>

namespace Fractal
{
    namespace
    {
        std::string NormalizeTokenAscii(std::string_view token)
        {
            std::string out;
            out.reserve(token.size());
            for (char ch : token)
            {
                const unsigned char uch = static_cast<unsigned char>(ch);
                if (std::isspace(uch) || ch == '-' || ch == '_') continue;
                out.push_back(static_cast<char>(std::tolower(uch)));
            }
            return out;
        }

        float SanitizeUnit(float v, float fallback) noexcept
        {
            return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : fallback;
        }

        float CompressMagnitude(float x) noexcept
        {
            if (!std::isfinite(x) || x <= 0.0f) return 0.0f;
            constexpr float kKnee = 3.5f;
            static const float kInvDenom = 1.0f / std::log1p(kKnee);
            return std::clamp(std::log1p(kKnee * x) * kInvDenom, 0.0f, 1.0f);
        }

        float SmoothApproach(float current, float target, double dt, double tauAttack, double tauRelease) noexcept
        {
            const double tau = (target >= current) ? tauAttack : tauRelease;
            if (tau <= 1e-6) return target;
            const float alpha = static_cast<float>(1.0 - std::exp(-dt / tau));
            return current + (target - current) * std::clamp(alpha, 0.0f, 1.0f);
        }

        uint32_t PackPremulBgra(uint8_t r, uint8_t g, uint8_t b, uint8_t a) noexcept
        {
            const uint32_t pr = (static_cast<uint32_t>(r) * a + 127u) / 255u;
            const uint32_t pg = (static_cast<uint32_t>(g) * a + 127u) / 255u;
            const uint32_t pb = (static_cast<uint32_t>(b) * a + 127u) / 255u;
            return (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb;
        }

        uint32_t AlphaBlendOverPremul(uint32_t dst, uint8_t srcR, uint8_t srcG, uint8_t srcB, uint8_t srcA) noexcept
        {
            if (srcA == 0) return dst;
            if (srcA == 255) return PackPremulBgra(srcR, srcG, srcB, 255);
            const uint32_t dstA = (dst >> 24) & 255u;
            const uint32_t dstR = (dst >> 16) & 255u;
            const uint32_t dstG = (dst >> 8) & 255u;
            const uint32_t dstB = dst & 255u;

            const uint32_t sR = (static_cast<uint32_t>(srcR) * srcA + 127u) / 255u;
            const uint32_t sG = (static_cast<uint32_t>(srcG) * srcA + 127u) / 255u;
            const uint32_t sB = (static_cast<uint32_t>(srcB) * srcA + 127u) / 255u;
            const uint32_t invA = 255u - srcA;

            const uint32_t outA = std::min<uint32_t>(255u, srcA + (dstA * invA + 127u) / 255u);
            const uint32_t outR = std::min<uint32_t>(255u, sR + (dstR * invA + 127u) / 255u);
            const uint32_t outG = std::min<uint32_t>(255u, sG + (dstG * invA + 127u) / 255u);
            const uint32_t outB = std::min<uint32_t>(255u, sB + (dstB * invA + 127u) / 255u);
            return (outA << 24) | (outR << 16) | (outG << 8) | outB;
        }
    }

    const wchar_t* GetAudioPresetName(AudioReactivityPreset preset) noexcept
    {
        switch (preset)
        {
        case AudioReactivityPreset::BeatPulse: return L"Beat Pulse";
        case AudioReactivityPreset::Ambient: return L"Ambient";
        case AudioReactivityPreset::ReliefSculpt: return L"Relief Sculpt";
        case AudioReactivityPreset::JuliaDance: return L"Julia Dance";
        case AudioReactivityPreset::Custom:
        default: return L"Custom";
        }
    }

    const char* GetAudioPresetToken(AudioReactivityPreset preset) noexcept
    {
        switch (preset)
        {
        case AudioReactivityPreset::BeatPulse: return "beat-pulse";
        case AudioReactivityPreset::Ambient: return "ambient";
        case AudioReactivityPreset::ReliefSculpt: return "relief-sculpt";
        case AudioReactivityPreset::JuliaDance: return "julia-dance";
        case AudioReactivityPreset::Custom:
        default: return "custom";
        }
    }

    bool TryParseAudioPreset(std::string_view token, AudioReactivityPreset& outPreset) noexcept
    {
        const std::string norm = NormalizeTokenAscii(token);
        if (norm == "beatpulse" || norm == "beat" || norm == "pulse" || norm == "club")
        {
            outPreset = AudioReactivityPreset::BeatPulse;
            return true;
        }
        if (norm == "ambient" || norm == "subtle" || norm == "chill")
        {
            outPreset = AudioReactivityPreset::Ambient;
            return true;
        }
        if (norm == "reliefsculpt" || norm == "relief" || norm == "lighting" || norm == "sculpt")
        {
            outPreset = AudioReactivityPreset::ReliefSculpt;
            return true;
        }
        if (norm == "juliadance" || norm == "julia" || norm == "dance")
        {
            outPreset = AudioReactivityPreset::JuliaDance;
            return true;
        }
        if (norm == "custom")
        {
            outPreset = AudioReactivityPreset::Custom;
            return true;
        }
        return false;
    }

    bool TryParseAudioPreset(std::wstring_view token, AudioReactivityPreset& outPreset) noexcept
    {
        std::string ascii;
        ascii.reserve(token.size());
        for (wchar_t ch : token)
        {
            if (ch < 0 || ch > 127) return false;
            ascii.push_back(static_cast<char>(ch));
        }
        return TryParseAudioPreset(ascii, outPreset);
    }

    AudioReactivitySettings AudioReactivitySettings::FromPreset(AudioReactivityPreset targetPreset) noexcept
    {
        AudioReactivitySettings s{};
        s.ApplyPreset(targetPreset);
        return s;
    }

    void AudioReactivitySettings::ApplyPreset(AudioReactivityPreset targetPreset) noexcept
    {
        preset = targetPreset;
        switch (targetPreset)
        {
        case AudioReactivityPreset::BeatPulse:
            smoothing = 0.30f;
            phaseAmount = 0.85f;
            frequencyAmount = 0.35f;
            lightingStrengthAmount = 0.70f;
            lightingAzimuthAmount = 0.30f;
            zoomSurgeAmount = 0.75f;
            juliaAmount = 0.35f;
            break;
        case AudioReactivityPreset::Ambient:
            smoothing = 0.68f;
            phaseAmount = 0.55f;
            frequencyAmount = 0.12f;
            lightingStrengthAmount = 0.25f;
            lightingAzimuthAmount = 0.35f;
            zoomSurgeAmount = 0.25f;
            juliaAmount = 0.15f;
            break;
        case AudioReactivityPreset::ReliefSculpt:
            smoothing = 0.45f;
            phaseAmount = 0.25f;
            frequencyAmount = 0.10f;
            lightingStrengthAmount = 1.00f;
            lightingAzimuthAmount = 0.85f;
            zoomSurgeAmount = 0.20f;
            juliaAmount = 0.15f;
            break;
        case AudioReactivityPreset::JuliaDance:
            smoothing = 0.40f;
            phaseAmount = 0.50f;
            frequencyAmount = 0.20f;
            lightingStrengthAmount = 0.35f;
            lightingAzimuthAmount = 0.25f;
            zoomSurgeAmount = 0.35f;
            juliaAmount = 0.90f;
            break;
        case AudioReactivityPreset::Custom:
        default:
            break;
        }
        Sanitize();
    }

    void AudioReactivitySettings::Sanitize() noexcept
    {
        const int p = static_cast<int>(preset);
        if (p < static_cast<int>(AudioReactivityPreset::BeatPulse) ||
            p > static_cast<int>(AudioReactivityPreset::Custom))
        {
            preset = AudioReactivityPreset::BeatPulse;
        }
        sensitivity = std::isfinite(sensitivity)
            ? std::clamp(sensitivity, MinSensitivity, MaxSensitivity)
            : 1.0f;
        smoothing = std::isfinite(smoothing)
            ? std::clamp(smoothing, MinSmoothing, MaxSmoothing)
            : 0.30f;
        phaseAmount = SanitizeUnit(phaseAmount, 0.85f);
        frequencyAmount = SanitizeUnit(frequencyAmount, 0.35f);
        lightingStrengthAmount = SanitizeUnit(lightingStrengthAmount, 0.70f);
        lightingAzimuthAmount = SanitizeUnit(lightingAzimuthAmount, 0.30f);
        zoomSurgeAmount = SanitizeUnit(zoomSurgeAmount, 0.75f);
        juliaAmount = SanitizeUnit(juliaAmount, 0.35f);
    }

    bool AudioReactivitySettings::HasPaletteOrLightingModulation() const noexcept
    {
        return phaseAmount > 1e-4f || frequencyAmount > 1e-4f ||
               lightingStrengthAmount > 1e-4f || lightingAzimuthAmount > 1e-4f;
    }

    bool AudioReactivitySettings::HasAnyVisualModulation(bool isJulia) const noexcept
    {
        return HasPaletteOrLightingModulation() || zoomSurgeAmount > 1e-4f ||
               (isJulia && juliaAmount > 1e-4f);
    }

    PaletteSettings ApplyAudioModulationToPalette(
        const PaletteSettings& base,
        const AudioModulationState& mod) noexcept
    {
        PaletteSettings out = base;

        const float baseFreq = (std::isfinite(base.frequency) && base.frequency > 0.0f) ? base.frequency : 1.0f;
        const float freqScale = (std::isfinite(mod.frequencyScale) && mod.frequencyScale > 0.0f)
            ? std::clamp(mod.frequencyScale, 0.25f, 2.5f)
            : 1.0f;
        out.frequency = std::clamp(baseFreq * freqScale, 0.0005f, 5.0f);

        const double basePhase = std::isfinite(base.phaseOffset) ? static_cast<double>(base.phaseOffset) : 0.0;
        const double deltaPhase = std::isfinite(mod.phaseDelta) ? static_cast<double>(mod.phaseDelta) : 0.0;
        const double wrappedPhase = (basePhase + deltaPhase) - std::floor(basePhase + deltaPhase);
        out.phaseOffset = (wrappedPhase >= 1.0) ? 0.0f : static_cast<float>(wrappedPhase);

        if (out.lighting.enabled)
        {
            const float baseStrength = std::isfinite(base.lighting.strength) ? base.lighting.strength : 1.0f;
            const float strScale = (std::isfinite(mod.lightStrengthScale) && mod.lightStrengthScale > 0.0f)
                ? std::clamp(mod.lightStrengthScale, 0.25f, 2.5f)
                : 1.0f;
            out.lighting.strength = std::clamp(
                baseStrength * strScale,
                DirectionalLightingParams::MinStrength,
                DirectionalLightingParams::MaxStrength);

            const float baseAz = std::isfinite(base.lighting.azimuthDeg) ? base.lighting.azimuthDeg : 135.0f;
            const float deltaAz = std::isfinite(mod.lightAzimuthDeltaDeg) ? mod.lightAzimuthDeltaDeg : 0.0f;
            float az = std::fmod(baseAz + deltaAz, 360.0f);
            if (az < 0.0f) az += 360.0f;
            out.lighting.azimuthDeg = az;
        }
        return out;
    }

    AudioSpectrumAnalyzer::AudioSpectrumAnalyzer()
    {
        // Precompute Hann window and bit-reversal / twiddle tables for 2048-point Radix-2 FFT.
        constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;
        for (size_t i = 0; i < kFftSize; ++i)
        {
            m_window[i] = 0.5f * (1.0f - std::cos(kTwoPi * static_cast<float>(i) / static_cast<float>(kFftSize - 1)));
            const float angle = -kTwoPi * static_cast<float>(i) / static_cast<float>(kFftSize);
            m_twiddleCos[i] = std::cos(angle);
            m_twiddleSin[i] = std::sin(angle);
        }

        size_t logN = 0;
        for (size_t s = kFftSize; s > 1; s >>= 1) ++logN;
        for (size_t i = 0; i < kFftSize; ++i)
        {
            size_t rev = 0;
            size_t x = i;
            for (size_t b = 0; b < logN; ++b)
            {
                rev = (rev << 1) | (x & 1u);
                x >>= 1;
            }
            m_bitRev[i] = static_cast<uint16_t>(rev);
        }

        RebuildFrequencyBins(m_sampleRate);
        Reset();
    }

    void AudioSpectrumAnalyzer::Reset() noexcept
    {
        m_ring.fill(0.0f);
        m_ringWritePos = 0;
        m_samplesAccumulated = 0;
        m_mag.fill(0.0f);
        m_prevMag.fill(0.0f);
        m_hasPrevMag = false;
        m_agcPeak = 0.25f;
        m_fluxAvg = 0.0f;
        m_beatCooldown = 0.0;
        m_beatEnvelope = 0.0f;
        m_smoothBass = 0.0f;
        m_smoothMid = 0.0f;
        m_smoothTreble = 0.0f;
        m_smoothRms = 0.0f;
        m_smoothBars.fill(0.0f);
        m_peakHold.fill(0.0f);
    }

    void AudioSpectrumAnalyzer::RebuildFrequencyBins(uint32_t sampleRate) noexcept
    {
        const uint32_t safeSr = std::clamp<uint32_t>(sampleRate, 8000u, 384000u);
        m_configuredSampleRate = safeSr;
        const double binHz = static_cast<double>(safeSr) / static_cast<double>(kFftSize);

        auto freqToBin = [&](double hz) -> size_t
        {
            const double raw = std::floor(hz / binHz + 0.5);
            return static_cast<size_t>(std::clamp(raw, 1.0, static_cast<double>(kHalfBins)));
        };

        auto makeRange = [&](double loHz, double hiHz, float tilt) -> BinRange
        {
            const size_t b0 = freqToBin(loHz);
            const size_t b1 = std::max(b0 + 1, std::min<size_t>(kHalfBins + 1, freqToBin(hiHz) + 1));
            return BinRange{ b0, b1, tilt };
        };

        const double nyquist = static_cast<double>(safeSr) * 0.45;
        m_bassRange = makeRange(20.0, std::min(250.0, nyquist), 1.0f);
        m_midRange = makeRange(std::min(250.0, nyquist * 0.5), std::min(2000.0, nyquist), 1.25f);
        m_trebleRange = makeRange(std::min(2000.0, nyquist * 0.7), std::min(12000.0, nyquist), 1.60f);
        m_fluxEndBin = std::max<size_t>(m_bassRange.end, std::min<size_t>(kHalfBins + 1, freqToBin(std::min(300.0, nyquist)) + 1));

        const double minBarHz = 32.0;
        const double maxBarHz = std::max(minBarHz * 2.0, std::min(16000.0, nyquist));
        const double ratio = maxBarHz / minBarHz;
        constexpr size_t kBars = AudioFrameMetrics::kSpectrumBars;

        for (size_t i = 0; i < kBars; ++i)
        {
            const double f0 = minBarHz * std::pow(ratio, static_cast<double>(i) / static_cast<double>(kBars));
            const double f1 = minBarHz * std::pow(ratio, static_cast<double>(i + 1) / static_cast<double>(kBars));
            const double fCenter = std::sqrt(f0 * f1);
            const float tilt = std::clamp(static_cast<float>(std::sqrt(fCenter / 250.0)), 1.0f, 3.2f);
            m_barRanges[i] = makeRange(f0, f1, tilt);
        }
    }

    void AudioSpectrumAnalyzer::PushSamples(const float* monoSamples, size_t count, uint32_t sampleRate) noexcept
    {
        if (sampleRate >= 8000u && sampleRate <= 384000u)
        {
            m_sampleRate = sampleRate;
            if (m_configuredSampleRate != sampleRate)
            {
                RebuildFrequencyBins(sampleRate);
            }
        }
        if (!monoSamples || count == 0) return;

        // If more than kFftSize samples arrive in a burst, keep the most recent kFftSize samples.
        size_t offset = 0;
        if (count > kFftSize)
        {
            offset = count - kFftSize;
            count = kFftSize;
        }
        for (size_t i = 0; i < count; ++i)
        {
            const float s = monoSamples[offset + i];
            m_ring[m_ringWritePos] = std::isfinite(s) ? std::clamp(s, -4.0f, 4.0f) : 0.0f;
            m_ringWritePos = (m_ringWritePos + 1) & (kFftSize - 1);
        }
        m_samplesAccumulated = std::min(kFftSize, m_samplesAccumulated + count);
    }

    void AudioSpectrumAnalyzer::RunFftInPlace() noexcept
    {
        for (size_t len = 2; len <= kFftSize; len <<= 1)
        {
            const size_t half = len >> 1;
            const size_t step = kFftSize / len;
            for (size_t i = 0; i < kFftSize; i += len)
            {
                size_t twIdx = 0;
                for (size_t j = 0; j < half; ++j)
                {
                    const float wr = m_twiddleCos[twIdx];
                    const float wi = m_twiddleSin[twIdx];
                    twIdx += step;

                    const size_t uIdx = i + j;
                    const size_t vIdx = uIdx + half;
                    const float tr = wr * m_fftRe[vIdx] - wi * m_fftIm[vIdx];
                    const float ti = wr * m_fftIm[vIdx] + wi * m_fftRe[vIdx];
                    const float ur = m_fftRe[uIdx];
                    const float ui = m_fftIm[uIdx];

                    m_fftRe[uIdx] = ur + tr;
                    m_fftIm[uIdx] = ui + ti;
                    m_fftRe[vIdx] = ur - tr;
                    m_fftIm[vIdx] = ui - ti;
                }
            }
        }
    }

    AudioFrameMetrics AudioSpectrumAnalyzer::Analyze(double dtSeconds, float smoothing) noexcept
    {
        const double dt = std::isfinite(dtSeconds) ? std::clamp(dtSeconds, 0.001, 0.25) : (1.0 / 60.0);
        const float sm = std::isfinite(smoothing)
            ? std::clamp(smoothing, AudioReactivitySettings::MinSmoothing, AudioReactivitySettings::MaxSmoothing)
            : 0.30f;

        if (m_configuredSampleRate != m_sampleRate)
        {
            RebuildFrequencyBins(m_sampleRate);
        }

        // Copy chronological ring buffer into bit-reversed FFT arrays with Hann window and compute RMS.
        double sumSq = 0.0;
        for (size_t i = 0; i < kFftSize; ++i)
        {
            const float sample = m_ring[(m_ringWritePos + i) & (kFftSize - 1)];
            sumSq += static_cast<double>(sample) * static_cast<double>(sample);
            const size_t rev = m_bitRev[i];
            m_fftRe[rev] = sample * m_window[i];
            m_fftIm[rev] = 0.0f;
        }
        const float rawRms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(kFftSize)));

        RunFftInPlace();

        // Normalize so a unit-amplitude pure sine wave has L2 band energy ~ 1.0 across its Hann main + side lobes.
        constexpr float kNormScale = 3.266f / static_cast<float>(kFftSize);
        for (size_t k = 0; k <= kHalfBins; ++k)
        {
            const float re = m_fftRe[k];
            const float im = m_fftIm[k];
            m_mag[k] = std::sqrt(re * re + im * im) * kNormScale;
        }

        auto computeBandEnergy = [&](const BinRange& range) noexcept -> float
        {
            double e2 = 0.0;
            for (size_t k = range.start; k < range.end; ++k)
            {
                const double m = static_cast<double>(m_mag[k]);
                e2 += m * m;
            }
            return static_cast<float>(std::sqrt(e2)) * range.tilt;
        };

        const float bassRaw = computeBandEnergy(m_bassRange);
        const float midRaw = computeBandEnergy(m_midRange);
        const float trebleRaw = computeBandEnergy(m_trebleRange);

        // Silence noise gate (-65 dBFS floor with smooth knee to -54 dBFS).
        constexpr float kNoiseGateFloor = 5.6e-4f;
        constexpr float kNoiseGateKnee = 1.5e-3f;
        const bool isSilent = (rawRms < kNoiseGateFloor);
        const float gate = isSilent ? 0.0f : std::clamp((rawRms - kNoiseGateFloor) / kNoiseGateKnee, 0.0f, 1.0f);

        // Adaptive AGC tracks musical loudness without amplifying silence.
        const float framePeak = std::max({ rawRms * 1.4f, bassRaw, midRaw, trebleRaw });
        if (!isSilent)
        {
            const float agcTarget = std::max(framePeak, 0.02f);
            m_agcPeak = SmoothApproach(m_agcPeak, agcTarget, dt, 0.20, 3.5);
        }
        else
        {
            m_agcPeak = SmoothApproach(m_agcPeak, 0.25f, dt, 0.5, 4.0);
        }
        const float invAgc = 1.0f / std::max(m_agcPeak, 0.02f);

        const float targetBass = gate * CompressMagnitude(bassRaw * invAgc);
        const float targetMid = gate * CompressMagnitude(midRaw * invAgc);
        const float targetTreble = gate * CompressMagnitude(trebleRaw * invAgc);
        const float targetRms = gate * CompressMagnitude((rawRms * 1.6f) * invAgc);

        // Spectral-flux beat / onset detector across 20 - 300 Hz.
        float flux = 0.0f;
        if (m_hasPrevMag)
        {
            for (size_t k = m_bassRange.start; k < m_fluxEndBin; ++k)
            {
                const float diff = m_mag[k] - m_prevMag[k];
                if (diff > 0.0f) flux += diff;
            }
        }
        m_prevMag = m_mag;
        m_hasPrevMag = true;

        const float normFlux = gate * flux * invAgc;
        m_fluxAvg = SmoothApproach(m_fluxAvg, normFlux, dt, 0.75, 0.75);
        m_beatCooldown = std::max(0.0, m_beatCooldown - dt);

        bool beatTriggered = false;
        const float beatThreshold = std::max(0.18f, m_fluxAvg * 1.55f + 0.10f);
        if (m_beatCooldown <= 0.0 && gate > 0.25f && normFlux > beatThreshold && targetBass > 0.14f)
        {
            beatTriggered = true;
            const float excess = (normFlux - beatThreshold) / std::max(beatThreshold, 0.12f);
            const float punch = std::clamp(0.60f + 0.40f * excess, 0.60f, 1.0f);
            m_beatEnvelope = std::max(m_beatEnvelope, punch);
            m_beatCooldown = 0.14; // 140 ms refractory de-bounce (~428 BPM max)
        }
        else
        {
            m_beatEnvelope *= static_cast<float>(std::exp(-dt / 0.16));
            if (m_beatEnvelope < 1e-4f) m_beatEnvelope = 0.0f;
        }

        // Frame-rate-independent smoothing scaled by user smoothing [0.0, 0.92].
        const double tauAttack = 0.012 + 0.055 * static_cast<double>(sm);
        const double tauRelease = 0.055 + 0.340 * static_cast<double>(sm);

        m_smoothBass = SmoothApproach(m_smoothBass, targetBass, dt, tauAttack, tauRelease);
        m_smoothMid = SmoothApproach(m_smoothMid, targetMid, dt, tauAttack, tauRelease);
        m_smoothTreble = SmoothApproach(m_smoothTreble, targetTreble, dt, tauAttack, tauRelease);
        m_smoothRms = SmoothApproach(m_smoothRms, targetRms, dt, tauAttack, tauRelease);

        if (m_smoothBass < 1e-4f) m_smoothBass = 0.0f;
        if (m_smoothMid < 1e-4f) m_smoothMid = 0.0f;
        if (m_smoothTreble < 1e-4f) m_smoothTreble = 0.0f;
        if (m_smoothRms < 1e-4f) m_smoothRms = 0.0f;

        AudioFrameMetrics out{};
        out.bass = std::clamp(m_smoothBass, 0.0f, 1.0f);
        out.mid = std::clamp(m_smoothMid, 0.0f, 1.0f);
        out.treble = std::clamp(m_smoothTreble, 0.0f, 1.0f);
        out.rms = std::clamp(m_smoothRms, 0.0f, 1.0f);
        out.beat = std::clamp(m_beatEnvelope, 0.0f, 1.0f);
        out.beatTriggered = beatTriggered;
        out.silent = isSilent && out.rms < 0.01f && out.beat < 0.01f;

        const float peakFall = static_cast<float>(dt * 0.65);
        for (size_t i = 0; i < AudioFrameMetrics::kSpectrumBars; ++i)
        {
            const float barRaw = computeBandEnergy(m_barRanges[i]);
            const float targetBar = gate * CompressMagnitude(barRaw * invAgc * 1.15f);
            m_smoothBars[i] = SmoothApproach(m_smoothBars[i], targetBar, dt, tauAttack * 0.85, tauRelease * 0.90);
            if (m_smoothBars[i] < 1e-4f) m_smoothBars[i] = 0.0f;

            if (m_smoothBars[i] >= m_peakHold[i])
            {
                m_peakHold[i] = m_smoothBars[i];
            }
            else
            {
                m_peakHold[i] = std::max(0.0f, m_peakHold[i] - peakFall);
            }

            out.spectrum[i] = std::clamp(m_smoothBars[i], 0.0f, 1.0f);
            out.peakHold[i] = std::clamp(m_peakHold[i], 0.0f, 1.0f);
        }

        return out;
    }

    void AudioModulationEvaluator::Reset() noexcept
    {
        m_phaseAccum = 0.0;
        m_azimuthAccum = 0.0;
        m_juliaAngle = 0.0;
        m_juliaRadiusSmooth = 0.0;
        m_state = {};
    }

    AudioModulationState AudioModulationEvaluator::Step(
        const AudioFrameMetrics& metrics,
        const AudioReactivitySettings& rawSettings,
        double dtSeconds) noexcept
    {
        AudioReactivitySettings s = rawSettings;
        s.Sanitize();
        const double dt = std::isfinite(dtSeconds) ? std::clamp(dtSeconds, 0.0, 0.25) : 0.0;

        const float bass = std::isfinite(metrics.bass) ? std::clamp(metrics.bass, 0.0f, 1.0f) : 0.0f;
        const float mid = std::isfinite(metrics.mid) ? std::clamp(metrics.mid, 0.0f, 1.0f) : 0.0f;
        const float treble = std::isfinite(metrics.treble) ? std::clamp(metrics.treble, 0.0f, 1.0f) : 0.0f;
        const float rms = std::isfinite(metrics.rms) ? std::clamp(metrics.rms, 0.0f, 1.0f) : 0.0f;
        const float beat = std::isfinite(metrics.beat) ? std::clamp(metrics.beat, 0.0f, 1.0f) : 0.0f;

        const double sens = static_cast<double>(s.sensitivity);

        // 1. Palette phase flow (integrated continuously + beat kick velocity)
        const double phaseRate = sens * static_cast<double>(s.phaseAmount) *
            (0.08 * rms + 0.45 * bass + 0.90 * beat);
        m_phaseAccum += phaseRate * dt;
        m_phaseAccum -= std::floor(m_phaseAccum);
        if (m_phaseAccum >= 1.0 || m_phaseAccum < 0.0) m_phaseAccum = 0.0;
        m_state.phaseDelta = static_cast<float>(m_phaseAccum);

        // 2. Color frequency breathing around base frequency
        const float freqMod = 1.0f + s.sensitivity * s.frequencyAmount * (0.28f * bass + 0.22f * beat);
        m_state.frequencyScale = std::clamp(freqMod, 0.25f, 2.5f);

        // 3. 3D directional lighting relief strength & azimuth sweep
        const float lightMod = 1.0f + s.sensitivity * s.lightingStrengthAmount * (0.55f * bass + 0.45f * beat);
        m_state.lightStrengthScale = std::clamp(lightMod, 0.25f, 2.5f);

        const double azRateDeg = sens * static_cast<double>(s.lightingAzimuthAmount) *
            (45.0 * mid + 75.0 * treble);
        m_azimuthAccum = std::fmod(m_azimuthAccum + azRateDeg * dt, 360.0);
        if (m_azimuthAccum < 0.0) m_azimuthAccum += 360.0;
        m_state.lightAzimuthDeltaDeg = static_cast<float>(m_azimuthAccum);

        // 4. Zoom speed surge multiplier (centered near 1.0x so average pace stays musical)
        const double zoomDrive = sens * static_cast<double>(s.zoomSurgeAmount) *
            (0.70 * bass + 0.90 * beat - 0.18);
        m_state.zoomSpeedMultiplier = std::clamp(1.0 + zoomDrive, 0.35, 2.75);

        // 5. Bounded Julia parameter c orbital perturbation + Julia tour boost
        const double targetRadius = std::min(0.06, sens * static_cast<double>(s.juliaAmount) *
            (0.015 * bass + 0.010 * mid + 0.018 * beat));
        const double juliaAlpha = (dt > 0.0) ? (1.0 - std::exp(-dt / 0.10)) : 1.0;
        m_juliaRadiusSmooth += (targetRadius - m_juliaRadiusSmooth) * std::clamp(juliaAlpha, 0.0, 1.0);
        const double angularSpeed = (0.8 + 3.2 * mid + 2.4 * treble) * (0.35 + 0.65 * static_cast<double>(s.juliaAmount));
        m_juliaAngle = std::fmod(m_juliaAngle + angularSpeed * dt, 2.0 * std::numbers::pi_v<double>);
        m_state.juliaOffsetX = m_juliaRadiusSmooth * std::cos(m_juliaAngle);
        m_state.juliaOffsetY = m_juliaRadiusSmooth * std::sin(m_juliaAngle * 1.5);
        m_state.juliaTourSpeedMultiplier = std::clamp(
            1.0 + sens * static_cast<double>(s.juliaAmount) * (0.65 * bass + 0.85 * beat),
            0.5, 3.0);

        return m_state;
    }

    void RenderSpectrumBarsBgra(
        const AudioFrameMetrics& metrics,
        const ColorTheme& theme,
        float phaseOffset,
        bool invertPalette,
        uint32_t* destBgra,
        int width,
        int height,
        bool darkBackdrop) noexcept
    {
        if (!destBgra || width <= 0 || height <= 0) return;

        const size_t total = static_cast<size_t>(width) * static_cast<size_t>(height);
        std::fill_n(destBgra, total, 0u);

        const auto& lut = theme.Lut();
        if (lut.empty()) return;

        const float safePhase = std::isfinite(phaseOffset) ? (phaseOffset - std::floor(phaseOffset)) : 0.0f;
        const float beat = std::isfinite(metrics.beat) ? std::clamp(metrics.beat, 0.0f, 1.0f) : 0.0f;

        auto samplePaletteRgb = [&](float u, uint8_t& r, uint8_t& g, uint8_t& b) noexcept
        {
            float p = u + safePhase;
            p -= std::floor(p);
            if (invertPalette) p = 1.0f - p;
            const size_t idx = std::min(lut.size() - 1, static_cast<size_t>(std::clamp(p, 0.0f, 0.9999f) * static_cast<float>(lut.size())));
            const uint32_t c = lut[idx];
            r = static_cast<uint8_t>((c >> 16) & 255u);
            g = static_cast<uint8_t>((c >> 8) & 255u);
            b = static_cast<uint8_t>(c & 255u);
        };

        // Subtle baseline floor + beat glow along bottom 3 pixels.
        const int baselineH = std::min(height, 3);
        const uint8_t glowA = static_cast<uint8_t>(std::clamp(32.0f + beat * 95.0f, 0.0f, 140.0f));
        for (int y = height - baselineH; y < height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                uint8_t r = 0, g = 0, b = 0;
                samplePaletteRgb(static_cast<float>(x) / static_cast<float>(std::max(1, width)), r, g, b);
                destBgra[static_cast<size_t>(y) * width + x] = PackPremulBgra(r, g, b, glowA);
            }
        }

        constexpr int kBars = static_cast<int>(AudioFrameMetrics::kSpectrumBars);
        const int padX = std::min(4, width / 16);
        const int usableW = std::max(1, width - 2 * padX);
        const int topMargin = std::min(4, height / 10);
        const int bottomMargin = std::min(3, height / 12);
        const int usableH = std::max(1, height - topMargin - bottomMargin);

        for (int i = 0; i < kBars; ++i)
        {
            const int x0 = padX + (i * usableW) / kBars;
            const int x1Raw = padX + ((i + 1) * usableW) / kBars;
            const int gap = (x1Raw - x0 >= 4) ? 2 : ((x1Raw - x0 >= 2) ? 1 : 0);
            const int x1 = std::max(x0 + 1, x1Raw - gap);

            const float val = std::isfinite(metrics.spectrum[static_cast<size_t>(i)])
                ? std::clamp(metrics.spectrum[static_cast<size_t>(i)], 0.0f, 1.0f)
                : 0.0f;
            const float peak = std::isfinite(metrics.peakHold[static_cast<size_t>(i)])
                ? std::clamp(metrics.peakHold[static_cast<size_t>(i)], val, 1.0f)
                : val;

            const float barPos = static_cast<float>(i) / static_cast<float>(kBars - 1);
            const int barPx = static_cast<int>(std::lround(val * static_cast<float>(usableH)));
            const int yBottom = height - bottomMargin;
            const int yTop = std::max(topMargin, yBottom - barPx);

            // Subtle inactive slot track for visual structure
            const uint8_t trackTone = darkBackdrop ? 255u : 20u;
            const uint8_t trackA = darkBackdrop ? 22u : 20u;
            for (int y = topMargin; y < yTop; ++y)
            {
                for (int x = x0; x < x1; ++x)
                {
                    destBgra[static_cast<size_t>(y) * width + x] =
                        AlphaBlendOverPremul(destBgra[static_cast<size_t>(y) * width + x], trackTone, trackTone, trackTone, trackA);
                }
            }

            // Lit bar body shaded vertically along the active palette + subtle beat boost
            for (int y = yTop; y < yBottom; ++y)
            {
                const float hFrac = static_cast<float>(yBottom - y) / static_cast<float>(usableH);
                uint8_t r = 0, g = 0, b = 0;
                samplePaletteRgb(barPos * 0.75f + hFrac * 0.25f, r, g, b);
                const float lift = 0.85f + 0.15f * hFrac + 0.20f * beat;
                const uint8_t rr = static_cast<uint8_t>(std::min(255.0f, r * lift + beat * 28.0f));
                const uint8_t gg = static_cast<uint8_t>(std::min(255.0f, g * lift + beat * 28.0f));
                const uint8_t bb = static_cast<uint8_t>(std::min(255.0f, b * lift + beat * 28.0f));
                const uint32_t col = PackPremulBgra(rr, gg, bb, 240u);
                for (int x = x0; x < x1; ++x)
                {
                    destBgra[static_cast<size_t>(y) * width + x] = col;
                }
            }

            // Crisp 2px peak-hold cap
            if (peak > 0.02f)
            {
                const int capY = std::clamp(
                    yBottom - static_cast<int>(std::lround(peak * static_cast<float>(usableH))) - 1,
                    topMargin,
                    yBottom - 1);
                const uint8_t capR = darkBackdrop ? 245u : 30u;
                const uint8_t capG = darkBackdrop ? 248u : 30u;
                const uint8_t capB = darkBackdrop ? 255u : 40u;
                const uint32_t capCol = PackPremulBgra(capR, capG, capB, 235u);
                for (int dy = 0; dy < 2 && capY + dy < yBottom; ++dy)
                {
                    for (int x = x0; x < x1; ++x)
                    {
                        destBgra[static_cast<size_t>(capY + dy) * width + x] = capCol;
                    }
                }
            }
        }
    }
}
