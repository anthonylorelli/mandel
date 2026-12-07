#include "ViewStateJson.h"
#include "ViewState.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <stdexcept>
#include <variant>
#include <vector>

namespace Mandelbrot
{
    namespace detail
    {
        std::wstring Utf8ToWide(std::string_view utf8)
        {
            std::wstring out;
            out.reserve(utf8.size());
            auto isCont = [](uint8_t b) noexcept { return (b & 0xC0u) == 0x80u; };
            size_t i = 0;
            while (i < utf8.size())
            {
                const uint8_t b0 = static_cast<uint8_t>(utf8[i]);
                if (b0 < 0x80)
                {
                    out.push_back(static_cast<wchar_t>(b0));
                    ++i;
                }
                else if ((b0 & 0xE0u) == 0xC0u && i + 1 < utf8.size() &&
                         isCont(static_cast<uint8_t>(utf8[i + 1])))
                {
                    const uint32_t cp = ((b0 & 0x1Fu) << 6) | (static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu);
                    if (cp < 0x80u) { out.push_back(L'?'); ++i; continue; }
                    out.push_back(static_cast<wchar_t>(cp));
                    i += 2;
                }
                else if ((b0 & 0xF0u) == 0xE0u && i + 2 < utf8.size() &&
                         isCont(static_cast<uint8_t>(utf8[i + 1])) &&
                         isCont(static_cast<uint8_t>(utf8[i + 2])))
                {
                    const uint32_t cp = ((b0 & 0x0Fu) << 12) |
                        ((static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu) << 6) |
                        (static_cast<uint8_t>(utf8[i + 2]) & 0x3Fu);
                    if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) { out.push_back(L'?'); ++i; continue; }
                    out.push_back(static_cast<wchar_t>(cp));
                    i += 3;
                }
                else if ((b0 & 0xF8u) == 0xF0u && i + 3 < utf8.size() &&
                         isCont(static_cast<uint8_t>(utf8[i + 1])) &&
                         isCont(static_cast<uint8_t>(utf8[i + 2])) &&
                         isCont(static_cast<uint8_t>(utf8[i + 3])))
                {
                    const uint32_t cp = ((b0 & 0x07u) << 18) |
                        ((static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu) << 12) |
                        ((static_cast<uint8_t>(utf8[i + 2]) & 0x3Fu) << 6) |
                        (static_cast<uint8_t>(utf8[i + 3]) & 0x3Fu);
                    if (cp < 0x10000u || cp > 0x10FFFFu) { out.push_back(L'?'); ++i; continue; }
                    if constexpr (sizeof(wchar_t) == 2)
                    {
                        const uint32_t v = cp - 0x10000u;
                        out.push_back(static_cast<wchar_t>(0xD800u + (v >> 10)));
                        out.push_back(static_cast<wchar_t>(0xDC00u + (v & 0x3FFu)));
                    }
                    else
                    {
                        out.push_back(static_cast<wchar_t>(cp));
                    }
                    i += 4;
                }
                else
                {
                    out.push_back(L'?');
                    ++i;
                }
            }
            return out;
        }

        std::string WideToUtf8(std::wstring_view wide)
        {
            std::string out;
            out.reserve(wide.size());
            auto appendCp = [&out](uint32_t cp)
            {
                if (cp < 0x80u)
                {
                    out.push_back(static_cast<char>(cp));
                }
                else if (cp < 0x800u)
                {
                    out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                }
                else if (cp < 0x10000u)
                {
                    out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                }
                else if (cp <= 0x10FFFFu)
                {
                    out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                    out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                    out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                    out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                }
            };

            size_t i = 0;
            while (i < wide.size())
            {
                uint32_t cp = static_cast<uint32_t>(wide[i++]);
                if constexpr (sizeof(wchar_t) == 2)
                {
                    if (cp >= 0xD800u && cp <= 0xDBFFu)
                    {
                        if (i < wide.size())
                        {
                            const uint32_t lo = static_cast<uint32_t>(wide[i]);
                            if (lo >= 0xDC00u && lo <= 0xDFFFu)
                            {
                                ++i;
                                cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                            }
                            else
                            {
                                cp = 0xFFFDu;
                            }
                        }
                        else
                        {
                            cp = 0xFFFDu;
                        }
                    }
                    else if (cp >= 0xDC00u && cp <= 0xDFFFu)
                    {
                        cp = 0xFFFDu;
                    }
                }
                else
                {
                    if ((cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu)
                    {
                        cp = 0xFFFDu;
                    }
                }
                appendCp(cp);
            }
            return out;
        }

        bool TryWideToAscii(std::wstring_view wide, std::string& ascii)
        {
            ascii.clear();
            ascii.reserve(wide.size());
            for (wchar_t wc : wide)
            {
                if (static_cast<uint32_t>(wc) > 127u) return false;
                ascii.push_back(static_cast<char>(wc));
            }
            return true;
        }

        std::string WideToAsciiLossy(std::wstring_view wide)
        {
            std::string ascii;
            ascii.reserve(wide.size());
            for (wchar_t wc : wide)
            {
                const uint32_t cp = static_cast<uint32_t>(wc);
                ascii.push_back(cp <= 127u ? static_cast<char>(cp) : '?');
            }
            return ascii;
        }

        std::string NormalizeToken(std::string_view raw)
        {
            std::string normalized;
            normalized.reserve(raw.size());
            for (char c : raw)
            {
                if (c >= 'A' && c <= 'Z')
                {
                    normalized.push_back(static_cast<char>(c - 'A' + 'a'));
                }
                else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
                {
                    normalized.push_back(c);
                }
            }
            return normalized;
        }

        std::string NormalizeToken(std::wstring_view raw)
        {
            std::string ascii;
            if (!TryWideToAscii(raw, ascii)) return {};
            return NormalizeToken(ascii);
        }

        std::string TrimAscii(std::string_view s)
        {
            size_t first = 0;
            while (first < s.size() && (s[first] == ' ' || s[first] == '\t' || s[first] == '\r' || s[first] == '\n'))
                ++first;
            size_t last = s.size();
            while (last > first && (s[last - 1] == ' ' || s[last - 1] == '\t' || s[last - 1] == '\r' || s[last - 1] == '\n'))
                --last;
            return std::string(s.substr(first, last - first));
        }

        bool TryParseColor(std::string_view raw, uint32_t& out)
        {
            const std::string s = TrimAscii(raw);
            if (s.empty()) return false;

            std::string_view hex;
            bool isHex = false;
            if (s[0] == '#')
            {
                hex = std::string_view(s).substr(1);
                isHex = true;
            }
            else if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
            {
                hex = std::string_view(s).substr(2);
                isHex = true;
            }

            if (isHex)
            {
                if (hex.size() != 6 && hex.size() != 8) return false;
                uint32_t value = 0;
                const auto [ptr, ec] = std::from_chars(hex.data(), hex.data() + hex.size(), value, 16);
                if (ec != std::errc{} || ptr != hex.data() + hex.size()) return false;
                out = (hex.size() == 6) ? (0xFF000000u | value) : value;
                return true;
            }

            uint64_t decimal = 0;
            const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), decimal, 10);
            if (ec != std::errc{} || ptr != s.data() + s.size() || decimal > 0xFFFFFFFFull) return false;
            out = static_cast<uint32_t>(decimal);
            return true;
        }

        bool TryParseFractalType(std::string_view text, FractalType& outType, std::optional<bool>& outJulia)
        {
            return Mandelbrot::TryParseFractalType(text, outType, outJulia);
        }

        bool TryParsePresetTheme(std::string_view text, PresetTheme& outTheme)
        {
            const std::string key = NormalizeToken(text);
            if (key.empty()) return false;
            for (const auto& desc : GetAllPresetThemeDescriptors())
            {
                for (const char* alias : desc.cliAliases)
                {
                    if (key == alias)
                    {
                        outTheme = desc.preset;
                        return true;
                    }
                }
            }
            return false;
        }

        bool TryParseColoringMode(std::string_view text, ColoringMode& outMode)
        {
            const std::string key = NormalizeToken(text);
            if (key.empty()) return false;
            for (const auto& desc : GetAllColoringModeDescriptors())
            {
                for (const char* alias : desc.cliAliases)
                {
                    if (key == alias)
                    {
                        outMode = desc.mode;
                        return true;
                    }
                }
            }
            return false;
        }

        bool TryParseInteriorColoringMode(std::string_view text, InteriorColoringMode& outMode)
        {
            const std::string key = NormalizeToken(text);
            if (key.empty()) return false;
            for (const auto& desc : GetAllInteriorColoringModeDescriptors())
            {
                for (const char* alias : desc.cliAliases)
                {
                    if (key == alias)
                    {
                        outMode = desc.mode;
                        return true;
                    }
                }
            }
            return false;
        }
        bool TryParseGradientInterpolation(std::string_view text, GradientInterpolation& outMode)
        {
            const std::string key = NormalizeToken(text);
            if (key.empty()) return false;
            if (key == "srgb" || key == "rgb" || key == "classic")
            {
                outMode = GradientInterpolation::Srgb;
                return true;
            }
            if (key == "oklab" || key == "lab" || key == "perceptual")
            {
                outMode = GradientInterpolation::OkLab;
                return true;
            }
            if (key == "oklch" || key == "lch" || key == "vivid")
            {
                outMode = GradientInterpolation::OkLch;
                return true;
            }
            return false;
        }
    }

    namespace
    {
        bool TryExtractJsonBigFloat(const detail::JsonValue& v, BigFloat& out)
        {
            if (const auto* s = std::get_if<std::string>(&v.data))
            {
                return BigFloat::TryParse(*s, out) && std::isfinite(out.ToDouble());
            }
            if (const auto* n = std::get_if<detail::JsonValue::Number>(&v.data))
            {
                return BigFloat::TryParse(n->raw, out) && std::isfinite(out.ToDouble());
            }
            return false;
        }

        bool StopsEqualPreset(const std::vector<GradientStop>& a, const std::vector<GradientStop>& b)
        {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i)
            {
                if (a[i].r != b[i].r || a[i].g != b[i].g || a[i].b != b[i].b ||
                    std::abs(a[i].position - b[i].position) > 1e-5f)
                {
                    return false;
                }
            }
            return true;
        }
    }

    std::string SerializeViewStateUtf8(const ViewState& state)
    {
        return detail::WideToUtf8(SerializeViewState(state));
    }

    void ApplyViewStateJson(const std::string& jsonUtf8, ViewState& outState, bool& outLoadedIterations)
    {
        outLoadedIterations = false;
        detail::JsonParser parser(jsonUtf8);
        const detail::JsonValue root = parser.Parse();
        const auto* obj = std::get_if<detail::JsonValue::Object>(&root.data);
        if (!obj)
        {
            throw std::invalid_argument("Config JSON root must be an object.");
        }
        detail::ApplyViewStateJsonObject(*obj, outState, outLoadedIterations);
    }

    namespace detail
    {
        void ApplyViewStateJsonObject(const JsonValue::Object& objRef, ViewState& outState, bool& outLoadedIterations)
        {
            outLoadedIterations = false;
            const auto* obj = &objRef;
            auto& cfg = outState.config;
            auto& pal = outState.palette;

        if (const auto it = obj->find("fractalType"); it != obj->end())
        {
            const auto* name = std::get_if<std::string>(&it->second.data);
            if (!name) throw std::invalid_argument("Config JSON 'fractalType' must be a string.");
            FractalType parsedType = FractalType::Mandelbrot;
            std::optional<bool> parsedJulia;
            if (!detail::TryParseFractalType(*name, parsedType, parsedJulia))
            {
                throw std::invalid_argument("Unknown 'fractalType' in config JSON: " + *name);
            }
            cfg.fractalType = parsedType;
            if (parsedJulia) cfg.juliaSet = *parsedJulia;
        }

        BigFloat cx = cfg.hpCenterX;
        BigFloat cy = cfg.hpCenterY;
        bool hasCenter = false;
        if (const auto it = obj->find("centerX"); it != obj->end())
        {
            if (!TryExtractJsonBigFloat(it->second, cx))
                throw std::invalid_argument("Invalid 'centerX' in config JSON.");
            hasCenter = true;
        }
        if (const auto it = obj->find("centerY"); it != obj->end())
        {
            if (!TryExtractJsonBigFloat(it->second, cy))
                throw std::invalid_argument("Invalid 'centerY' in config JSON.");
            hasCenter = true;
        }
        if (hasCenter)
        {
            cfg.SetCenter(cx, cy);
        }

        if (const auto it = obj->find("zoom"); it != obj->end())
        {
            const auto* n = std::get_if<JsonValue::Number>(&it->second.data);
            if (!n || !std::isfinite(n->numeric) || n->numeric < MinZoom || n->numeric > MaxZoom)
                throw std::invalid_argument("Invalid 'zoom' in config JSON.");
            cfg.zoom = n->numeric;
        }

        bool hasJuliaParam = false;
        if (const auto it = obj->find("juliaParameterX"); it != obj->end())
        {
            if (!TryExtractJsonBigFloat(it->second, cfg.juliaX))
                throw std::invalid_argument("Invalid 'juliaParameterX' in config JSON.");
            hasJuliaParam = true;
        }
        if (const auto it = obj->find("juliaParameterY"); it != obj->end())
        {
            if (!TryExtractJsonBigFloat(it->second, cfg.juliaY))
                throw std::invalid_argument("Invalid 'juliaParameterY' in config JSON.");
            hasJuliaParam = true;
        }
        if (hasJuliaParam)
        {
            cfg.juliaSet = true;
        }
        if (cfg.juliaSet && !GetFractalDescriptor(cfg.fractalType).supportsJulia)
        {
            throw std::invalid_argument("Julia mode in config JSON is only supported for Mandelbrot and Burning Ship.");
        }

        if (const auto it = obj->find("maxIterations"); it != obj->end())
        {
            const auto* n = std::get_if<JsonValue::Number>(&it->second.data);
            if (!n || n->numeric < 1.0 || n->numeric > 100000000.0 || std::floor(n->numeric) != n->numeric)
                throw std::invalid_argument("Invalid 'maxIterations' in config JSON.");
            cfg.maxIterations = static_cast<int>(n->numeric);
            outLoadedIterations = true;
        }

        if (const auto it = obj->find("smooth"); it != obj->end())
        {
            const auto* b = std::get_if<bool>(&it->second.data);
            if (!b) throw std::invalid_argument("Config JSON 'smooth' must be a boolean.");
            cfg.smooth = *b;
        }

        if (const auto it = obj->find("coloringMode"); it != obj->end())
        {
            const auto* name = std::get_if<std::string>(&it->second.data);
            if (!name) throw std::invalid_argument("Config JSON 'coloringMode' must be a string.");
            ColoringMode mode = ColoringMode::EscapeTime;
            if (!detail::TryParseColoringMode(*name, mode))
                throw std::invalid_argument("Unknown 'coloringMode' in config JSON: " + *name);
            cfg.coloringMode = mode;
        }

        if (const auto it = obj->find("interiorColoringMode"); it != obj->end())
        {
            const auto* name = std::get_if<std::string>(&it->second.data);
            if (!name) throw std::invalid_argument("Config JSON 'interiorColoringMode' must be a string.");
            InteriorColoringMode mode = InteriorColoringMode::Solid;
            if (!detail::TryParseInteriorColoringMode(*name, mode))
                throw std::invalid_argument("Unknown 'interiorColoringMode' in config JSON: " + *name);
            cfg.interiorColoringMode = mode;
        }

        if (const auto it = obj->find("frequency"); it != obj->end())
        {
            const auto* n = std::get_if<JsonValue::Number>(&it->second.data);
            const float f = n ? static_cast<float>(n->numeric) : 0.0f;
            if (!n || !std::isfinite(f) || !(f > 0.0f))
                throw std::invalid_argument("Invalid 'frequency' in config JSON.");
            pal.frequency = f;
        }

        if (const auto it = obj->find("phaseOffset"); it != obj->end())
        {
            const auto* n = std::get_if<JsonValue::Number>(&it->second.data);
            const float f = n ? static_cast<float>(n->numeric) : 0.0f;
            if (!n || !std::isfinite(f))
                throw std::invalid_argument("Invalid 'phaseOffset' in config JSON.");
            pal.phaseOffset = f;
        }

        if (const auto it = obj->find("invert"); it != obj->end())
        {
            const auto* b = std::get_if<bool>(&it->second.data);
            if (!b) throw std::invalid_argument("Config JSON 'invert' must be a boolean.");
            pal.invert = *b;
        }

        if (const auto it = obj->find("interiorColor"); it != obj->end())
        {
            if (const auto* n = std::get_if<JsonValue::Number>(&it->second.data))
            {
                if (n->numeric < 0.0 || n->numeric > 4294967295.0 || std::floor(n->numeric) != n->numeric)
                    throw std::invalid_argument("Invalid 'interiorColor' in config JSON.");
                pal.interiorColor = static_cast<uint32_t>(n->numeric);
            }
            else if (const auto* s = std::get_if<std::string>(&it->second.data))
            {
                if (!detail::TryParseColor(*s, pal.interiorColor))
                    throw std::invalid_argument("Invalid 'interiorColor' string in config JSON.");
            }
            else
            {
                throw std::invalid_argument("Config JSON 'interiorColor' must be an integer or color string.");
            }
        }

        if (const auto it = obj->find("histogramEqualize"); it != obj->end())
        {
            const auto* b = std::get_if<bool>(&it->second.data);
            if (!b) throw std::invalid_argument("Config JSON 'histogramEqualize' must be a boolean.");
            pal.histogramEqualize = *b;
        }

        if (const auto it = obj->find("lighting3d"); it != obj->end())
        {
            const auto* b = std::get_if<bool>(&it->second.data);
            if (!b) throw std::invalid_argument("Config JSON 'lighting3d' must be a boolean.");
            pal.lighting.enabled = *b;
        }
        if (const auto it = obj->find("lightAzimuth"); it != obj->end())
        {
            const auto* n = std::get_if<JsonValue::Number>(&it->second.data);
            const float f = n ? static_cast<float>(n->numeric) : 0.0f;
            if (!n || !std::isfinite(f))
                throw std::invalid_argument("Invalid 'lightAzimuth' in config JSON.");
            pal.lighting.azimuthDeg = f;
        }
        if (const auto it = obj->find("lightElevation"); it != obj->end())
        {
            const auto* n = std::get_if<JsonValue::Number>(&it->second.data);
            const float f = n ? static_cast<float>(n->numeric) : 0.0f;
            if (!n || !std::isfinite(f) ||
                f < DirectionalLightingParams::MinElevationDeg ||
                f > DirectionalLightingParams::MaxElevationDeg)
                throw std::invalid_argument("Invalid 'lightElevation' in config JSON.");
            pal.lighting.elevationDeg = f;
        }
        if (const auto it = obj->find("lightStrength"); it != obj->end())
        {
            const auto* n = std::get_if<JsonValue::Number>(&it->second.data);
            const float f = n ? static_cast<float>(n->numeric) : 0.0f;
            if (!n || !std::isfinite(f) ||
                f < DirectionalLightingParams::MinStrength ||
                f > DirectionalLightingParams::MaxStrength)
                throw std::invalid_argument("Invalid 'lightStrength' in config JSON.");
            pal.lighting.strength = f;
        }

        std::optional<PresetTheme> parsedPreset;
        if (const auto it = obj->find("theme"); it != obj->end())
        {
            const auto* name = std::get_if<std::string>(&it->second.data);
            if (!name) throw std::invalid_argument("Config JSON 'theme' must be a string.");
            PresetTheme preset = PresetTheme::ElectricBlue;
            if (!detail::TryParsePresetTheme(*name, preset))
                throw std::invalid_argument("Unknown 'theme' in config JSON: " + *name);
            parsedPreset = preset;
            if (preset != PresetTheme::Custom)
            {
                pal.theme.SetPreset(preset);
            }
        }

        if (const auto it = obj->find("interpolation"); it != obj->end())
        {
            const auto* name = std::get_if<std::string>(&it->second.data);
            if (!name) throw std::invalid_argument("Config JSON 'interpolation' must be a string.");
            GradientInterpolation mode = GradientInterpolation::Srgb;
            if (!detail::TryParseGradientInterpolation(*name, mode))
                throw std::invalid_argument("Unknown 'interpolation' in config JSON: " + *name);
            pal.theme.SetInterpolation(mode);
        }

        if (const auto it = obj->find("gradientStops"); it != obj->end())
        {
            const auto* arr = std::get_if<JsonValue::Array>(&it->second.data);
            if (!arr) throw std::invalid_argument("Config JSON 'gradientStops' must be an array.");
            std::vector<GradientStop> stops;
            stops.reserve(arr->size());
            for (const auto& entry : *arr)
            {
                const auto* stopObj = std::get_if<JsonValue::Object>(&entry.data);
                if (!stopObj) throw std::invalid_argument("Each entry in 'gradientStops' must be an object.");
                auto getNum = [&](const char* key) -> double
                {
                    const auto f = stopObj->find(key);
                    if (f == stopObj->end()) throw std::invalid_argument(std::string("Missing '") + key + "' in gradientStop.");
                    const auto* n = std::get_if<JsonValue::Number>(&f->second.data);
                    if (!n || !std::isfinite(n->numeric))
                        throw std::invalid_argument(std::string("Invalid '") + key + "' in gradientStop.");
                    return n->numeric;
                };
                const double pos = getNum("position");
                const double r = getNum("r");
                const double g = getNum("g");
                const double b = getNum("b");
                if (pos < 0.0 || pos > 1.0 || r < 0.0 || r > 255.0 || g < 0.0 || g > 255.0 || b < 0.0 || b > 255.0)
                {
                    throw std::invalid_argument("Gradient stop values out of range in config JSON.");
                }
                stops.push_back(GradientStop{
                    static_cast<float>(pos),
                    static_cast<uint8_t>(std::lround(r)),
                    static_cast<uint8_t>(std::lround(g)),
                    static_cast<uint8_t>(std::lround(b))
                });
            }
            if (!stops.empty())
            {
                const bool matchesPreset = parsedPreset && *parsedPreset != PresetTheme::Custom &&
                    StopsEqualPreset(stops, GetPresetStops(*parsedPreset));
                if (!matchesPreset)
                {
                    pal.theme.SetStops(stops);
                }
            }
            else if (parsedPreset && *parsedPreset == PresetTheme::Custom)
            {
                throw std::invalid_argument("Custom theme in config JSON requires at least one gradient stop.");
            }
        }
        else if (parsedPreset && *parsedPreset == PresetTheme::Custom)
        {
            throw std::invalid_argument("Custom theme in config JSON requires 'gradientStops'.");
        }
        }
    }
}
