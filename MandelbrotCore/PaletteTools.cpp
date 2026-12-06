#include "PaletteTools.h"
#include "SimpleJson.h"
#include "ViewStateJson.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace Mandelbrot
{
    namespace
    {
        struct SplitMix64
        {
            uint64_t state;

            explicit constexpr SplitMix64(uint64_t seed) noexcept
                : state(seed ^ 0x9E3779B97F4A7C15ULL)
            {
            }

            constexpr uint64_t NextU64() noexcept
            {
                uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
                z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
                z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
                return z ^ (z >> 31);
            }

            float NextUnitFloat() noexcept
            {
                // Top 24 bits -> exact float in [0, 1).
                return static_cast<float>(NextU64() >> 40) * (1.0f / 16777216.0f);
            }

            float Range(float lo, float hi) noexcept
            {
                return lo + (hi - lo) * NextUnitFloat();
            }
        };

        std::string ToLowerAscii(std::string_view s)
        {
            std::string out;
            out.reserve(s.size());
            for (char c : s)
            {
                if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c - 'A' + 'a'));
                else out.push_back(c);
            }
            return out;
        }

        std::wstring LowercaseExt(std::wstring_view filename)
        {
            const size_t dot = filename.find_last_of(L'.');
            if (dot == std::wstring_view::npos) return {};
            std::wstring ext(filename.substr(dot));
            for (wchar_t& wc : ext)
            {
                wc = static_cast<wchar_t>(std::towlower(wc));
            }
            return ext;
        }

        std::wstring FileStemName(std::wstring_view filename, std::wstring_view fallback)
        {
            if (filename.empty()) return std::wstring(fallback);
            const size_t slash = filename.find_last_of(L"/\\");
            std::wstring_view base = (slash == std::wstring_view::npos) ? filename : filename.substr(slash + 1);
            const size_t dot = base.find_last_of(L'.');
            if (dot != std::wstring_view::npos && dot > 0)
            {
                base = base.substr(0, dot);
            }
            return base.empty() ? std::wstring(fallback) : std::wstring(base);
        }

        std::vector<GradientStop> CapStopsEvenly(std::vector<GradientStop> stops)
        {
            if (stops.size() <= kMaxGradientStops) return stops;
            std::vector<GradientStop> capped;
            capped.reserve(kMaxGradientStops);
            for (size_t i = 0; i < kMaxGradientStops; ++i)
            {
                const size_t idx = (i * (stops.size() - 1)) / (kMaxGradientStops - 1);
                capped.push_back(stops[idx]);
            }
            return capped;
        }

        std::vector<GradientStop> BuildUniformStopsFromRgb(const std::vector<std::array<uint8_t, 3>>& colors)
        {
            if (colors.size() < 2)
            {
                throw std::invalid_argument("Palette must contain at least 2 color entries.");
            }
            std::vector<GradientStop> stops;
            stops.reserve(colors.size());
            const float denom = static_cast<float>(colors.size() - 1);
            for (size_t i = 0; i < colors.size(); ++i)
            {
                const float pos = (i + 1 == colors.size()) ? 1.0f : (static_cast<float>(i) / denom);
                stops.push_back(GradientStop{ pos, colors[i][0], colors[i][1], colors[i][2] });
            }
            return CapStopsEvenly(std::move(stops));
        }

        bool IsAsciiSpace(char c) noexcept
        {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        }

        bool IsAsciiDigit(char c) noexcept
        {
            return c >= '0' && c <= '9';
        }

        bool ParseSignedInt(std::string_view token, int64_t& out) noexcept
        {
            if (token.empty()) return false;
            const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), out, 10);
            return ec == std::errc{} && ptr == token.data() + token.size();
        }

        bool ParseUnsignedInt(std::string_view token, uint64_t& out) noexcept
        {
            if (token.empty()) return false;
            const auto [ptr, ec] = std::from_chars(token.data(), token.data() + token.size(), out, 10);
            return ec == std::errc{} && ptr == token.data() + token.size();
        }

        // Parses one Ultra Fractal gradient section body (content after `gradient:` until next section or `}`).
        std::optional<ImportedPalette> ParseUgrGradientSection(
            std::string_view section,
            std::wstring_view fallbackName)
        {
            std::wstring title(fallbackName);
            struct Node { int64_t index; uint8_t r; uint8_t g; uint8_t b; };
            std::vector<Node> nodes;

            bool hasPendingIndex = false;
            int64_t pendingIndex = 0;

            size_t pos = 0;
            const size_t len = section.size();
            while (pos < len)
            {
                while (pos < len && IsAsciiSpace(section[pos])) ++pos;
                if (pos >= len) break;

                // Skip comment lines starting with ';'
                if (section[pos] == ';')
                {
                    while (pos < len && section[pos] != '\n') ++pos;
                    continue;
                }

                // Read token up to whitespace or '=' or ':'
                const size_t keyStart = pos;
                while (pos < len && !IsAsciiSpace(section[pos]) && section[pos] != '=' && section[pos] != ':')
                {
                    ++pos;
                }
                const std::string key = ToLowerAscii(section.substr(keyStart, pos - keyStart));

                // Next section header inside the same block (e.g., `opacity:`, `smooth:`) ends gradient section.
                if (pos < len && section[pos] == ':')
                {
                    break;
                }

                while (pos < len && (section[pos] == ' ' || section[pos] == '\t')) ++pos;
                if (pos >= len || section[pos] != '=')
                {
                    // Skip unrecognized bare token
                    continue;
                }
                ++pos; // consume '='
                while (pos < len && (section[pos] == ' ' || section[pos] == '\t')) ++pos;

                std::string value;
                if (pos < len && section[pos] == '"')
                {
                    ++pos;
                    while (pos < len && section[pos] != '"')
                    {
                        if (section[pos] == '\\' && pos + 1 < len)
                        {
                            ++pos;
                        }
                        value.push_back(section[pos++]);
                    }
                    if (pos < len && section[pos] == '"') ++pos;
                }
                else
                {
                    const size_t valStart = pos;
                    while (pos < len && !IsAsciiSpace(section[pos])) ++pos;
                    value.assign(section.substr(valStart, pos - valStart));
                }

                if (key == "title" && !value.empty())
                {
                    title = detail::Utf8ToWide(value);
                }
                else if (key == "index")
                {
                    int64_t idxVal = 0;
                    if (ParseSignedInt(value, idxVal))
                    {
                        pendingIndex = idxVal;
                        hasPendingIndex = true;
                    }
                }
                else if (key == "color")
                {
                    uint64_t colorVal = 0;
                    if (hasPendingIndex && ParseUnsignedInt(value, colorVal) && colorVal <= 0xFFFFFFFFULL)
                    {
                        // Ultra Fractal stores RGB colors in Windows COLORREF BGR order: 0x00BBGGRR.
                        const uint8_t r = static_cast<uint8_t>(colorVal & 0xFFu);
                        const uint8_t g = static_cast<uint8_t>((colorVal >> 8) & 0xFFu);
                        const uint8_t b = static_cast<uint8_t>((colorVal >> 16) & 0xFFu);
                        nodes.push_back(Node{ pendingIndex, r, g, b });
                        hasPendingIndex = false;
                    }
                }
            }

            if (nodes.size() < 2)
            {
                return std::nullopt;
            }

            // Ultra Fractal uses a cyclic 400-unit index space by default (indices may be negative).
            int64_t maxRaw = 0;
            bool anyOver399 = false;
            for (const auto& n : nodes)
            {
                if (n.index > maxRaw) maxRaw = n.index;
                if (n.index >= 400) anyOver399 = true;
            }

            const double denom = anyOver399 ? static_cast<double>(std::max<int64_t>(1, maxRaw)) : 400.0;
            std::vector<GradientStop> stops;
            stops.reserve(nodes.size() + 1);
            for (const auto& n : nodes)
            {
                double normPos = 0.0;
                if (anyOver399)
                {
                    normPos = std::clamp(static_cast<double>(n.index) / denom, 0.0, 1.0);
                }
                else
                {
                    const int64_t wrapped = ((n.index % 400) + 400) % 400;
                    normPos = static_cast<double>(wrapped) / 400.0;
                }
                stops.push_back(GradientStop{ static_cast<float>(normPos), n.r, n.g, n.b });
            }

            std::sort(stops.begin(), stops.end(), [](const GradientStop& a, const GradientStop& b)
            {
                return a.position < b.position;
            });

            // Close the cyclic Ultra Fractal 400-index ring smoothly at 1.0 when not already closed.
            if (!anyOver399 && stops.back().position < 0.999f)
            {
                stops.push_back(GradientStop{ 1.0f, stops.front().r, stops.front().g, stops.front().b });
            }

            ImportedPalette out;
            out.name = title.empty() ? std::wstring(fallbackName) : std::move(title);
            out.stops = CapStopsEvenly(std::move(stops));
            out.interpolation = GradientInterpolation::Srgb;
            return out;
        }
    }

    std::span<const CosinePalettePreset> GetCosinePalettePresets() noexcept
    {
        static constexpr std::array<CosinePalettePreset, 8> kPresets{{
            { L"IQ Rainbow",         { { 0.50f, 0.50f, 0.50f }, { 0.50f, 0.50f, 0.50f }, { 1.0f, 1.0f, 1.0f }, { 0.00f, 0.33f, 0.67f } } },
            { L"IQ Sunset Copper",   { { 0.50f, 0.42f, 0.38f }, { 0.48f, 0.40f, 0.32f }, { 1.0f, 1.0f, 1.0f }, { 0.00f, 0.12f, 0.25f } } },
            { L"IQ Electric Violet", { { 0.48f, 0.38f, 0.52f }, { 0.48f, 0.38f, 0.46f }, { 1.0f, 1.0f, 1.0f }, { 0.30f, 0.20f, 0.20f } } },
            { L"IQ Iridescent Mint", { { 0.45f, 0.55f, 0.52f }, { 0.42f, 0.40f, 0.42f }, { 1.0f, 1.0f, 1.0f }, { 0.78f, 0.88f, 0.35f } } },
            { L"IQ Gold & Indigo",   { { 0.46f, 0.44f, 0.48f }, { 0.46f, 0.42f, 0.44f }, { 1.0f, 1.0f, 1.0f }, { 0.05f, 0.18f, 0.52f } } },
            { L"IQ Glacial Prism",   { { 0.48f, 0.55f, 0.62f }, { 0.44f, 0.40f, 0.36f }, { 1.0f, 1.0f, 1.0f }, { 0.58f, 0.48f, 0.38f } } },
            { L"IQ Neon Ember",      { { 0.52f, 0.36f, 0.40f }, { 0.48f, 0.36f, 0.44f }, { 2.0f, 1.0f, 1.0f }, { 0.50f, 0.20f, 0.25f } } },
            { L"IQ Deep Coral",      { { 0.50f, 0.45f, 0.45f }, { 0.45f, 0.42f, 0.40f }, { 1.0f, 1.0f, 2.0f }, { 0.00f, 0.25f, 0.42f } } }
        }};
        return kPresets;
    }

    std::vector<GradientStop> SampleCosinePalette(const CosinePaletteParams& params, size_t sampleCount)
    {
        const size_t count = std::clamp<size_t>(sampleCount, 3, kMaxGradientStops);
        std::vector<GradientStop> stops;
        stops.reserve(count);

        const float twoPi = 2.0f * std::numbers::pi_v<float>;
        for (size_t i = 0; i < count; ++i)
        {
            const float t = (i + 1 == count)
                ? 1.0f
                : (static_cast<float>(i) / static_cast<float>(count - 1));
            std::array<uint8_t, 3> rgb{};
            for (size_t ch = 0; ch < 3; ++ch)
            {
                const float a = std::isfinite(params.offset[ch]) ? params.offset[ch] : 0.5f;
                const float b = std::isfinite(params.amplitude[ch]) ? params.amplitude[ch] : 0.5f;
                const float c = std::isfinite(params.frequency[ch]) ? params.frequency[ch] : 1.0f;
                const float d = std::isfinite(params.phase[ch]) ? params.phase[ch] : 0.0f;
                const float v = std::clamp(a + b * std::cos(twoPi * (c * t + d)), 0.0f, 1.0f);
                rgb[ch] = static_cast<uint8_t>(std::lround(v * 255.0f));
            }
            stops.push_back(GradientStop{ t, rgb[0], rgb[1], rgb[2] });
        }

        // When all channel frequencies are integers, enforce exact cyclic equality at endpoints.
        const bool isCyclic =
            std::abs(params.frequency[0] - std::round(params.frequency[0])) < 1e-4f &&
            std::abs(params.frequency[1] - std::round(params.frequency[1])) < 1e-4f &&
            std::abs(params.frequency[2] - std::round(params.frequency[2])) < 1e-4f;
        if (isCyclic && stops.size() >= 2)
        {
            stops.back().r = stops.front().r;
            stops.back().g = stops.front().g;
            stops.back().b = stops.front().b;
        }
        return stops;
    }

    ImportedPalette GenerateHarmoniousPalette(uint64_t seed)
    {
        SplitMix64 rng(seed);
        const float degToRad = std::numbers::pi_v<float> / 180.0f;
        const float baseHueDeg = rng.Range(0.0f, 360.0f);
        const int scheme = static_cast<int>(rng.NextU64() % 6u);

        struct HarmonySpec
        {
            const wchar_t* name;
            GradientInterpolation interpolation;
            std::array<float, 4> hueOffsetsDeg;
        };

        static constexpr std::array<HarmonySpec, 6> kSchemes{{
            { L"Analogous Glow",         GradientInterpolation::OkLab, {   0.0f,  28.0f,  58.0f, -24.0f } },
            { L"Complementary Contrast", GradientInterpolation::OkLab, {   0.0f,  22.0f, 180.0f, 202.0f } },
            { L"Split Complementary",    GradientInterpolation::OkLab, {   0.0f, 150.0f, 210.0f,  25.0f } },
            { L"Triadic Prism",          GradientInterpolation::OkLch, {   0.0f, 120.0f, 240.0f,  60.0f } },
            { L"Tetradic Aurora",        GradientInterpolation::OkLab, {   0.0f,  90.0f, 180.0f, 270.0f } },
            { L"Monochrome Accent",      GradientInterpolation::OkLab, {   0.0f,  10.0f, 175.0f, -12.0f } }
        }};

        const auto& spec = kSchemes[static_cast<size_t>(scheme)];
        const float direction = (rng.NextU64() & 1u) ? 1.0f : -1.0f;

        auto makeStop = [&](float pos, float L, float C, float hueOffsetDeg) -> GradientStop
        {
            const float hRad = (baseHueDeg + direction * hueOffsetDeg) * degToRad;
            uint8_t r = 0, g = 0, b = 0;
            detail::OkLchToSrgb(L, C, hRad, r, g, b);
            return GradientStop{ pos, r, g, b };
        };

        // Lightness arc with dark anchor -> vibrant ascent -> bright highlight -> deep return,
        // closing seamlessly at 1.0 so cyclic fractal coloring has zero hard seam.
        const float darkL = rng.Range(0.11f, 0.21f);
        const float darkC = rng.Range(0.04f, 0.10f);
        const float mid1L = rng.Range(0.38f, 0.52f);
        const float mid1C = rng.Range(0.14f, 0.23f);
        const float mid2L = rng.Range(0.58f, 0.72f);
        const float mid2C = rng.Range(0.15f, 0.24f);
        const float peakL = rng.Range(0.84f, 0.94f);
        const float peakC = rng.Range(0.06f, 0.15f);
        const float tailL = rng.Range(0.34f, 0.48f);
        const float tailC = rng.Range(0.11f, 0.20f);

        const float p1 = rng.Range(0.16f, 0.24f);
        const float p2 = rng.Range(0.40f, 0.50f);
        const float p3 = rng.Range(0.62f, 0.72f);
        const float p4 = rng.Range(0.82f, 0.90f);

        const GradientStop anchor = makeStop(0.0f, darkL, darkC, spec.hueOffsetsDeg[0]);
        GradientStop closing = anchor;
        closing.position = 1.0f;

        ImportedPalette out;
        out.name = spec.name;
        out.interpolation = spec.interpolation;
        out.stops = {
            anchor,
            makeStop(p1, mid1L, mid1C, spec.hueOffsetsDeg[1]),
            makeStop(p2, mid2L, mid2C, spec.hueOffsetsDeg[2]),
            makeStop(p3, peakL, peakC, spec.hueOffsetsDeg[3]),
            makeStop(p4, tailL, tailC, spec.hueOffsetsDeg[1] * 0.5f),
            closing
        };
        return out;
    }

    std::vector<ImportedPalette> ParseFractintMap(std::string_view text, std::wstring_view defaultName)
    {
        text = detail::StripUtf8Bom(text);
        std::vector<std::array<uint8_t, 3>> colors;
        colors.reserve(256);

        size_t pos = 0;
        const size_t len = text.size();
        while (pos < len)
        {
            const size_t lineStart = pos;
            while (pos < len && text[pos] != '\n') ++pos;
            std::string_view line = text.substr(lineStart, pos - lineStart);
            if (pos < len && text[pos] == '\n') ++pos;

            // Trim leading spaces/tabs/CR
            while (!line.empty() && IsAsciiSpace(line.front())) line.remove_prefix(1);
            while (!line.empty() && IsAsciiSpace(line.back())) line.remove_suffix(1);
            if (line.empty() || line[0] == ';' || line[0] == '#' ||
                (line.size() >= 2 && line[0] == '/' && line[1] == '/'))
            {
                continue;
            }

            // Extract 3 integers in [0, 255]; trailing text after the 3rd integer is treated as a comment.
            std::array<uint8_t, 3> rgb{};
            size_t lp = 0;
            for (size_t ch = 0; ch < 3; ++ch)
            {
                while (lp < line.size() && (line[lp] == ' ' || line[lp] == '\t' || line[lp] == ',')) ++lp;
                const size_t tokStart = lp;
                while (lp < line.size() && IsAsciiDigit(line[lp])) ++lp;
                if (lp == tokStart)
                {
                    throw std::invalid_argument("Invalid RGB entry in Fractint .map palette.");
                }
                uint64_t val = 0;
                if (!ParseUnsignedInt(line.substr(tokStart, lp - tokStart), val) || val > 255u)
                {
                    throw std::invalid_argument("RGB channel out of range (0..255) in Fractint .map palette.");
                }
                rgb[ch] = static_cast<uint8_t>(val);
            }
            colors.push_back(rgb);
        }

        if (colors.size() < 2)
        {
            throw std::invalid_argument("Fractint .map file contains fewer than 2 RGB color entries.");
        }

        ImportedPalette pal;
        pal.name = FileStemName(defaultName, L"Imported MAP");
        pal.stops = BuildUniformStopsFromRgb(colors);
        pal.interpolation = GradientInterpolation::Srgb;
        return { std::move(pal) };
    }

    std::vector<ImportedPalette> ParseUltraFractalUgr(std::string_view text, std::wstring_view defaultName)
    {
        text = detail::StripUtf8Bom(text);
        const std::wstring fallbackBase = FileStemName(defaultName, L"Imported UGR");
        std::vector<ImportedPalette> results;

        auto findGradientSection = [](std::string_view sv) -> std::optional<size_t>
        {
            size_t p = 0;
            const size_t n = sv.size();
            bool quoted = false;
            while (p < n)
            {
                const size_t lineStart = p;
                while (p < n && sv[p] != '\n') ++p;
                const size_t lineEnd = p;
                if (p < n && sv[p] == '\n') ++p;

                if (!quoted)
                {
                    size_t s = lineStart;
                    while (s < lineEnd && (sv[s] == ' ' || sv[s] == '\t' || sv[s] == '\r')) ++s;
                    if (s < lineEnd && sv[s] != ';')
                    {
                        constexpr std::string_view kPrefix = "gradient:";
                        if (lineEnd - s >= kPrefix.size() &&
                            ToLowerAscii(sv.substr(s, kPrefix.size())) == kPrefix)
                        {
                            return s + kPrefix.size();
                        }
                    }
                }

                // Track quoted strings across lines (ignoring escaped quotes and ';' comments when unquoted).
                for (size_t i = lineStart; i < lineEnd; ++i)
                {
                    const char ch = sv[i];
                    if (!quoted && ch == ';') break;
                    if (ch == '"' && (i == lineStart || sv[i - 1] != '\\'))
                    {
                        quoted = !quoted;
                    }
                }
            }
            return std::nullopt;
        };

        size_t pos = 0;
        const size_t len = text.size();
        bool foundBraces = false;

        while (pos < len)
        {
            const size_t openBrace = text.find('{', pos);
            if (openBrace == std::string_view::npos) break;
            foundBraces = true;

            // Block name is the non-empty line immediately preceding '{'
            std::string_view header = text.substr(pos, openBrace - pos);
            const size_t lastNl = header.find_last_of('\n');
            if (lastNl != std::string_view::npos)
            {
                header = header.substr(lastNl + 1);
            }
            const std::string blockNameStr = detail::TrimAscii(header);
            const std::wstring blockFallback = blockNameStr.empty()
                ? fallbackBase
                : detail::Utf8ToWide(blockNameStr);

            // Find matching closing brace (respecting quoted strings)
            size_t closeBrace = openBrace + 1;
            int depth = 1;
            bool inQuotes = false;
            while (closeBrace < len && depth > 0)
            {
                const char c = text[closeBrace];
                if (c == '"' && (closeBrace == openBrace + 1 || text[closeBrace - 1] != '\\'))
                {
                    inQuotes = !inQuotes;
                }
                else if (!inQuotes)
                {
                    if (c == '{') ++depth;
                    else if (c == '}') --depth;
                }
                ++closeBrace;
            }
            if (depth != 0)
            {
                throw std::invalid_argument("Unterminated block in Ultra Fractal .ugr file.");
            }

            const std::string_view body = text.substr(openBrace + 1, (closeBrace - 1) - (openBrace + 1));
            if (const auto gradStart = findGradientSection(body))
            {
                const std::string_view gradSection = body.substr(*gradStart);
                if (auto parsed = ParseUgrGradientSection(gradSection, blockFallback))
                {
                    results.push_back(std::move(*parsed));
                }
            }

            pos = closeBrace;
        }

        // Also support a bare `gradient:` snippet with no enclosing braces.
        if (!foundBraces)
        {
            if (const auto bareStart = findGradientSection(text))
            {
                if (auto parsed = ParseUgrGradientSection(text.substr(*bareStart), fallbackBase))
                {
                    results.push_back(std::move(*parsed));
                }
            }
        }

        if (results.empty())
        {
            throw std::invalid_argument("No valid Ultra Fractal gradients found in .ugr file.");
        }
        return results;
    }

    std::vector<ImportedPalette> ParseKallesFraktalerPalette(std::string_view text, std::wstring_view defaultName)
    {
        text = detail::StripUtf8Bom(text);
        std::string colorData;

        size_t pos = 0;
        const size_t len = text.size();
        bool inColors = false;
        while (pos < len)
        {
            const size_t lineStart = pos;
            while (pos < len && text[pos] != '\n') ++pos;
            std::string_view line = text.substr(lineStart, pos - lineStart);
            if (pos < len && text[pos] == '\n') ++pos;

            while (!line.empty() && IsAsciiSpace(line.front())) line.remove_prefix(1);
            while (!line.empty() && IsAsciiSpace(line.back())) line.remove_suffix(1);
            if (line.empty()) continue;

            const size_t colon = line.find(':');
            if (colon != std::string_view::npos)
            {
                const std::string key = ToLowerAscii(detail::TrimAscii(line.substr(0, colon)));
                if (key == "colors" || key == "palette")
                {
                    inColors = true;
                    colorData.assign(line.substr(colon + 1));
                }
                else
                {
                    inColors = false;
                }
            }
            else if (inColors)
            {
                colorData.push_back(',');
                colorData.append(line);
            }
        }

        if (colorData.empty())
        {
            throw std::invalid_argument("Kalles Fraktaler palette file is missing a 'Colors:' entry.");
        }

        std::vector<uint8_t> bytes;
        size_t cp = 0;
        while (cp < colorData.size())
        {
            while (cp < colorData.size() && (IsAsciiSpace(colorData[cp]) || colorData[cp] == ',')) ++cp;
            if (cp >= colorData.size()) break;
            const size_t tokStart = cp;
            while (cp < colorData.size() && !IsAsciiSpace(colorData[cp]) && colorData[cp] != ',') ++cp;
            uint64_t val = 0;
            if (!ParseUnsignedInt(std::string_view(colorData).substr(tokStart, cp - tokStart), val) || val > 255u)
            {
                throw std::invalid_argument("Invalid RGB channel in Kalles Fraktaler 'Colors:' list.");
            }
            bytes.push_back(static_cast<uint8_t>(val));
        }

        if (bytes.size() < 6 || (bytes.size() % 3) != 0)
        {
            throw std::invalid_argument("Kalles Fraktaler 'Colors:' list must contain at least 2 RGB triplets.");
        }

        std::vector<std::array<uint8_t, 3>> colors;
        colors.reserve(bytes.size() / 3);
        for (size_t i = 0; i < bytes.size(); i += 3)
        {
            colors.push_back({ bytes[i], bytes[i + 1], bytes[i + 2] });
        }

        ImportedPalette pal;
        pal.name = FileStemName(defaultName, L"Imported KFR");
        pal.stops = BuildUniformStopsFromRgb(colors);
        pal.interpolation = GradientInterpolation::Srgb;
        return { std::move(pal) };
    }

    std::vector<ImportedPalette> ParseExternalPalettes(
        std::string_view text,
        std::wstring_view filenameHint)
    {
        const std::wstring ext = LowercaseExt(filenameHint);
        if (ext == L".ugr" || ext == L".upr")
        {
            return ParseUltraFractalUgr(text, filenameHint);
        }
        if (ext == L".kfr" || ext == L".kfp")
        {
            return ParseKallesFraktalerPalette(text, filenameHint);
        }
        if (ext == L".map")
        {
            return ParseFractintMap(text, filenameHint);
        }

        // Content-based auto-detection when extension is absent or unrecognized.
        const std::string lower = ToLowerAscii(text);
        if (lower.find("gradient:") != std::string::npos && lower.find("color=") != std::string::npos)
        {
            return ParseUltraFractalUgr(text, filenameHint);
        }
        if (lower.find("colors:") != std::string::npos || lower.find("palette:") != std::string::npos)
        {
            return ParseKallesFraktalerPalette(text, filenameHint);
        }
        return ParseFractintMap(text, filenameHint);
    }

    std::vector<ImportedPalette> LoadExternalPalettesFromFile(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            throw std::runtime_error("Cannot open palette file.");
        }

        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        if (size <= 0)
        {
            throw std::invalid_argument("Palette file is empty.");
        }
        if (static_cast<uint64_t>(size) > static_cast<uint64_t>(kMaxExternalPaletteFileBytes))
        {
            throw std::invalid_argument("Palette file exceeds maximum supported size (2 MB).");
        }

        std::string contents(static_cast<size_t>(size), '\0');
        file.seekg(0, std::ios::beg);
        if (!file.read(contents.data(), static_cast<std::streamsize>(size)))
        {
            throw std::runtime_error("Failed reading palette file.");
        }
        return ParseExternalPalettes(contents, path.filename().wstring());
    }
}
