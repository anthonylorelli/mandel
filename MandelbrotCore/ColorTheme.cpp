#include "ColorTheme.h"
#include "PaletteSettings.h"
#include <cmath>
#include <algorithm>
#include <limits>
#include <numbers>

namespace Mandelbrot
{
    namespace
    {
        float SanitizeStopPosition(float position) noexcept
        {
            return std::isnan(position) ? 0.0f : std::clamp(position, 0.0f, 1.0f);
        }

        float HeightFromIterInDomain(float value, bool isNewton, bool wantInterior) noexcept
        {
            if (wantInterior)
            {
                if (isNewton || !IsColoredInterior(value)) return -1.0f;
                return DecodeInteriorPotential(value);
            }
            if (!std::isfinite(value) || value < 0.0f) return -1.0f;
            float iter = value;
            if (isNewton)
            {
                iter = DecodeNewtonSteps(value);
            }
            if (!std::isfinite(iter) || iter < 0.0f) return -1.0f;
            const float h = kPhaseLogScale * std::log(1.0f + iter * kPhaseInvKnee);
            return std::isfinite(h) ? h : -1.0f;
        }

        std::vector<GradientStop> ElectricBlueStops()
        {
            return {
                { 0.00f,   0,   7, 100 },
                { 0.16f,  32, 107, 203 },
                { 0.42f, 237, 255, 255 },
                { 0.64f, 255, 170,   0 },
                { 0.85f,   0,   2,   0 },
                { 1.00f,   0,   7, 100 }
            };
        }

        std::vector<GradientStop> InfernoStops()
        {
            return {
                { 0.00f,   0,   0,   4 },
                { 0.20f,  87,  16, 110 },
                { 0.40f, 187,  55,  84 },
                { 0.65f, 249, 142,   9 },
                { 0.85f, 254, 211,  60 },
                { 1.00f, 252, 255, 164 }
            };
        }

        std::vector<GradientStop> PsychedelicStops()
        {
            return {
                { 0.00f, 255,   0,   0 },
                { 0.17f, 255, 255,   0 },
                { 0.33f,   0, 255,   0 },
                { 0.50f,   0, 255, 255 },
                { 0.67f,   0,   0, 255 },
                { 0.83f, 255,   0, 255 },
                { 1.00f, 255,   0,   0 }
            };
        }

        std::vector<GradientStop> CyberpunkStops()
        {
            return {
                { 0.00f,  13,   2,  33 },
                { 0.25f, 114,   9, 183 },
                { 0.50f, 247,  37, 133 },
                { 0.75f,  76, 201, 240 },
                { 0.90f, 254, 228,  64 },
                { 1.00f,  13,   2,  33 }
            };
        }

        std::vector<GradientStop> ViridisStops()
        {
            return {
                { 0.00f,  68,   1,  84 },
                { 0.25f,  59,  82, 139 },
                { 0.50f,  33, 145, 140 },
                { 0.75f,  94, 201,  98 },
                { 1.00f, 253, 231,  37 }
            };
        }

        std::vector<GradientStop> TwilightOceanStops()
        {
            return {
                { 0.00f,   2,  12,  27 },
                { 0.25f,  10,  58,  86 },
                { 0.50f,  24, 154, 180 },
                { 0.75f, 117, 230, 218 },
                { 1.00f, 212, 241, 244 }
            };
        }

        std::vector<GradientStop> SunsetGlowStops()
        {
            return {
                { 0.00f,  36,   0,  70 },
                { 0.30f, 123,  44, 191 },
                { 0.60f, 255, 112,  67 },
                { 0.85f, 255, 202,  40 },
                { 1.00f, 255, 248, 225 }
            };
        }

        std::vector<GradientStop> MonochromeStops()
        {
            return {
                { 0.00f,   0,   0,   0 },
                { 0.50f, 240, 240, 240 },
                { 1.00f,   0,   0,   0 }
            };
        }

        std::vector<GradientStop> CustomDefaultStops()
        {
            return {
                { 0.00f,   0,   7, 100 },
                { 0.50f, 237, 255, 255 },
                { 1.00f,   0,   7, 100 }
            };
        }

        constexpr const char* const kElectricBlueAliases[] = { "electricblue", "blue" };
        constexpr const char* const kInfernoAliases[] = { "inferno", "infernofire", "fire" };
        constexpr const char* const kPsychedelicAliases[] = { "psychedelic", "psychedelicrainbow", "rainbow" };
        constexpr const char* const kCyberpunkAliases[] = { "cyberpunk", "cyberpunkneon", "neon" };
        constexpr const char* const kViridisAliases[] = { "viridis" };
        constexpr const char* const kTwilightOceanAliases[] = { "twilightocean", "twilight", "ocean" };
        constexpr const char* const kSunsetGlowAliases[] = { "sunsetglow", "sunset" };
        constexpr const char* const kMonochromeAliases[] = { "monochrome", "mono", "grayscale", "greyscale" };
        constexpr const char* const kCustomAliases[] = { "custom", "custompalette" };
    }

    const std::array<PresetThemeDescriptor, 9>& GetAllPresetThemeDescriptors() noexcept
    {
        static const std::array<PresetThemeDescriptor, 9> descriptors{{
            { PresetTheme::ElectricBlue,  L"Electric Blue",       kElectricBlueAliases,  &ElectricBlueStops  },
            { PresetTheme::Inferno,       L"Inferno Fire",        kInfernoAliases,       &InfernoStops       },
            { PresetTheme::Psychedelic,   L"Psychedelic Rainbow", kPsychedelicAliases,   &PsychedelicStops   },
            { PresetTheme::Cyberpunk,     L"Cyberpunk Neon",      kCyberpunkAliases,     &CyberpunkStops     },
            { PresetTheme::Viridis,       L"Viridis",             kViridisAliases,       &ViridisStops       },
            { PresetTheme::TwilightOcean, L"Twilight Ocean",      kTwilightOceanAliases, &TwilightOceanStops },
            { PresetTheme::SunsetGlow,    L"Sunset Glow",         kSunsetGlowAliases,    &SunsetGlowStops    },
            { PresetTheme::Monochrome,    L"Monochrome",          kMonochromeAliases,    &MonochromeStops    },
            { PresetTheme::Custom,        L"Custom Palette",      kCustomAliases,        &CustomDefaultStops }
        }};
        return descriptors;
    }

    const PresetThemeDescriptor& GetPresetThemeDescriptor(PresetTheme theme) noexcept
    {
        const auto& descriptors = GetAllPresetThemeDescriptors();
        for (const auto& desc : descriptors)
        {
            if (desc.preset == theme) return desc;
        }
        return descriptors.back(); // Custom fallback
    }

    const std::vector<PresetTheme>& GetAllPresets()
    {
        static const std::vector<PresetTheme> presets = []()
        {
            std::vector<PresetTheme> result;
            const auto& descriptors = GetAllPresetThemeDescriptors();
            result.reserve(descriptors.size());
            for (const auto& desc : descriptors)
            {
                if (desc.preset != PresetTheme::Custom)
                {
                    result.push_back(desc.preset);
                }
            }
            return result;
        }();
        return presets;
    }

    std::wstring GetPresetName(PresetTheme theme)
    {
        for (const auto& desc : GetAllPresetThemeDescriptors())
        {
            if (desc.preset == theme) return desc.displayName;
        }
        return L"Unknown";
    }

    std::vector<GradientStop> GetPresetStops(PresetTheme theme)
    {
        return GetPresetThemeDescriptor(theme).stopsFn();
    }

    const std::array<GradientInterpolation, 3>& GetAllGradientInterpolations() noexcept
    {
        static constexpr std::array<GradientInterpolation, 3> modes{
            GradientInterpolation::Srgb,
            GradientInterpolation::OkLab,
            GradientInterpolation::OkLch
        };
        return modes;
    }

    std::wstring GetGradientInterpolationName(GradientInterpolation mode)
    {
        switch (mode)
        {
        case GradientInterpolation::OkLab: return L"OKLab (Perceptual)";
        case GradientInterpolation::OkLch: return L"OKLCh (Vivid Hue)";
        case GradientInterpolation::Srgb:
        default: return L"sRGB (Classic)";
        }
    }

    const char* GetGradientInterpolationToken(GradientInterpolation mode) noexcept
    {
        switch (mode)
        {
        case GradientInterpolation::OkLab: return "oklab";
        case GradientInterpolation::OkLch: return "oklch";
        case GradientInterpolation::Srgb:
        default: return "srgb";
        }
    }

    namespace detail
    {
        namespace
        {
            inline void OkLabToLinearSrgbUnclamped(
                float L, float a, float b,
                float& outR, float& outG, float& outB) noexcept
            {
                const float l_ = L + 0.3963377774f * a + 0.2158037573f * b;
                const float m_ = L - 0.1055613458f * a - 0.0638541728f * b;
                const float s_ = L - 0.0894841775f * a - 1.2914855480f * b;

                const float l = l_ * l_ * l_;
                const float m = m_ * m_ * m_;
                const float s = s_ * s_ * s_;

                outR = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
                outG = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
                outB = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
            }

            inline bool IsInLinearSrgbGamut(float r, float g, float b) noexcept
            {
                constexpr float kEps = 1e-5f;
                return r >= -kEps && r <= 1.0f + kEps &&
                       g >= -kEps && g <= 1.0f + kEps &&
                       b >= -kEps && b <= 1.0f + kEps;
            }
        }

        OkLabColor SrgbToOkLab(uint8_t r, uint8_t g, uint8_t b) noexcept
        {
            const auto& tables = LinearSrgbTables::Instance();
            const float lr = tables.decode[r];
            const float lg = tables.decode[g];
            const float lb = tables.decode[b];

            const float l = 0.4122214708f * lr + 0.5363325363f * lg + 0.0514459929f * lb;
            const float m = 0.2119034982f * lr + 0.6806995451f * lg + 0.1073969566f * lb;
            const float s = 0.0883024619f * lr + 0.2817188376f * lg + 0.6299787005f * lb;

            const float l_ = std::cbrt(std::max(0.0f, l));
            const float m_ = std::cbrt(std::max(0.0f, m));
            const float s_ = std::cbrt(std::max(0.0f, s));

            return OkLabColor{
                0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_,
                1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_,
                0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_
            };
        }

        void OkLabToSrgb(float L, float a, float b, uint8_t& outR, uint8_t& outG, uint8_t& outB) noexcept
        {
            const float safeL = std::isfinite(L) ? std::clamp(L, 0.0f, 1.0f) : 0.0f;
            const float safeA = std::isfinite(a) ? a : 0.0f;
            const float safeB = std::isfinite(b) ? b : 0.0f;

            float lr = 0.0f, lg = 0.0f, lb = 0.0f;
            OkLabToLinearSrgbUnclamped(safeL, safeA, safeB, lr, lg, lb);

            // Lightness- and hue-preserving chroma gamut clamping when OKLab/OKLCh steps outside sRGB.
            if (!IsInLinearSrgbGamut(lr, lg, lb))
            {
                float lo = 0.0f;
                float hi = 1.0f;
                for (int iter = 0; iter < 12; ++iter)
                {
                    const float mid = 0.5f * (lo + hi);
                    float tr = 0.0f, tg = 0.0f, tb = 0.0f;
                    OkLabToLinearSrgbUnclamped(safeL, safeA * mid, safeB * mid, tr, tg, tb);
                    if (IsInLinearSrgbGamut(tr, tg, tb))
                    {
                        lo = mid;
                    }
                    else
                    {
                        hi = mid;
                    }
                }
                OkLabToLinearSrgbUnclamped(safeL, safeA * lo, safeB * lo, lr, lg, lb);
            }

            const auto& tables = LinearSrgbTables::Instance();
            auto encodeChan = [&tables](float linear) noexcept -> uint8_t
            {
                const size_t idx = static_cast<size_t>(std::clamp(linear * 4096.0f + 0.5f, 0.0f, 4096.0f));
                return tables.encode[idx];
            };
            outR = encodeChan(lr);
            outG = encodeChan(lg);
            outB = encodeChan(lb);
        }

        void OkLchToSrgb(float L, float C, float hRad, uint8_t& outR, uint8_t& outG, uint8_t& outB) noexcept
        {
            const float safeC = (std::isfinite(C) && C > 0.0f) ? C : 0.0f;
            const float safeH = std::isfinite(hRad) ? hRad : 0.0f;
            OkLabToSrgb(L, safeC * std::cos(safeH), safeC * std::sin(safeH), outR, outG, outB);
        }
    }

    ColorTheme::ColorTheme()
        : ColorTheme(PresetTheme::ElectricBlue)
    {
    }

    ColorTheme::ColorTheme(PresetTheme preset)
    {
        SetPreset(preset);
    }

    void ColorTheme::SetPreset(PresetTheme preset)
    {
        m_currentPreset = preset;
        m_stops = GetPresetStops(preset);
        RebuildLut();
    }

    void ColorTheme::SetInterpolation(GradientInterpolation mode)
    {
        if (mode != GradientInterpolation::Srgb &&
            mode != GradientInterpolation::OkLab &&
            mode != GradientInterpolation::OkLch)
        {
            mode = GradientInterpolation::Srgb;
        }
        if (m_interpolation != mode)
        {
            m_interpolation = mode;
            RebuildLut();
        }
    }

    void ColorTheme::SetStops(const std::vector<GradientStop>& stops)
    {
        m_stops.clear();
        if (stops.size() <= kMaxGradientStops)
        {
            m_stops = stops;
        }
        else
        {
            // Evenly subsample oversized stop arrays while preserving endpoints.
            m_stops.reserve(kMaxGradientStops);
            for (size_t i = 0; i < kMaxGradientStops; ++i)
            {
                const size_t srcIdx = (i * (stops.size() - 1)) / (kMaxGradientStops - 1);
                m_stops.push_back(stops[srcIdx]);
            }
        }
        for (auto& stop : m_stops)
        {
            stop.position = SanitizeStopPosition(stop.position);
        }
        m_currentPreset = PresetTheme::Custom;
        RebuildLut();
    }

    void ColorTheme::AddStop(float position, uint8_t r, uint8_t g, uint8_t b)
    {
        if (m_stops.size() >= kMaxGradientStops) return;
        m_stops.push_back({ SanitizeStopPosition(position), r, g, b });
        m_currentPreset = PresetTheme::Custom;
        RebuildLut();
    }

    void ColorTheme::RemoveStop(size_t index)
    {
        if (m_stops.size() > 2 && index < m_stops.size())
        {
            m_stops.erase(m_stops.begin() + index);
            m_currentPreset = PresetTheme::Custom;
            RebuildLut();
        }
    }

    void ColorTheme::UpdateStop(size_t index, float position, uint8_t r, uint8_t g, uint8_t b)
    {
        if (index < m_stops.size())
        {
            m_stops[index] = { SanitizeStopPosition(position), r, g, b };
            m_currentPreset = PresetTheme::Custom;
            RebuildLut();
        }
    }

    void ColorTheme::RebuildLut()
    {
        m_lut.resize(LUT_SIZE);

        if (m_stops.empty())
        {
            std::fill(m_lut.begin(), m_lut.end(), 0xFF000000);
            m_avgR = 0;
            m_avgG = 0;
            m_avgB = 0;
            return;
        }

        // Sort a temporary copy of stops by position
        auto sortedStops = m_stops;
        std::sort(sortedStops.begin(), sortedStops.end(), [](const GradientStop& a, const GradientStop& b) {
            return a.position < b.position;
        });

        // Ensure 0.0 and 1.0 bounds
        if (sortedStops.front().position > 0.0f)
        {
            auto first = sortedStops.front();
            first.position = 0.0f;
            sortedStops.insert(sortedStops.begin(), first);
        }
        if (sortedStops.back().position < 1.0f)
        {
            auto last = sortedStops.back();
            last.position = 1.0f;
            sortedStops.push_back(last);
        }

        const size_t numStops = sortedStops.size();
        std::vector<detail::OkLabColor> labStops;
        if (m_interpolation != GradientInterpolation::Srgb)
        {
            labStops.reserve(numStops);
            for (const auto& s : sortedStops)
            {
                labStops.push_back(detail::SrgbToOkLab(s.r, s.g, s.b));
            }
        }

        uint64_t sumR = 0;
        uint64_t sumG = 0;
        uint64_t sumB = 0;

        for (size_t i = 0; i < LUT_SIZE; ++i)
        {
            const float t = static_cast<float>(i) / static_cast<float>(LUT_SIZE - 1);

            // Find segment [s, s+1] containing t
            size_t seg = 0;
            while (seg + 1 < numStops && sortedStops[seg + 1].position < t)
            {
                seg++;
            }

            if (seg + 1 >= numStops)
            {
                const auto& s = sortedStops.back();
                sumR += s.r;
                sumG += s.g;
                sumB += s.b;
                m_lut[i] = 0xFF000000 | (static_cast<uint32_t>(s.r) << 16) | (static_cast<uint32_t>(s.g) << 8) | static_cast<uint32_t>(s.b);
                continue;
            }

            const auto& s0 = sortedStops[seg];
            const auto& s1 = sortedStops[seg + 1];
            const float span = s1.position - s0.position;
            const float factor = (span > 0.00001f) ? std::clamp((t - s0.position) / span, 0.0f, 1.0f) : 0.0f;

            // Smooth cosine interpolation to prevent harsh linear color bends
            const float mu = (1.0f - std::cos(factor * std::numbers::pi_v<float>)) * 0.5f;

            uint8_t r = 0, g = 0, b = 0;
            if (m_interpolation == GradientInterpolation::Srgb)
            {
                r = static_cast<uint8_t>(std::clamp(s0.r * (1.0f - mu) + s1.r * mu, 0.0f, 255.0f));
                g = static_cast<uint8_t>(std::clamp(s0.g * (1.0f - mu) + s1.g * mu, 0.0f, 255.0f));
                b = static_cast<uint8_t>(std::clamp(s0.b * (1.0f - mu) + s1.b * mu, 0.0f, 255.0f));
            }
            else if (factor <= 0.0f || (s0.r == s1.r && s0.g == s1.g && s0.b == s1.b))
            {
                r = s0.r;
                g = s0.g;
                b = s0.b;
            }
            else if (factor >= 1.0f)
            {
                r = s1.r;
                g = s1.g;
                b = s1.b;
            }
            else if (m_interpolation == GradientInterpolation::OkLab)
            {
                const auto& c0 = labStops[seg];
                const auto& c1 = labStops[seg + 1];
                const float L = c0.L * (1.0f - mu) + c1.L * mu;
                const float a = c0.a * (1.0f - mu) + c1.a * mu;
                const float bb = c0.b * (1.0f - mu) + c1.b * mu;
                detail::OkLabToSrgb(L, a, bb, r, g, b);
            }
            else // GradientInterpolation::OkLch
            {
                const auto& c0 = labStops[seg];
                const auto& c1 = labStops[seg + 1];
                const float L = c0.L * (1.0f - mu) + c1.L * mu;
                const float chroma0 = std::hypot(c0.a, c0.b);
                const float chroma1 = std::hypot(c1.a, c1.b);
                constexpr float kAchromaticEps = 1e-4f;
                if (chroma0 < kAchromaticEps && chroma1 < kAchromaticEps)
                {
                    detail::OkLabToSrgb(L, 0.0f, 0.0f, r, g, b);
                }
                else if (chroma0 < kAchromaticEps)
                {
                    const float h = std::atan2(c1.b, c1.a);
                    detail::OkLchToSrgb(L, chroma1 * mu, h, r, g, b);
                }
                else if (chroma1 < kAchromaticEps)
                {
                    const float h = std::atan2(c0.b, c0.a);
                    detail::OkLchToSrgb(L, chroma0 * (1.0f - mu), h, r, g, b);
                }
                else
                {
                    const float h0 = std::atan2(c0.b, c0.a);
                    const float h1 = std::atan2(c1.b, c1.a);
                    float dh = h1 - h0;
                    const float pi = std::numbers::pi_v<float>;
                    if (dh > pi) dh -= 2.0f * pi;
                    else if (dh < -pi) dh += 2.0f * pi;
                    const float h = h0 + dh * mu;
                    const float C = chroma0 * (1.0f - mu) + chroma1 * mu;
                    detail::OkLchToSrgb(L, C, h, r, g, b);
                }
            }

            sumR += r;
            sumG += g;
            sumB += b;

            // BGRA layout in little-endian uint32_t
            m_lut[i] = 0xFF000000 | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
        }

        m_avgR = static_cast<uint8_t>(sumR / LUT_SIZE);
        m_avgG = static_cast<uint8_t>(sumG / LUT_SIZE);
        m_avgB = static_cast<uint8_t>(sumB / LUT_SIZE);
    }

    void ColorTheme::GeneratePreview(uint32_t* pDestPixels, size_t width) const
    {
        if (!pDestPixels || width == 0 || m_lut.empty()) return;

        for (size_t x = 0; x < width; ++x)
        {
            const float t = (width > 1) ? static_cast<float>(x) / static_cast<float>(width - 1) : 0.0f;
            const size_t lutIdx = static_cast<size_t>(t * static_cast<float>(LUT_SIZE - 1));
            pDestPixels[x] = m_lut[std::min(lutIdx, LUT_SIZE - 1)];
        }
    }

    float ColorTheme::MapIterationToPhase(float iter, float frequency) noexcept
    {
        if (!std::isfinite(iter) || iter <= 0.0f || !std::isfinite(frequency)) return 0.0f;
        // Logarithmic iteration compression: equal multiplicative steps in iteration count
        // produce equal palette phase intervals across all iteration depths (10 to 50,000+),
        // preventing high-iteration areas from bunching up into dense visual noise.
        const float phase = kPhaseLogScale * std::log(1.0f + iter * kPhaseInvKnee) * frequency;
        return std::isfinite(phase) ? phase : 0.0f;
    }

    HistogramCdf ColorTheme::BuildHistogramCdf(
        const std::vector<float>& iterationBuffer,
        size_t count,
        FractalType fractalType)
    {
        HistogramCdf result{};
        const size_t n = std::min(count, iterationBuffer.size());
        if (n < 16) return result;

        const float* data = iterationBuffer.data();
        const bool isNewton = GetFractalDescriptor(fractalType).isNewtonBasin;

        auto extractRaw = [isNewton](float value) noexcept -> float
        {
            if (isNewton)
            {
                const float iter = DecodeNewtonSteps(value);
                if (!std::isfinite(iter) || iter < 0.0f) return -1.0f;
                return 12.0f * std::log(1.0f + iter * (1.0f / 12.0f));
            }
            return MapIterationToPhase(value, 1.0f);
        };

        float minVal = std::numeric_limits<float>::infinity();
        float maxVal = -std::numeric_limits<float>::infinity();
        uint64_t escapedCount = 0;

        for (size_t i = 0; i < n; ++i)
        {
            const float v = data[i];
            if (v < 0.0f || !std::isfinite(v)) continue;
            const float raw = extractRaw(v);
            if (!std::isfinite(raw) || raw < 0.0f) continue;
            if (raw < minVal) minVal = raw;
            if (raw > maxVal) maxVal = raw;
            ++escapedCount;
        }

        const float span = maxVal - minVal;
        if (escapedCount < 16 || !std::isfinite(span) || !(span > 1e-5f))
        {
            return result;
        }

        const float invSpan = 1.0f / span;
        std::array<uint32_t, HistogramCdf::kBins> counts{};
        for (size_t i = 0; i < n; ++i)
        {
            const float v = data[i];
            if (v < 0.0f || !std::isfinite(v)) continue;
            const float raw = extractRaw(v);
            if (!std::isfinite(raw) || raw < 0.0f) continue;
            const float norm = std::clamp((raw - minVal) * invSpan, 0.0f, 1.0f);
            const size_t bin = std::min<size_t>(
                HistogramCdf::kBins - 1,
                static_cast<size_t>(norm * static_cast<float>(HistogramCdf::kBins)));
            ++counts[bin];
        }

        // Smooth sparse-tail bin counts slightly and apply sublinear power compression so
        // large low-iteration background regions cannot monopolize the palette at the expense
        // of fine high-iteration fractal filaments.
        std::array<double, HistogramCdf::kBins> weights{};
        double totalWeight = 0.0;
        for (size_t i = 0; i < HistogramCdf::kBins; ++i)
        {
            const double cPrev = static_cast<double>(counts[i > 0 ? i - 1 : 0]);
            const double cCurr = static_cast<double>(counts[i]);
            const double cNext = static_cast<double>(counts[i + 1 < HistogramCdf::kBins ? i + 1 : HistogramCdf::kBins - 1]);
            const double smoothed = 0.25 * cPrev + 0.50 * cCurr + 0.25 * cNext;
            if (smoothed > 0.0)
            {
                weights[i] = std::pow(smoothed, HistogramCdf::kPowerExponent);
                totalWeight += weights[i];
            }
        }
        if (!(totalWeight > 0.0) || !std::isfinite(totalWeight))
        {
            return result;
        }

        result.minVal = minVal;
        result.invSpan = invSpan;
        result.cdf[0] = 0.0f;
        double running = 0.0;
        const double invTotal = 1.0 / totalWeight;
        for (size_t i = 0; i < HistogramCdf::kBins; ++i)
        {
            running += weights[i];
            result.cdf[i + 1] = std::clamp(static_cast<float>(running * invTotal), result.cdf[i], 1.0f);
        }
        result.cdf[HistogramCdf::kBins] = 1.0f;
        result.valid = true;
        return result;
    }

    uint32_t ColorTheme::ColorIteration(float value, float frequency, float phaseOffset, bool invert,
        uint32_t interiorColor, FractalType fractalType, const HistogramCdf* hist) const
    {
        const float safeFreq = std::isfinite(frequency) ? frequency : 1.0f;
        const float safeOffset = std::isfinite(phaseOffset) ? phaseOffset : 0.0f;
        const bool isNewton = GetFractalDescriptor(fractalType).isNewtonBasin;
        if (!isNewton && IsColoredInterior(value))
        {
            const float basePhase = DecodeInteriorPotential(value) * safeFreq;
            return ColorAtPhase(basePhase, safeOffset, invert, 0.0f);
        }
        if (!std::isfinite(value) || value < 0.0f) return interiorColor;
        const float lutMax = static_cast<float>(LUT_SIZE - 1);
        if (isNewton)
        {
            int root = 0;
            float iter = 0.0f;
            DecodeNewtonIteration(value, root, iter);
            if (root < 0 || !std::isfinite(iter) || iter < 0.0f) return interiorColor;
            const float rootBase = static_cast<float>(root % 3) / 3.0f;
            const float compressedIter = 12.0f * std::log(1.0f + iter * (1.0f / 12.0f));
            if (!std::isfinite(compressedIter)) return interiorColor;
            const float rawRing = (hist && hist->valid)
                ? (hist->Lookup(compressedIter) * safeFreq + safeOffset)
                : (compressedIter * 0.06f * safeFreq + safeOffset);
            float ring = std::isfinite(rawRing) ? (rawRing - std::floor(rawRing)) : 0.0f;
            if (!std::isfinite(ring) || ring < 0.0f || ring >= 1.0f) ring = 0.0f;
            float u = rootBase + ring * (1.0f / 3.0f);
            if (!std::isfinite(u) || u < 0.0f) u = 0.0f;
            if (u >= 1.0f) u -= std::floor(u);
            if (invert) u = 1.0f - u;
            u = std::clamp(u, 0.0f, 1.0f);
            const size_t index = std::min<size_t>(LUT_SIZE - 1, static_cast<size_t>(u * lutMax));
            uint32_t color = m_lut[index];
            const float shading = std::clamp(1.0f / (1.0f + 0.025f * compressedIter), 0.35f, 1.0f);
            if (shading < 0.99f)
            {
                const uint32_t a = (color >> 24) & 0xFF;
                const uint32_t r = static_cast<uint32_t>(((color >> 16) & 0xFF) * shading);
                const uint32_t g = static_cast<uint32_t>(((color >> 8) & 0xFF) * shading);
                const uint32_t b = static_cast<uint32_t>((color & 0xFF) * shading);
                color = (a << 24) | (r << 16) | (g << 8) | b;
            }
            return color;
        }

        const float basePhase = (hist && hist->valid)
            ? (hist->Lookup(MapIterationToPhase(value, 1.0f)) * HistogramCdf::kAutoContrastCycles * safeFreq)
            : MapIterationToPhase(value, safeFreq);
        return ColorAtPhase(basePhase, safeOffset, invert, 0.0f);
    }

    uint32_t ColorTheme::ColorAtPhase(float basePhase, float phaseOffset, bool invert, float deltaU) const
    {
        const float lutMax = static_cast<float>(LUT_SIZE - 1);
        const uint32_t* lutData = m_lut.data();
        const float safeBase = std::isfinite(basePhase) ? basePhase : 0.0f;
        const float safeOffset = std::isfinite(phaseOffset) ? phaseOffset : 0.0f;
        const float safeDeltaU = (std::isfinite(deltaU) && deltaU > 0.0f) ? deltaU : 0.0f;
        const float uCenter = safeBase + safeOffset;
        auto sampleLut = [&](float phase) noexcept -> uint32_t
        {
            if (!std::isfinite(phase)) return lutData[0];
            float u = phase - std::floor(phase);
            if (!std::isfinite(u) || u < 0.0f || u >= 1.0f) u = 0.0f;
            if (invert) u = 1.0f - u;
            u = std::clamp(u, 0.0f, 1.0f);
            return lutData[std::min<size_t>(LUT_SIZE - 1, static_cast<size_t>(u * lutMax))];
        };
        if (!std::isfinite(uCenter)) return lutData[0];
        if (safeDeltaU <= 0.04f) return sampleLut(uCenter);
        const float span = std::min(safeDeltaU, 1.0f);
        const uint32_t colors[] = { sampleLut(uCenter - 0.375f * span), sampleLut(uCenter - 0.125f * span),
            sampleLut(uCenter + 0.125f * span), sampleLut(uCenter + 0.375f * span) };
        float r = 0.0f, g = 0.0f, b = 0.0f;
        for (auto color : colors)
        {
            r += static_cast<float>((color >> 16) & 0xFF);
            g += static_cast<float>((color >> 8) & 0xFF);
            b += static_cast<float>(color & 0xFF);
        }
        r *= 0.25f; g *= 0.25f; b *= 0.25f;
        if (safeDeltaU > 0.20f)
        {
            const float damp = std::clamp((safeDeltaU - 0.20f) / 1.0f, 0.0f, 0.72f);
            r = r * (1.0f - damp) + m_avgR * damp;
            g = g * (1.0f - damp) + m_avgG * damp;
            b = b * (1.0f - damp) + m_avgB * damp;
        }
        return 0xFF000000u | (static_cast<uint32_t>(std::clamp(r + 0.5f, 0.0f, 255.0f)) << 16) |
            (static_cast<uint32_t>(std::clamp(g + 0.5f, 0.0f, 255.0f)) << 8) |
            static_cast<uint32_t>(std::clamp(b + 0.5f, 0.0f, 255.0f));
    }

    void ColorTheme::Recolor(
        const std::vector<float>& iterationBuffer,
        uint32_t* pDestPixels,
        size_t count,
        const RecolorStyle& style,
        const RecolorContext& ctx) const
    {
        if (!pDestPixels || iterationBuffer.size() < count || m_lut.empty()) return;

        const float frequency = std::isfinite(style.frequency) ? style.frequency : 1.0f;
        const float phaseOffset = std::isfinite(style.phaseOffset) ? style.phaseOffset : 0.0f;
        const bool invert = style.invert;
        const uint32_t interiorColor = style.interiorColor;
        const DirectionalLightingParams* lighting = style.lighting.IsActive() ? &style.lighting : nullptr;
        const bool histogramEqualize = style.histogramEqualize;
        const FractalType fractalType = ctx.fractalType;
        const int width = ctx.width;
        const std::vector<SubpixelSamples>* subpixelSamples = ctx.subpixelSamples;
        const bool filterPalette = ctx.filterPalette;
        const HistogramCdf* precomputedHist = ctx.precomputedHist;
        const bool isNewton = GetFractalDescriptor(fractalType).isNewtonBasin;

        HistogramCdf localHist{};
        const HistogramCdf* activeHist = nullptr;
        if (histogramEqualize)
        {
            if (precomputedHist)
            {
                activeHist = precomputedHist->valid ? precomputedHist : nullptr;
            }
            else
            {
                localHist = BuildHistogramCdf(iterationBuffer, count, fractalType);
                activeHist = localHist.valid ? &localHist : nullptr;
            }
        }

        auto mapPhase = [activeHist, frequency](float iter) noexcept -> float
        {
            if (activeHist)
            {
                const float p = activeHist->Lookup(MapIterationToPhase(iter, 1.0f)) * HistogramCdf::kAutoContrastCycles * frequency;
                return std::isfinite(p) ? p : 0.0f;
            }
            return MapIterationToPhase(iter, frequency);
        };
        auto mapInteriorPhase = [frequency](float encoded) noexcept -> float
        {
            const float p = DecodeInteriorPotential(encoded) * frequency;
            return std::isfinite(p) ? p : 0.0f;
        };

        const float* iterData = iterationBuffer.data();
        const uint32_t* lutData = m_lut.data();
        const float lutMax = static_cast<float>(LUT_SIZE - 1);
        const intptr_t totalCount = static_cast<intptr_t>(count);
        const intptr_t rowStride = (width > 0)
            ? static_cast<intptr_t>(width)
            : ((totalCount >= 64) ? static_cast<intptr_t>(std::sqrt(static_cast<double>(totalCount))) : 0);

        if (isNewton)
        {
            #pragma omp parallel for schedule(static, 4096)
            for (intptr_t idx = 0; idx < totalCount; ++idx)
            {
                pDestPixels[idx] = ColorIteration(iterData[idx], frequency, phaseOffset, invert,
                    interiorColor, fractalType, activeHist);
            }
        }
        else if (!filterPalette || totalCount < 64)
        {
            #pragma omp parallel for schedule(static, 4096)
            for (intptr_t idx = 0; idx < totalCount; ++idx)
            {
                const float iter = iterData[idx];
                float basePhase = 0.0f;
                if (IsColoredInterior(iter))
                {
                    basePhase = mapInteriorPhase(iter);
                }
                else if (std::isfinite(iter) && iter >= 0.0f)
                {
                    basePhase = mapPhase(iter);
                }
                else
                {
                    pDestPixels[idx] = interiorColor;
                    continue;
                }
                const float phase = basePhase + phaseOffset;
                float u = std::isfinite(phase) ? (phase - std::floor(phase)) : 0.0f;
                if (!std::isfinite(u) || u < 0.0f || u >= 1.0f) u = 0.0f;
                if (invert) u = 1.0f - u;
                u = std::clamp(u, 0.0f, 1.0f);
                pDestPixels[idx] = lutData[std::min<size_t>(LUT_SIZE - 1, static_cast<size_t>(u * lutMax))];
            }
        }
        else
        {
            #pragma omp parallel for schedule(static, 4096)
            for (intptr_t idx = 0; idx < totalCount; ++idx)
            {
                const float iter = iterData[idx];
                const bool coloredInt = IsColoredInterior(iter);
                const bool escaped = std::isfinite(iter) && iter >= 0.0f;
                if (!escaped && !coloredInt)
                {
                    pDestPixels[idx] = interiorColor;
                    continue;
                }

                const float basePhase = coloredInt ? mapInteriorPhase(iter) : mapPhase(iter);

                // Estimate 2D screen-space phase gradient max(|dU/dx|, |dU/dy|) within the same domain.
                float deltaU = 0.0f;
                auto sameDomainPhase = [&](float neighborVal, float& outPhase) noexcept -> bool
                {
                    if (coloredInt)
                    {
                        if (!IsColoredInterior(neighborVal)) return false;
                        outPhase = mapInteriorPhase(neighborVal);
                        return true;
                    }
                    if (!std::isfinite(neighborVal) || neighborVal < 0.0f) return false;
                    outPhase = mapPhase(neighborVal);
                    return true;
                };

                // Horizontal neighbors must stay in the same scanline, including partial final rows.
                const bool hasLeft = idx > 0 && (rowStride <= 0 || idx % rowStride != 0);
                const bool hasRight = idx + 1 < totalCount &&
                    (rowStride <= 0 || (idx + 1) % rowStride != 0);
                float nPhase = 0.0f;
                if (hasRight && sameDomainPhase(iterData[idx + 1], nPhase))
                {
                    deltaU = std::max(deltaU, std::abs(nPhase - basePhase));
                }
                else if (hasLeft && sameDomainPhase(iterData[idx - 1], nPhase))
                {
                    deltaU = std::max(deltaU, std::abs(basePhase - nPhase));
                }

                if (rowStride > 0)
                {
                    const intptr_t ny = (idx + rowStride < totalCount) ? (idx + rowStride) : (idx - rowStride);
                    if (ny >= 0 && ny < totalCount && sameDomainPhase(iterData[ny], nPhase))
                    {
                        deltaU = std::max(deltaU, std::abs(nPhase - basePhase));
                    }
                }

                pDestPixels[idx] = ColorAtPhase(basePhase, phaseOffset, invert, deltaU);
            }
        }

        const auto& colorSpace = detail::LinearSrgbTables::Instance();
        if (subpixelSamples && !subpixelSamples->empty())
        {
            const intptr_t sampleCount = static_cast<intptr_t>(subpixelSamples->size());
            #pragma omp parallel for schedule(static, 64)
            for (intptr_t i = 0; i < sampleCount; ++i)
            {
                const auto& sample = (*subpixelSamples)[i];
                if (sample.pixelIndex >= count || !std::isfinite(sample.weight) || !(sample.weight > 0.0f)) continue;
                const uint32_t center = pDestPixels[sample.pixelIndex];
                const float weight = std::min(sample.weight, 1.0f);
                auto isEscaped = [](float v) noexcept { return std::isfinite(v) && v >= 0.0f; };
                auto isSolid = [isNewton](float v) noexcept
                {
                    return isNewton ? (!std::isfinite(v) || v < 0.0f) : IsSolidInterior(v);
                };
                if (isSolid(sample.iterations[0]) && isSolid(sample.iterations[1]) &&
                    isSolid(sample.iterations[2]) && isSolid(sample.iterations[3]) &&
                    (center == interiorColor || weight >= 1.0f))
                {
                    pDestPixels[sample.pixelIndex] = interiorColor;
                    continue;
                }
                uint32_t colors[4];
                float phases[4]{};
                int domains[4]{}; // 0 = solid interior, 1 = escaped exterior, 2 = colored interior
                if (!isNewton)
                {
                    for (int s = 0; s < 4; ++s)
                    {
                        const float v = sample.iterations[s];
                        if (isEscaped(v))
                        {
                            domains[s] = 1;
                            phases[s] = mapPhase(v);
                        }
                        else if (IsColoredInterior(v))
                        {
                            domains[s] = 2;
                            phases[s] = mapInteriorPhase(v);
                        }
                    }
                }
                for (int s = 0; s < 4; ++s)
                {
                    // Each quarter-pixel sample has a half-pixel footprint. Estimate its
                    // palette filter from adjacent subpixels within the same domain.
                    if (!isNewton && domains[s] != 0)
                    {
                        float deltaU = 0.0f;
                        for (int neighbor : { s ^ 1, s ^ 2 })
                        {
                            if (domains[neighbor] == domains[s])
                            {
                                deltaU = std::max(deltaU, std::abs(phases[s] - phases[neighbor]));
                            }
                        }
                        colors[s] = ColorAtPhase(phases[s], phaseOffset, invert, deltaU);
                    }
                    else
                    {
                        colors[s] = ColorIteration(sample.iterations[s], frequency, phaseOffset, invert, interiorColor, fractalType, activeHist);
                    }
                }
                if (colors[0] == colors[1] && colors[0] == colors[2] && colors[0] == colors[3] &&
                    (colors[0] == center || weight >= 1.0f))
                {
                    pDestPixels[sample.pixelIndex] = colors[0];
                    continue;
                }
                uint32_t output = 0;
                for (int channel = 0; channel < 3; ++channel)
                {
                    const int shift = channel * 8;
                    const float average = (colorSpace.decode[(colors[0] >> shift) & 0xFF] +
                        colorSpace.decode[(colors[1] >> shift) & 0xFF] +
                        colorSpace.decode[(colors[2] >> shift) & 0xFF] +
                        colorSpace.decode[(colors[3] >> shift) & 0xFF]) * 0.25f;
                    const float linear = weight >= 1.0f
                        ? average
                        : (average * weight + colorSpace.decode[(center >> shift) & 0xFF] * (1.0f - weight));
                    const size_t index = static_cast<size_t>(std::clamp(linear * 4096.0f + 0.5f, 0.0f, 4096.0f));
                    output |= static_cast<uint32_t>(colorSpace.encode[index]) << shift;
                }
                const float alphaAvg = static_cast<float>((colors[0] >> 24) + (colors[1] >> 24) +
                    (colors[2] >> 24) + (colors[3] >> 24)) * 0.25f;
                const float alpha = weight >= 1.0f
                    ? alphaAvg
                    : (alphaAvg * weight + static_cast<float>(center >> 24) * (1.0f - weight));
                pDestPixels[sample.pixelIndex] = output | (static_cast<uint32_t>(std::clamp(alpha + 0.5f, 0.0f, 255.0f)) << 24);
            }
        }

        if (!lighting || !lighting->IsActive()) return;

        float lx = 0.0f, ly = 0.0f, lz = 1.0f;
        lighting->ComputeLightDirection(lx, ly, lz);
        const float hx0 = lx;
        const float hy0 = ly;
        const float hz0 = lz + 1.0f;
        const float hInvLen = 1.0f / std::sqrt(hx0 * hx0 + hy0 * hy0 + hz0 * hz0);
        const float hx = hx0 * hInvLen;
        const float hy = hy0 * hInvLen;
        const float hz = hz0 * hInvLen;
        const float reliefScale = std::clamp(lighting->strength, 0.0f, DirectionalLightingParams::MaxStrength) * 2.5f;

        const int gridW = (rowStride > 0) ? static_cast<int>(rowStride) : 0;
        const int gridH = (gridW > 0)
            ? static_cast<int>((count + static_cast<size_t>(gridW) - 1) / static_cast<size_t>(gridW))
            : 0;

        auto sampleHeight = [&](int sx, int sy, float fallbackH, bool wantInterior) noexcept -> float
        {
            const int cx = std::clamp(sx, 0, gridW - 1);
            const int cy = std::clamp(sy, 0, gridH - 1);
            const size_t nIdx = static_cast<size_t>(cy) * static_cast<size_t>(gridW) + static_cast<size_t>(cx);
            if (nIdx >= count) return fallbackH;
            const float h = HeightFromIterInDomain(iterData[nIdx], isNewton, wantInterior);
            return (h >= 0.0f) ? h : fallbackH;
        };

        auto shadePixel = [&](size_t idx, float centerH, float litFraction, bool wantInterior) noexcept
        {
            if (!std::isfinite(centerH) || centerH < 0.0f || !(litFraction > 0.0f)) return;
            float nx = 0.0f, ny = 0.0f, nz = 1.0f;
            if (gridW > 0 && gridH > 0)
            {
                const int x = static_cast<int>(idx % static_cast<size_t>(gridW));
                const int y = static_cast<int>(idx / static_cast<size_t>(gridW));
                const float hTL = sampleHeight(x - 1, y - 1, centerH, wantInterior);
                const float hT  = sampleHeight(x,     y - 1, centerH, wantInterior);
                const float hTR = sampleHeight(x + 1, y - 1, centerH, wantInterior);
                const float hL  = sampleHeight(x - 1, y,     centerH, wantInterior);
                const float hR  = sampleHeight(x + 1, y,     centerH, wantInterior);
                const float hBL = sampleHeight(x - 1, y + 1, centerH, wantInterior);
                const float hB  = sampleHeight(x,     y + 1, centerH, wantInterior);
                const float hBR = sampleHeight(x + 1, y + 1, centerH, wantInterior);

                const float gx = ((hTR + 2.0f * hR + hBR) - (hTL + 2.0f * hL + hBL)) * 0.125f;
                const float gy = ((hBL + 2.0f * hB + hBR) - (hTL + 2.0f * hT + hTR)) * 0.125f;

                const float nx0 = -gx * reliefScale;
                const float ny0 =  gy * reliefScale;
                const float normSq = nx0 * nx0 + ny0 * ny0 + 1.0f;
                if (std::isfinite(normSq) && normSq > 0.0f)
                {
                    const float invLen = 1.0f / std::sqrt(normSq);
                    nx = nx0 * invLen;
                    ny = ny0 * invLen;
                    nz = invLen;
                }
            }

            const float ndotl = std::max(0.0f, nx * lx + ny * ly + nz * lz);
            const float ndoth = std::max(0.0f, nx * hx + ny * hy + nz * hz);
            const float slopeMask = std::min(1.0f, std::sqrt(nx * nx + ny * ny) * 2.5f);
            const float shade = 0.30f + 0.85f * ndotl;
            const float p2 = ndoth * ndoth;
            const float p4 = p2 * p2;
            const float p7 = p4 * p2 * ndoth;
            const float p14 = p7 * p7;
            const float spec = (p14 * p14) * 0.38f * slopeMask * litFraction;

            const uint32_t bgra = pDestPixels[idx];
            const float linB = colorSpace.decode[bgra & 0xFF];
            const float linG = colorSpace.decode[(bgra >> 8) & 0xFF];
            const float linR = colorSpace.decode[(bgra >> 16) & 0xFF];

            const float outB = std::clamp(linB * shade + spec * (0.75f + 0.25f * linB), 0.0f, 1.0f);
            const float outG = std::clamp(linG * shade + spec * (0.75f + 0.25f * linG), 0.0f, 1.0f);
            const float outR = std::clamp(linR * shade + spec * (0.75f + 0.25f * linR), 0.0f, 1.0f);

            auto encodeLinear = [&](float v) noexcept -> uint32_t
            {
                const float clamped = std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
                const size_t encIdx = std::min<size_t>(
                    colorSpace.encode.size() - 1,
                    static_cast<size_t>(clamped * 4096.0f + 0.5f));
                return static_cast<uint32_t>(colorSpace.encode[encIdx]);
            };

            const uint32_t b = encodeLinear(outB);
            const uint32_t g = encodeLinear(outG);
            const uint32_t r = encodeLinear(outR);
            pDestPixels[idx] = (bgra & 0xFF000000u) | (r << 16) | (g << 8) | b;
        };

        // Snapshot unlit colors for sparse boundary pixels where the lit center (escaped or colored interior)
        // differs in domain from >= 1 subpixel, so they are shaded once with their true domain & lit fraction.
        struct MixedCenterSubpixel
        {
            size_t pixelIndex;
            uint32_t unlitColor;
            float height;
            float litFrac;
            bool wantInterior;
        };
        std::vector<MixedCenterSubpixel> mixedCenterSubpixels;
        if (subpixelSamples && !subpixelSamples->empty())
        {
            for (const auto& sample : *subpixelSamples)
            {
                if (sample.pixelIndex >= count || !std::isfinite(sample.weight) || !(sample.weight > 0.0f)) continue;
                const float centerIter = iterData[sample.pixelIndex];
                const bool centerEscaped = std::isfinite(centerIter) && centerIter >= 0.0f;
                const bool centerColoredInt = !isNewton && IsColoredInterior(centerIter);
                if (!centerEscaped && !centerColoredInt) continue;

                int escapedCount = 0;
                int coloredIntCount = 0;
                float extHSum = 0.0f;
                float intHSum = 0.0f;
                for (int s = 0; s < 4; ++s)
                {
                    const float sv = sample.iterations[s];
                    if (std::isfinite(sv) && sv >= 0.0f)
                    {
                        ++escapedCount;
                        extHSum += HeightFromIterInDomain(sv, isNewton, false);
                    }
                    else if (!isNewton && IsColoredInterior(sv))
                    {
                        ++coloredIntCount;
                        intHSum += DecodeInteriorPotential(sv);
                    }
                }
                if ((centerEscaped && escapedCount == 4) || (centerColoredInt && coloredIntCount == 4)) continue;

                const float weight = std::min(sample.weight, 1.0f);
                float h = -1.0f;
                float litFrac = 0.0f;
                bool wantInterior = false;
                if (centerEscaped)
                {
                    if (escapedCount > 0 || weight < 1.0f)
                    {
                        wantInterior = false;
                        h = HeightFromIterInDomain(centerIter, isNewton, false);
                        litFrac = (1.0f - weight) + (static_cast<float>(escapedCount) * 0.25f) * weight;
                    }
                    else if (coloredIntCount > 0)
                    {
                        wantInterior = true;
                        h = intHSum / static_cast<float>(coloredIntCount);
                        litFrac = (static_cast<float>(coloredIntCount) * 0.25f) * weight;
                    }
                }
                else
                {
                    if (coloredIntCount > 0 || weight < 1.0f)
                    {
                        wantInterior = true;
                        h = DecodeInteriorPotential(centerIter);
                        litFrac = (1.0f - weight) + (static_cast<float>(coloredIntCount) * 0.25f) * weight;
                    }
                    else if (escapedCount > 0)
                    {
                        wantInterior = false;
                        h = extHSum / static_cast<float>(escapedCount);
                        litFrac = (static_cast<float>(escapedCount) * 0.25f) * weight;
                    }
                }
                mixedCenterSubpixels.push_back({ sample.pixelIndex, pDestPixels[sample.pixelIndex], h, litFrac, wantInterior });
            }
        }

        #pragma omp parallel for schedule(static, 4096)
        for (intptr_t idx = 0; idx < totalCount; ++idx)
        {
            const float iter = iterData[idx];
            if (std::isfinite(iter) && iter >= 0.0f)
            {
                shadePixel(static_cast<size_t>(idx), HeightFromIterInDomain(iter, isNewton, false), 1.0f, false);
            }
            else if (!isNewton && IsColoredInterior(iter))
            {
                shadePixel(static_cast<size_t>(idx), DecodeInteriorPotential(iter), 1.0f, true);
            }
        }

        for (const auto& mixed : mixedCenterSubpixels)
        {
            pDestPixels[mixed.pixelIndex] = mixed.unlitColor;
            if (mixed.litFrac > 0.0f)
            {
                shadePixel(mixed.pixelIndex, mixed.height, mixed.litFrac, mixed.wantInterior);
            }
        }

        if (subpixelSamples && !subpixelSamples->empty())
        {
            const intptr_t sampleCount = static_cast<intptr_t>(subpixelSamples->size());
            #pragma omp parallel for schedule(static, 64)
            for (intptr_t i = 0; i < sampleCount; ++i)
            {
                const auto& sample = (*subpixelSamples)[i];
                if (sample.pixelIndex >= count || !std::isfinite(sample.weight) || !(sample.weight > 0.0f)) continue;
                const float centerIter = iterData[sample.pixelIndex];
                if ((std::isfinite(centerIter) && centerIter >= 0.0f) || (!isNewton && IsColoredInterior(centerIter)))
                {
                    continue;
                }

                float extHSum = 0.0f;
                int escapedCount = 0;
                float intHSum = 0.0f;
                int coloredIntCount = 0;
                for (int s = 0; s < 4; ++s)
                {
                    const float sv = sample.iterations[s];
                    const float extH = HeightFromIterInDomain(sv, isNewton, false);
                    if (extH >= 0.0f)
                    {
                        extHSum += extH;
                        ++escapedCount;
                    }
                    else if (!isNewton && IsColoredInterior(sv))
                    {
                        intHSum += DecodeInteriorPotential(sv);
                        ++coloredIntCount;
                    }
                }
                const float weight = std::min(sample.weight, 1.0f);
                if (escapedCount > 0)
                {
                    const float avgH = extHSum / static_cast<float>(escapedCount);
                    const float litFrac = (static_cast<float>(escapedCount) * 0.25f) * weight;
                    shadePixel(sample.pixelIndex, avgH, litFrac, false);
                }
                else if (coloredIntCount > 0)
                {
                    const float avgH = intHSum / static_cast<float>(coloredIntCount);
                    const float litFrac = (static_cast<float>(coloredIntCount) * 0.25f) * weight;
                    shadePixel(sample.pixelIndex, avgH, litFrac, true);
                }
            }
        }
    }
}
