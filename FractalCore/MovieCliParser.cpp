#include "MovieCli.h"
#include "PaletteTools.h"
#include "PngMetadata.h"
#include "UserLibrary.h"
#include "ViewStateJson.h"
#include "JuliaView.h"
#include "ViewportNavigation.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Fractal
{
    namespace
    {
        struct CliParseError
        {
            std::wstring message;
        };

        bool TryParseInt(std::wstring_view text, int& out)
        {
            std::string ascii;
            if (!detail::TryWideToAscii(text, ascii)) return false;
            const std::string trimmed = detail::TrimAscii(ascii);
            if (trimmed.empty()) return false;
            const char* begin = trimmed.data();
            const char* end = trimmed.data() + trimmed.size();
            if (*begin == '+')
            {
                ++begin;
                if (begin == end || *begin == '-') return false;
            }
            int value = 0;
            const auto [ptr, ec] = std::from_chars(begin, end, value);
            if (ec != std::errc{} || ptr != end) return false;
            out = value;
            return true;
        }

        bool TryParseUint64(std::wstring_view text, uint64_t& out)
        {
            std::string ascii;
            if (!detail::TryWideToAscii(text, ascii)) return false;
            const std::string trimmed = detail::TrimAscii(ascii);
            if (trimmed.empty()) return false;
            const char* begin = trimmed.data();
            const char* end = trimmed.data() + trimmed.size();
            if (*begin == '+')
            {
                ++begin;
                if (begin == end) return false;
            }
            uint64_t value = 0;
            const auto [ptr, ec] = std::from_chars(begin, end, value);
            if (ec != std::errc{} || ptr != end) return false;
            out = value;
            return true;
        }

        bool TryParseDouble(std::wstring_view text, double& out)
        {
            std::string ascii;
            if (!detail::TryWideToAscii(text, ascii)) return false;
            const std::string trimmed = detail::TrimAscii(ascii);
            if (trimmed.empty()) return false;
            const char* begin = trimmed.data();
            const char* end = trimmed.data() + trimmed.size();
            if (*begin == '+')
            {
                ++begin;
                if (begin == end || *begin == '-') return false;
            }
            double value = 0.0;
            const auto [ptr, ec] = std::from_chars(begin, end, value);
            if (ec != std::errc{} || ptr != end || !std::isfinite(value)) return false;
            out = value;
            return true;
        }

        bool TryParseCodec(std::wstring_view text, MovieCodec& outCodec)
        {
            const std::string key = detail::NormalizeToken(text);
            if (key == "h264" || key == "avc") { outCodec = MovieCodec::H264; return true; }
            if (key == "hevc" || key == "h265") { outCodec = MovieCodec::Hevc; return true; }
            return false;
        }

        bool TryParseAsciiColorMode(std::wstring_view text, AsciiColorMode& outMode)
        {
            const std::string key = detail::NormalizeToken(text);
            if (key == "auto") { outMode = AsciiColorMode::Auto; return true; }
            if (key == "none" || key == "off" || key == "mono" || key == "monochrome") { outMode = AsciiColorMode::None; return true; }
            if (key == "256" || key == "ansi256" || key == "8bit") { outMode = AsciiColorMode::Ansi256; return true; }
            if (key == "truecolor" || key == "24bit" || key == "rgb" || key == "full" || key == "on" || key == "always")
            {
                outMode = AsciiColorMode::TrueColor;
                return true;
            }
            return false;
        }

        bool TryParseAsciiCharset(
            std::wstring_view text,
            AsciiCharsetPreset& outPreset,
            std::string& outCustom)
        {
            const std::string key = detail::NormalizeToken(text);
            if (key == "standard" || key == "default") { outPreset = AsciiCharsetPreset::Standard; outCustom.clear(); return true; }
            if (key == "dense") { outPreset = AsciiCharsetPreset::Dense; outCustom.clear(); return true; }
            if (key == "detailed" || key == "detail" || key == "high") { outPreset = AsciiCharsetPreset::Detailed; outCustom.clear(); return true; }
            if (key == "simple" || key == "minimal") { outPreset = AsciiCharsetPreset::Simple; outCustom.clear(); return true; }

            std::string ascii;
            if (!detail::TryWideToAscii(text, ascii) || !IsValidAsciiCharset(ascii))
            {
                return false;
            }
            outPreset = AsciiCharsetPreset::Custom;
            outCustom = std::move(ascii);
            return true;
        }

        bool TryParseResolution(std::wstring_view text, int& outWidth, int& outHeight)
        {
            const std::string key = detail::NormalizeToken(text);
            if (key == "720p") { outWidth = 1280; outHeight = 720; return true; }
            if (key == "1080p") { outWidth = 1920; outHeight = 1080; return true; }
            if (key == "1440p") { outWidth = 2560; outHeight = 1440; return true; }
            if (key == "4k" || key == "2160p" || key == "4kuhd") { outWidth = 3840; outHeight = 2160; return true; }
            if (key == "8k" || key == "4320p" || key == "8kuhd") { outWidth = 7680; outHeight = 4320; return true; }
            if (key == "16k" || key == "8640p" || key == "16kuhd") { outWidth = 15360; outHeight = 8640; return true; }

            std::string ascii;
            if (!detail::TryWideToAscii(text, ascii)) return false;
            const std::string trimmed = detail::TrimAscii(ascii);
            size_t sep = trimmed.find('x');
            if (sep == std::string::npos) sep = trimmed.find('X');
            if (sep == std::string::npos || sep == 0 || sep + 1 >= trimmed.size()) return false;
            if (trimmed.find('x', sep + 1) != std::string::npos || trimmed.find('X', sep + 1) != std::string::npos) return false;

            int w = 0, h = 0;
            const auto [pw, ew] = std::from_chars(trimmed.data(), trimmed.data() + sep, w);
            const auto [ph, eh] = std::from_chars(trimmed.data() + sep + 1, trimmed.data() + trimmed.size(), h);
            if (ew != std::errc{} || pw != trimmed.data() + sep ||
                eh != std::errc{} || ph != trimmed.data() + trimmed.size())
            {
                return false;
            }
            if (w < 1 || h < 1 || w > MaxStillImageDimension || h > MaxStillImageDimension) return false;
            outWidth = w;
            outHeight = h;
            return true;
        }

        bool TryFindBookmark(
            std::wstring_view name,
            std::optional<FractalType> restrictType,
            FractalType& outType,
            BookmarkLocation& outBookmark)
        {
            const std::string needle = detail::NormalizeToken(name);
            if (needle.empty()) return false;

            auto searchType = [&](FractalType type) -> bool
            {
                for (const auto& bm : GetBookmarks(type))
                {
                    if (detail::NormalizeToken(bm.name) == needle)
                    {
                        outType = type;
                        outBookmark = bm;
                        return true;
                    }
                }
                return false;
            };

            if (restrictType)
            {
                return searchType(*restrictType);
            }
            for (FractalType type : GetAllFractalTypes())
            {
                if (searchType(type)) return true;
            }
            return false;
        }

        struct ParsedCliFlags
        {
            bool exportMovie{ false };
            bool exportImage{ false };
            bool ascii{ false };
            std::wstring outputPath;
            std::optional<std::wstring> configPath;
            std::optional<FractalType> fractalType;
            std::optional<bool> fractalImpliedJulia;
            std::optional<std::wstring> bookmarkName;
            std::optional<BigFloat> centerX;
            std::optional<BigFloat> centerY;
            std::optional<BigFloat> targetX;
            std::optional<BigFloat> targetY;
            std::optional<double> startZoom;
            std::optional<double> endZoom;
            std::optional<bool> zoomInDirection;
            std::optional<double> zoomSpeed;
            std::optional<bool> autoTarget;
            std::optional<uint64_t> seed;
            std::optional<int> resWidth;
            std::optional<int> resHeight;
            std::optional<int> overrideWidth;
            std::optional<int> overrideHeight;
            int argOrder{ 0 };
            int resolutionOrder{ 0 };
            int widthOrder{ 0 };
            int heightOrder{ 0 };
            std::optional<int> fps;
            std::optional<int> duration;
            std::optional<MovieCodec> codec;
            std::optional<bool> motionSmoothing;
            std::optional<int> iterations;
            std::optional<bool> autoIterations;
            std::optional<bool> smooth;
            std::optional<ColoringMode> coloringMode;
            std::optional<InteriorColoringMode> interiorColoringMode;
            std::optional<bool> useGpu;
            std::optional<PresetTheme> themePreset;
            int themeOrder{ 0 };
            std::optional<std::wstring> paletteFilePath;
            int paletteFileOrder{ 0 };
            std::optional<GradientInterpolation> interpolation;
            std::optional<float> frequency;
            std::optional<float> phase;
            std::optional<float> cycleSpeed;
            std::optional<bool> invert;
            std::optional<uint32_t> interiorColor;
            std::optional<bool> histogramEqualize;
            std::optional<bool> lightingEnabled;
            std::optional<float> lightAzimuth;
            std::optional<float> lightElevation;
            std::optional<float> lightStrength;
            std::optional<BigFloat> juliaX;
            std::optional<BigFloat> juliaY;
            bool juliaRequested{ false };
            bool quiet{ false };
            std::optional<bool> asciiAutoZoom;
            bool asciiOnce{ false };
            std::optional<int> asciiFrames;
            std::optional<int> asciiCols;
            std::optional<int> asciiRows;
            std::optional<double> asciiCharAspect;
            std::optional<AsciiCharsetPreset> asciiCharsetPreset;
            std::string asciiCustomCharset;
            std::optional<AsciiColorMode> asciiColorMode;
            std::optional<bool> asciiHud;
            std::optional<std::wstring> audioPath;
            std::optional<double> audioOffset;
            std::optional<AudioReactivityPreset> audioPreset;
            std::optional<float> audioSensitivity;
            std::optional<float> audioSmoothing;
            bool audioNoReact{ false };
            bool audioNoMux{ false };
            bool matchAudioDuration{ false };

            bool HasAudioFlag() const noexcept
            {
                return audioPath.has_value() || audioOffset.has_value() || audioPreset.has_value() ||
                       audioSensitivity.has_value() || audioSmoothing.has_value() ||
                       audioNoReact || audioNoMux || matchAudioDuration;
            }

            bool HasAsciiOnlyFlag() const noexcept
            {
                return asciiAutoZoom.has_value() || asciiOnce || asciiFrames.has_value() ||
                       asciiCols.has_value() || asciiRows.has_value() || asciiCharAspect.has_value() ||
                       asciiCharsetPreset.has_value() || asciiColorMode.has_value() || asciiHud.has_value();
            }

            bool HasMovieOrMotionFlag() const noexcept
            {
                return fps.has_value() || duration.has_value() || codec.has_value() ||
                       motionSmoothing.has_value() || cycleSpeed.has_value() ||
                       targetX.has_value() || targetY.has_value() ||
                       zoomInDirection.has_value() || zoomSpeed.has_value() || endZoom.has_value() ||
                       autoTarget.has_value() || seed.has_value() || HasAudioFlag();
            }

            int ResolveWidth(int fallback) const noexcept
            {
                return ResolveAxisDim(overrideWidth, widthOrder, resWidth, resolutionOrder, fallback);
            }

            int ResolveHeight(int fallback) const noexcept
            {
                return ResolveAxisDim(overrideHeight, heightOrder, resHeight, resolutionOrder, fallback);
            }

            static int ResolveAxisDim(
                std::optional<int> explicitVal,
                int explicitOrder,
                std::optional<int> resVal,
                int resOrder,
                int fallback) noexcept
            {
                if (explicitVal && resVal)
                {
                    return (explicitOrder >= resOrder) ? *explicitVal : *resVal;
                }
                if (explicitVal) return *explicitVal;
                if (resVal) return *resVal;
                return fallback;
            }
        };

        // Cursor over CLI tokens handling `--flag=value` inline arguments and typed range checks.
        class CliArgReader
        {
        public:
            explicit CliArgReader(const std::vector<std::wstring>& args) noexcept
                : m_args(args)
            {
            }

            bool HasNext() const noexcept { return m_index < m_args.size(); }

            void Advance() noexcept
            {
                m_token = m_args[m_index++];
                m_flag = m_token;
                m_inlineValue.reset();
                if (m_flag.size() >= 2 && m_flag[0] == L'-')
                {
                    const size_t eq = m_flag.find(L'=');
                    if (eq != std::wstring_view::npos)
                    {
                        m_inlineValue = m_flag.substr(eq + 1);
                        m_flag = m_flag.substr(0, eq);
                    }
                }
            }

            std::wstring_view RawToken() const noexcept { return m_token; }
            std::wstring_view Flag() const noexcept { return m_flag; }

            void RequireNoValue() const
            {
                if (m_inlineValue.has_value())
                {
                    throw CliParseError{
                        L"Option '" + std::wstring(m_flag) + L"' does not take a value."
                    };
                }
            }

            std::wstring_view ReadRequiredString(const char* optionName)
            {
                if (m_inlineValue.has_value())
                {
                    if (m_inlineValue->empty())
                    {
                        throw CliParseError{
                            L"Missing value for option '" + detail::Utf8ToWide(optionName) + L"'."
                        };
                    }
                    return *m_inlineValue;
                }
                if (m_index >= m_args.size())
                {
                    throw CliParseError{
                        L"Missing value for option '" + detail::Utf8ToWide(optionName) + L"'."
                    };
                }
                return m_args[m_index++];
            }

            void ReadOptionalOutputPath(const wchar_t* flagLabel, std::wstring& outPath)
            {
                if (m_inlineValue.has_value())
                {
                    if (m_inlineValue->empty())
                    {
                        throw CliParseError{ std::wstring(L"Missing output file path for ") + flagLabel + L"." };
                    }
                    if (!outPath.empty())
                    {
                        throw CliParseError{ L"Output path specified more than once." };
                    }
                    outPath.assign(*m_inlineValue);
                }
                else if (m_index < m_args.size() &&
                         !m_args[m_index].empty() &&
                         m_args[m_index][0] != L'-' &&
                         m_args[m_index] != L"/?")
                {
                    if (!outPath.empty())
                    {
                        throw CliParseError{ L"Output path specified more than once." };
                    }
                    outPath = m_args[m_index++];
                }
            }

            BigFloat ReadBigFloat(const char* optionName, const wchar_t* errorPrefix)
            {
                const auto val = ReadRequiredString(optionName);
                BigFloat parsed;
                if (!BigFloat::TryParse(val, parsed) || !std::isfinite(parsed.ToDouble()))
                {
                    throw CliParseError{ std::wstring(errorPrefix) + std::wstring(val) };
                }
                return parsed;
            }

            int ReadBoundInt(const char* optionName, int minVal, int maxVal, const wchar_t* errorPrefix)
            {
                const auto val = ReadRequiredString(optionName);
                int parsed = 0;
                if (!TryParseInt(val, parsed) || parsed < minVal || parsed > maxVal)
                {
                    throw CliParseError{ std::wstring(errorPrefix) + std::wstring(val) };
                }
                return parsed;
            }

            double ReadBoundDouble(const char* optionName, double minVal, double maxVal, const wchar_t* errorPrefix)
            {
                const auto val = ReadRequiredString(optionName);
                double parsed = 0.0;
                if (!TryParseDouble(val, parsed) || parsed < minVal || parsed > maxVal)
                {
                    throw CliParseError{ std::wstring(errorPrefix) + std::wstring(val) };
                }
                return parsed;
            }

            float ReadFiniteFloat(const char* optionName, const wchar_t* errorPrefix)
            {
                std::wstring_view raw;
                float f = 0.0f;
                if (!TryReadFloat(optionName, f, raw))
                {
                    throw CliParseError{ std::wstring(errorPrefix) + std::wstring(raw) };
                }
                return f;
            }

            float ReadBoundFloat(const char* optionName, float minVal, float maxVal, const wchar_t* errorPrefix)
            {
                std::wstring_view raw;
                float f = 0.0f;
                if (!TryReadFloat(optionName, f, raw) || f < minVal || f > maxVal)
                {
                    throw CliParseError{ std::wstring(errorPrefix) + std::wstring(raw) };
                }
                return f;
            }

            float ReadPositiveFloat(const char* optionName, const wchar_t* errorPrefix)
            {
                std::wstring_view raw;
                float f = 0.0f;
                if (!TryReadFloat(optionName, f, raw) || !(f > 0.0f))
                {
                    throw CliParseError{ std::wstring(errorPrefix) + std::wstring(raw) };
                }
                return f;
            }

        private:
            bool TryReadFloat(const char* optionName, float& outValue, std::wstring_view& outRaw)
            {
                outRaw = ReadRequiredString(optionName);
                double d = 0.0;
                if (!TryParseDouble(outRaw, d)) return false;
                const float f = static_cast<float>(d);
                if (!std::isfinite(f)) return false;
                outValue = f;
                return true;
            }
            const std::vector<std::wstring>& m_args;
            size_t m_index{ 0 };
            std::wstring_view m_token;
            std::wstring_view m_flag;
            std::optional<std::wstring_view> m_inlineValue;
        };

        // Tokenizes CLI arguments into `outFlags`. Returns false if help was requested.
        bool TokenizeFlags(const std::vector<std::wstring>& args, ParsedCliFlags& flags)
        {
            CliArgReader reader(args);
            while (reader.HasNext())
            {
                reader.Advance();
                const std::wstring_view token = reader.RawToken();
                if (token == L"--help" || token == L"-h" || token == L"/?")
                {
                    return false;
                }

                const std::wstring_view flag = reader.Flag();

                if (flag == L"--export-movie")
                {
                    flags.exportMovie = true;
                    reader.ReadOptionalOutputPath(L"--export-movie", flags.outputPath);
                }
                else if (flag == L"--export-image")
                {
                    flags.exportImage = true;
                    reader.ReadOptionalOutputPath(L"--export-image", flags.outputPath);
                }
                else if (flag == L"-o" || flag == L"--output")
                {
                    const auto val = reader.ReadRequiredString("--output");
                    if (!flags.outputPath.empty())
                    {
                        throw CliParseError{ L"Output path specified more than once." };
                    }
                    flags.outputPath.assign(val);
                }
                else if (flag == L"--config")
                {
                    flags.configPath = std::wstring(reader.ReadRequiredString("--config"));
                }
                else if (flag == L"--fractal")
                {
                    std::string ascii;
                    const auto val = reader.ReadRequiredString("--fractal");
                    FractalType ft = FractalType::Mandelbrot;
                    std::optional<bool> impJulia;
                    if (!detail::TryWideToAscii(val, ascii) || !detail::TryParseFractalType(ascii, ft, impJulia))
                    {
                        throw CliParseError{ L"Unknown fractal type: " + std::wstring(val) };
                    }
                    flags.fractalType = ft;
                    flags.fractalImpliedJulia = impJulia;
                }
                else if (flag == L"--bookmark")
                {
                    flags.bookmarkName = std::wstring(reader.ReadRequiredString("--bookmark"));
                }
                else if (flag == L"--center-x")
                {
                    flags.centerX = reader.ReadBigFloat("--center-x", L"Invalid --center-x coordinate: ");
                }
                else if (flag == L"--center-y")
                {
                    flags.centerY = reader.ReadBigFloat("--center-y", L"Invalid --center-y coordinate: ");
                }
                else if (flag == L"--target-x")
                {
                    flags.targetX = reader.ReadBigFloat("--target-x", L"Invalid --target-x coordinate: ");
                }
                else if (flag == L"--target-y")
                {
                    flags.targetY = reader.ReadBigFloat("--target-y", L"Invalid --target-y coordinate: ");
                }
                else if (flag == L"--start-zoom" || flag == L"--zoom")
                {
                    flags.startZoom = reader.ReadBoundDouble(
                        "--start-zoom", FractalEngine::MinZoom, FractalEngine::MaxZoom, L"Invalid --start-zoom value: ");
                }
                else if (flag == L"--end-zoom")
                {
                    flags.endZoom = reader.ReadBoundDouble(
                        "--end-zoom", FractalEngine::MinZoom, FractalEngine::MaxZoom, L"Invalid --end-zoom value: ");
                }
                else if (flag == L"--direction")
                {
                    const auto val = reader.ReadRequiredString("--direction");
                    const std::string key = detail::NormalizeToken(val);
                    if (key == "in") flags.zoomInDirection = true;
                    else if (key == "out") flags.zoomInDirection = false;
                    else throw CliParseError{ L"Invalid --direction (expected 'in' or 'out'): " + std::wstring(val) };
                }
                else if (flag == L"--zoom-speed")
                {
                    flags.zoomSpeed = reader.ReadBoundDouble(
                        "--zoom-speed", MinMovieZoomSpeed, MaxMovieZoomSpeed, L"Invalid --zoom-speed (expected 0.2 to 5.0): ");
                }
                else if (flag == L"--auto-target")
                {
                    reader.RequireNoValue();
                    flags.autoTarget = true;
                }
                else if (flag == L"--no-auto-target")
                {
                    reader.RequireNoValue();
                    flags.autoTarget = false;
                }
                else if (flag == L"--seed")
                {
                    uint64_t v = 0;
                    const auto val = reader.ReadRequiredString("--seed");
                    if (!TryParseUint64(val, v))
                    {
                        throw CliParseError{ L"Invalid --seed (expected unsigned 64-bit integer): " + std::wstring(val) };
                    }
                    flags.seed = v;
                }
                else if (flag == L"--resolution")
                {
                    int w = 0, h = 0;
                    const auto val = reader.ReadRequiredString("--resolution");
                    if (!TryParseResolution(val, w, h))
                    {
                        throw CliParseError{
                            L"Invalid --resolution (use 720p, 1080p, 1440p, 4k, 8k, 16k, or WxH up to 16384): " + std::wstring(val)
                        };
                    }
                    flags.resWidth = w;
                    flags.resHeight = h;
                    flags.resolutionOrder = ++flags.argOrder;
                }
                else if (flag == L"--width")
                {
                    flags.overrideWidth = reader.ReadBoundInt(
                        "--width", 1, MaxStillImageDimension, L"Invalid --width (expected 1..16384): ");
                    flags.widthOrder = ++flags.argOrder;
                }
                else if (flag == L"--height")
                {
                    flags.overrideHeight = reader.ReadBoundInt(
                        "--height", 1, MaxStillImageDimension, L"Invalid --height (expected 1..16384): ");
                    flags.heightOrder = ++flags.argOrder;
                }
                else if (flag == L"--fps")
                {
                    flags.fps = reader.ReadBoundInt(
                        "--fps", MinConsoleFps, MaxConsoleFps, L"Invalid --fps (expected 1..60): ");
                }
                else if (flag == L"--duration")
                {
                    flags.duration = reader.ReadBoundInt(
                        "--duration", 1, 3600, L"Invalid --duration (expected whole seconds 1..3600): ");
                }
                else if (flag == L"--codec")
                {
                    MovieCodec c = MovieCodec::H264;
                    const auto val = reader.ReadRequiredString("--codec");
                    if (!TryParseCodec(val, c))
                    {
                        throw CliParseError{ L"Invalid --codec (expected h264 or hevc): " + std::wstring(val) };
                    }
                    flags.codec = c;
                }
                else if (flag == L"--motion-smoothing")
                {
                    reader.RequireNoValue();
                    flags.motionSmoothing = true;
                }
                else if (flag == L"--no-motion-smoothing")
                {
                    reader.RequireNoValue();
                    flags.motionSmoothing = false;
                }
                else if (flag == L"--iterations" || flag == L"--max-iterations")
                {
                    flags.iterations = reader.ReadBoundInt(
                        "--iterations", 1, std::numeric_limits<int>::max(),
                        L"Invalid --iterations (expected positive integer): ");
                }
                else if (flag == L"--auto-iterations")
                {
                    reader.RequireNoValue();
                    flags.autoIterations = true;
                }
                else if (flag == L"--no-auto-iterations")
                {
                    reader.RequireNoValue();
                    flags.autoIterations = false;
                }
                else if (flag == L"--smooth")
                {
                    reader.RequireNoValue();
                    flags.smooth = true;
                }
                else if (flag == L"--no-smooth")
                {
                    reader.RequireNoValue();
                    flags.smooth = false;
                }
                else if (flag == L"--coloring" || flag == L"--coloring-mode")
                {
                    std::string ascii;
                    const auto val = reader.ReadRequiredString("--coloring");
                    ColoringMode mode = ColoringMode::EscapeTime;
                    if (!detail::TryWideToAscii(val, ascii) || !detail::TryParseColoringMode(ascii, mode))
                    {
                        throw CliParseError{
                            L"Unknown --coloring style (expected escape-time, stripe, trap-point, trap-cross, trap-ring, or dem): " + std::wstring(val)
                        };
                    }
                    flags.coloringMode = mode;
                }
                else if (flag == L"--interior" || flag == L"--interior-coloring" || flag == L"--interior-mode")
                {
                    std::string ascii;
                    const auto val = reader.ReadRequiredString("--interior");
                    InteriorColoringMode mode = InteriorColoringMode::Solid;
                    if (!detail::TryWideToAscii(val, ascii) || !detail::TryParseInteriorColoringMode(ascii, mode))
                    {
                        throw CliParseError{
                            L"Unknown --interior style (expected solid, atom-domain, min-z, or interior-distance): " + std::wstring(val)
                        };
                    }
                    flags.interiorColoringMode = mode;
                }
                else if (flag == L"--gpu")
                {
                    reader.RequireNoValue();
                    flags.useGpu = true;
                }
                else if (flag == L"--no-gpu" || flag == L"--cpu")
                {
                    reader.RequireNoValue();
                    flags.useGpu = false;
                }
                else if (flag == L"--theme")
                {
                    std::string ascii;
                    const auto val = reader.ReadRequiredString("--theme");
                    PresetTheme preset = PresetTheme::ElectricBlue;
                    if (!detail::TryWideToAscii(val, ascii) || !detail::TryParsePresetTheme(ascii, preset) || preset == PresetTheme::Custom)
                    {
                        throw CliParseError{ L"Unknown color theme: " + std::wstring(val) };
                    }
                    flags.themePreset = preset;
                    flags.themeOrder = ++flags.argOrder;
                }
                else if (flag == L"--palette-file" || flag == L"--palette")
                {
                    flags.paletteFilePath = std::wstring(reader.ReadRequiredString("--palette-file"));
                    flags.paletteFileOrder = ++flags.argOrder;
                }
                else if (flag == L"--interpolation")
                {
                    std::string ascii;
                    const auto val = reader.ReadRequiredString("--interpolation");
                    GradientInterpolation mode = GradientInterpolation::Srgb;
                    if (!detail::TryWideToAscii(val, ascii) || !detail::TryParseGradientInterpolation(ascii, mode))
                    {
                        throw CliParseError{
                            L"Unknown --interpolation mode (expected srgb, oklab, or oklch): " + std::wstring(val)
                        };
                    }
                    flags.interpolation = mode;
                }
                else if (flag == L"--frequency")
                {
                    flags.frequency = reader.ReadPositiveFloat(
                        "--frequency", L"Invalid --frequency (expected positive number): ");
                }
                else if (flag == L"--phase")
                {
                    flags.phase = reader.ReadFiniteFloat(
                        "--phase", L"Invalid --phase (expected finite number): ");
                }
                else if (flag == L"--cycle-speed")
                {
                    flags.cycleSpeed = reader.ReadBoundFloat(
                        "--cycle-speed", MinMovieCycleSpeed, MaxMovieCycleSpeed,
                        L"Invalid --cycle-speed (expected -5.0..5.0 cycles/sec): ");
                }
                else if (flag == L"--invert")
                {
                    reader.RequireNoValue();
                    flags.invert = true;
                }
                else if (flag == L"--no-invert")
                {
                    reader.RequireNoValue();
                    flags.invert = false;
                }
                else if (flag == L"--interior-color")
                {
                    std::string ascii;
                    uint32_t color = 0;
                    const auto val = reader.ReadRequiredString("--interior-color");
                    if (!detail::TryWideToAscii(val, ascii) || !detail::TryParseColor(ascii, color))
                    {
                        throw CliParseError{
                            L"Invalid --interior-color (use #RRGGBB, #AARRGGBB, or 0xAARRGGBB): " + std::wstring(val)
                        };
                    }
                    flags.interiorColor = color;
                }
                else if (flag == L"--histogram" || flag == L"--auto-contrast")
                {
                    reader.RequireNoValue();
                    flags.histogramEqualize = true;
                }
                else if (flag == L"--no-histogram")
                {
                    reader.RequireNoValue();
                    flags.histogramEqualize = false;
                }
                else if (flag == L"--lighting" || flag == L"--3d-lighting")
                {
                    reader.RequireNoValue();
                    flags.lightingEnabled = true;
                }
                else if (flag == L"--no-lighting")
                {
                    reader.RequireNoValue();
                    flags.lightingEnabled = false;
                }
                else if (flag == L"--light-azimuth")
                {
                    flags.lightAzimuth = reader.ReadFiniteFloat(
                        "--light-azimuth", L"Invalid --light-azimuth (expected finite degrees): ");
                }
                else if (flag == L"--light-elevation")
                {
                    flags.lightElevation = reader.ReadBoundFloat(
                        "--light-elevation",
                        DirectionalLightingParams::MinElevationDeg,
                        DirectionalLightingParams::MaxElevationDeg,
                        L"Invalid --light-elevation (expected 5..85 degrees): ");
                }
                else if (flag == L"--light-strength")
                {
                    flags.lightStrength = reader.ReadBoundFloat(
                        "--light-strength",
                        DirectionalLightingParams::MinStrength,
                        DirectionalLightingParams::MaxStrength,
                        L"Invalid --light-strength (expected 0..2.5): ");
                }
                else if (flag == L"--julia")
                {
                    const auto val = reader.ReadRequiredString("--julia");
                    const size_t comma = val.find(L',');
                    if (comma == std::wstring_view::npos || val.find(L',', comma + 1) != std::wstring_view::npos)
                    {
                        throw CliParseError{ L"Invalid --julia parameter (expected x,y): " + std::wstring(val) };
                    }
                    BigFloat jx, jy;
                    if (!BigFloat::TryParse(val.substr(0, comma), jx) || !BigFloat::TryParse(val.substr(comma + 1), jy) ||
                        !std::isfinite(jx.ToDouble()) || !std::isfinite(jy.ToDouble()))
                    {
                        throw CliParseError{ L"Invalid --julia coordinates: " + std::wstring(val) };
                    }
                    flags.juliaX = jx;
                    flags.juliaY = jy;
                    flags.juliaRequested = true;
                }
                else if (flag == L"--julia-x")
                {
                    flags.juliaX = reader.ReadBigFloat("--julia-x", L"Invalid --julia-x coordinate: ");
                    flags.juliaRequested = true;
                }
                else if (flag == L"--julia-y")
                {
                    flags.juliaY = reader.ReadBigFloat("--julia-y", L"Invalid --julia-y coordinate: ");
                    flags.juliaRequested = true;
                }
                else if (flag == L"--ascii" || flag == L"--console")
                {
                    reader.RequireNoValue();
                    flags.ascii = true;
                }
                else if (flag == L"--auto-zoom")
                {
                    reader.RequireNoValue();
                    flags.asciiAutoZoom = true;
                }
                else if (flag == L"--no-auto-zoom")
                {
                    reader.RequireNoValue();
                    flags.asciiAutoZoom = false;
                }
                else if (flag == L"--once")
                {
                    reader.RequireNoValue();
                    flags.asciiOnce = true;
                }
                else if (flag == L"--frames")
                {
                    flags.asciiFrames = reader.ReadBoundInt(
                        "--frames", 1, 1000000, L"Invalid --frames (expected 1..1000000): ");
                }
                else if (flag == L"--cols")
                {
                    flags.asciiCols = reader.ReadBoundInt(
                        "--cols", MinConsoleCols, MaxConsoleCols, L"Invalid --cols (expected 10..512): ");
                }
                else if (flag == L"--rows")
                {
                    flags.asciiRows = reader.ReadBoundInt(
                        "--rows", MinConsoleRows, MaxConsoleRows, L"Invalid --rows (expected 5..256): ");
                }
                else if (flag == L"--char-aspect")
                {
                    flags.asciiCharAspect = reader.ReadBoundDouble(
                        "--char-aspect", MinConsoleCharAspect, MaxConsoleCharAspect,
                        L"Invalid --char-aspect (expected 0.5..4.0): ");
                }
                else if (flag == L"--charset")
                {
                    const auto val = reader.ReadRequiredString("--charset");
                    AsciiCharsetPreset preset = AsciiCharsetPreset::Standard;
                    std::string custom;
                    if (!TryParseAsciiCharset(val, preset, custom))
                    {
                        throw CliParseError{
                            L"Invalid --charset (use standard, dense, detailed, simple, or >= 2 printable ASCII characters): " + std::wstring(val)
                        };
                    }
                    flags.asciiCharsetPreset = preset;
                    flags.asciiCustomCharset = std::move(custom);
                }
                else if (flag == L"--color")
                {
                    const auto val = reader.ReadRequiredString("--color");
                    AsciiColorMode mode = AsciiColorMode::Auto;
                    if (!TryParseAsciiColorMode(val, mode))
                    {
                        throw CliParseError{
                            L"Invalid --color (expected auto, truecolor, 256, or none): " + std::wstring(val)
                        };
                    }
                    flags.asciiColorMode = mode;
                }
                else if (flag == L"--no-color")
                {
                    reader.RequireNoValue();
                    flags.asciiColorMode = AsciiColorMode::None;
                }
                else if (flag == L"--hud")
                {
                    reader.RequireNoValue();
                    flags.asciiHud = true;
                }
                else if (flag == L"--no-hud")
                {
                    reader.RequireNoValue();
                    flags.asciiHud = false;
                }
                else if (flag == L"--audio")
                {
                    flags.audioPath = std::wstring(reader.ReadRequiredString("--audio"));
                }
                else if (flag == L"--audio-offset")
                {
                    flags.audioOffset = reader.ReadBoundDouble(
                        "--audio-offset", 0.0, 86400.0,
                        L"Invalid --audio-offset (expected >= 0 seconds): ");
                }
                else if (flag == L"--audio-preset")
                {
                    const auto val = reader.ReadRequiredString("--audio-preset");
                    AudioReactivityPreset preset = AudioReactivityPreset::BeatPulse;
                    if (!TryParseAudioPreset(val, preset) || preset == AudioReactivityPreset::Custom)
                    {
                        throw CliParseError{
                            L"Invalid --audio-preset (expected beat-pulse, ambient, relief-sculpt, or julia-dance): " + std::wstring(val)
                        };
                    }
                    flags.audioPreset = preset;
                }
                else if (flag == L"--audio-sensitivity")
                {
                    flags.audioSensitivity = reader.ReadBoundFloat(
                        "--audio-sensitivity",
                        AudioReactivitySettings::MinSensitivity,
                        AudioReactivitySettings::MaxSensitivity,
                        L"Invalid --audio-sensitivity (expected 0.1..3.0): ");
                }
                else if (flag == L"--audio-smoothing")
                {
                    flags.audioSmoothing = reader.ReadBoundFloat(
                        "--audio-smoothing",
                        AudioReactivitySettings::MinSmoothing,
                        AudioReactivitySettings::MaxSmoothing,
                        L"Invalid --audio-smoothing (expected 0.0..0.92): ");
                }
                else if (flag == L"--audio-no-react")
                {
                    reader.RequireNoValue();
                    flags.audioNoReact = true;
                }
                else if (flag == L"--audio-no-mux")
                {
                    reader.RequireNoValue();
                    flags.audioNoMux = true;
                }
                else if (flag == L"--match-audio-duration")
                {
                    reader.RequireNoValue();
                    flags.matchAudioDuration = true;
                }
                else if (flag == L"-q" || flag == L"--quiet")
                {
                    reader.RequireNoValue();
                    flags.quiet = true;
                }
                else
                {
                    throw CliParseError{ L"Unknown command-line argument: " + std::wstring(token) };
                }
            }
            return true;
        }

        void ValidateFlagCombinations(const ParsedCliFlags& flags)
        {
            const int modeCount =
                (flags.exportMovie ? 1 : 0) +
                (flags.exportImage ? 1 : 0) +
                (flags.ascii ? 1 : 0);
            if (modeCount > 1)
            {
                throw CliParseError{ L"Cannot combine --export-movie, --export-image, and --ascii." };
            }
            if (modeCount == 0)
            {
                throw CliParseError{
                    L"CLI options require --export-movie <output.mp4>, --export-image <output.png>, or --ascii."
                };
            }

            if (flags.exportMovie)
            {
                if (flags.HasAsciiOnlyFlag())
                {
                    throw CliParseError{ L"Console ASCII options cannot be combined with --export-movie." };
                }
                if (flags.outputPath.empty())
                {
                    throw CliParseError{ L"Missing output file path for --export-movie." };
                }
                const int movieW = flags.ResolveWidth(1920);
                const int movieH = flags.ResolveHeight(1080);
                if (movieW < 2 || movieW > 7680 || movieH < 2 || movieH > 4320 || (movieW & 1) != 0 || (movieH & 1) != 0)
                {
                    throw CliParseError{
                        L"Invalid resolution for --export-movie (requires even dimensions from 2x2 up to 7680x4320 / 8k; use --export-image for up to 16k)."
                    };
                }
                if (flags.fps && std::find(MovieFrameRates.begin(), MovieFrameRates.end(), *flags.fps) == MovieFrameRates.end())
                {
                    throw CliParseError{ L"Invalid --fps for movie export (expected 24, 25, 30, 48, 50, or 60)." };
                }
                if (flags.endZoom.has_value() && (flags.zoomInDirection.has_value() || flags.zoomSpeed.has_value()))
                {
                    throw CliParseError{ L"Cannot combine --end-zoom with --direction or --zoom-speed." };
                }
                if (flags.autoTarget.value_or(false) && (flags.targetX.has_value() || flags.targetY.has_value()))
                {
                    throw CliParseError{ L"Cannot combine --auto-target with explicit --target-x or --target-y." };
                }
                if (flags.HasAudioFlag() && !flags.audioPath.has_value())
                {
                    throw CliParseError{ L"Audio reactivity/soundtrack options require --audio <file>." };
                }
                if (flags.audioNoReact && flags.audioNoMux)
                {
                    throw CliParseError{ L"Cannot combine --audio-no-react with --audio-no-mux." };
                }
                if (flags.matchAudioDuration && flags.duration.has_value())
                {
                    throw CliParseError{ L"Cannot combine --match-audio-duration with --duration." };
                }
                return;
            }

            if (flags.exportImage)
            {
                if (flags.HasAsciiOnlyFlag())
                {
                    throw CliParseError{ L"Console ASCII options cannot be combined with --export-image." };
                }
                if (flags.HasAudioFlag())
                {
                    throw CliParseError{ L"Audio soundtrack options (--audio, --audio-preset, ...) are only supported with --export-movie." };
                }
                if (flags.HasMovieOrMotionFlag())
                {
                    throw CliParseError{
                        L"Movie and zoom-motion options (--fps, --duration, --codec, --motion-smoothing, --cycle-speed, --target-x/y, --direction, --zoom-speed, --end-zoom, --auto-target, --seed) cannot be combined with --export-image."
                    };
                }
                if (flags.outputPath.empty())
                {
                    throw CliParseError{ L"Missing output file path for --export-image." };
                }
                const int imgW = flags.ResolveWidth(DefaultStillImageWidth);
                const int imgH = flags.ResolveHeight(DefaultStillImageHeight);
                if (imgW < 1 || imgW > MaxStillImageDimension ||
                    imgH < 1 || imgH > MaxStillImageDimension ||
                    static_cast<uint64_t>(imgW) * static_cast<uint64_t>(imgH) > MaxStillImagePixels)
                {
                    throw CliParseError{
                        L"Invalid resolution for --export-image (max 16384 per side and 151 MP, e.g. 15360x8640 for 16k)."
                    };
                }
                return;
            }

            // Console ASCII mode
            if (flags.HasAudioFlag())
            {
                throw CliParseError{ L"Audio soundtrack options (--audio, --audio-preset, ...) are only supported with --export-movie." };
            }
            if (!flags.outputPath.empty() || flags.resWidth.has_value() || flags.resHeight.has_value() ||
                flags.codec.has_value() || flags.motionSmoothing.has_value() || flags.cycleSpeed.has_value())
            {
                throw CliParseError{
                    L"Export-only options (--output, --resolution, --codec, --motion-smoothing, --cycle-speed) cannot be combined with --ascii."
                };
            }
            if (flags.asciiCols.has_value() && flags.overrideWidth.has_value())
            {
                throw CliParseError{ L"Cannot combine --cols with --width in --ascii mode." };
            }
            if (flags.asciiRows.has_value() && flags.overrideHeight.has_value())
            {
                throw CliParseError{ L"Cannot combine --rows with --height in --ascii mode." };
            }
            if (flags.overrideWidth && (*flags.overrideWidth < MinConsoleCols || *flags.overrideWidth > MaxConsoleCols))
            {
                throw CliParseError{ L"Invalid --width for --ascii (expected 10..512 columns)." };
            }
            if (flags.overrideHeight && (*flags.overrideHeight < MinConsoleRows || *flags.overrideHeight > MaxConsoleRows))
            {
                throw CliParseError{ L"Invalid --height for --ascii (expected 5..256 rows)." };
            }
            if (flags.asciiOnce && flags.asciiAutoZoom.value_or(false))
            {
                throw CliParseError{ L"Cannot combine --once with --auto-zoom." };
            }
            if (flags.asciiOnce && flags.asciiFrames.has_value() && *flags.asciiFrames > 1)
            {
                throw CliParseError{ L"Cannot combine --once with --frames > 1." };
            }
            if (flags.asciiOnce && flags.duration.has_value())
            {
                throw CliParseError{ L"Cannot combine --once with --duration." };
            }
            if (flags.asciiOnce && (flags.endZoom.has_value() || flags.autoTarget.value_or(false) ||
                flags.zoomSpeed.has_value() || flags.zoomInDirection.has_value() ||
                flags.targetX.has_value() || flags.targetY.has_value() || flags.seed.has_value()))
            {
                throw CliParseError{
                    L"Cannot combine --once with zoom motion or target flags (--end-zoom, --auto-target, --zoom-speed, --direction, --target-x/y, --seed)."
                };
            }
            if (flags.asciiFrames.has_value() && *flags.asciiFrames == 1 && flags.asciiAutoZoom.value_or(false))
            {
                throw CliParseError{ L"Cannot combine --frames 1 with --auto-zoom." };
            }
            if (flags.autoTarget.value_or(false) && (flags.targetX.has_value() || flags.targetY.has_value()))
            {
                throw CliParseError{ L"Cannot combine --auto-target with explicit --target-x or --target-y." };
            }
            if (flags.autoTarget.value_or(false) && flags.zoomInDirection.has_value() && !*flags.zoomInDirection)
            {
                throw CliParseError{ L"--auto-target requires zooming in." };
            }
        }

        void ResolveSharedViewState(const ParsedCliFlags& flags, MoviePlan& plan)
        {
            bool configLoadedIterations = false;
            bool configWasJulia = false;

            // 1. Optional JSON or exported PNG config file (base view & theme).
            if (flags.configPath)
            {
                std::string contents;
                try
                {
                    contents = LoadViewStateJsonFromFile(std::filesystem::path(*flags.configPath));
                }
                catch (const std::exception& ex)
                {
                    throw CliParseError{ detail::Utf8ToWide(ex.what()) + L" (" + *flags.configPath + L")" };
                }
                ApplyViewStateJson(contents, plan, configLoadedIterations);
                configWasJulia = plan.start.juliaSet;
            }

            // 2. Output dimensions (needed before ResetJuliaView so Julia fits target aspect).
            const double resolvedCharAspect = flags.asciiCharAspect.value_or(DefaultConsoleCharAspect);
            const int resolvedAsciiCols = flags.asciiCols.value_or(flags.overrideWidth.value_or(0));
            const int resolvedAsciiRows = flags.asciiRows.value_or(flags.overrideHeight.value_or(0));
            if (flags.exportMovie)
            {
                plan.width = flags.ResolveWidth(1920);
                plan.height = flags.ResolveHeight(1080);
                plan.start.width = plan.width;
                plan.start.height = plan.height;
            }
            else if (flags.exportImage)
            {
                plan.width = flags.ResolveWidth(DefaultStillImageWidth);
                plan.height = flags.ResolveHeight(DefaultStillImageHeight);
                plan.start.width = plan.width;
                plan.start.height = plan.height;
            }
            else
            {
                const int previewCols = (resolvedAsciiCols > 0) ? resolvedAsciiCols : DefaultConsoleCols;
                const int previewRows = (resolvedAsciiRows > 0) ? resolvedAsciiRows : DefaultConsoleRows;
                plan.start.width = previewCols;
                plan.start.height = ComputeAsciiPixelHeight(previewRows, resolvedCharAspect);
            }

            // 3. Fractal formula selection.
            if (flags.fractalType)
            {
                plan.start.fractalType = *flags.fractalType;
                if (flags.fractalImpliedJulia.has_value())
                {
                    plan.start.juliaSet = *flags.fractalImpliedJulia;
                }
                else
                {
                    // Explicit --fractal clears any juliaSet loaded from --config unless --julia was also passed.
                    if (!flags.juliaRequested) plan.start.juliaSet = false;
                    if (!flags.configPath && !flags.bookmarkName && !flags.juliaRequested)
                    {
                        const auto& bms = GetBookmarks(*flags.fractalType);
                        if (!bms.empty())
                        {
                            plan.start.SetCenter(bms[0].centerX, bms[0].centerY);
                            plan.start.zoom = bms[0].zoom;
                        }
                    }
                }
            }

            // 4. Optional named landmark bookmark.
            if (flags.bookmarkName)
            {
                FractalType bmType = plan.start.fractalType;
                BookmarkLocation bm{};
                if (!TryFindBookmark(*flags.bookmarkName, flags.fractalType, bmType, bm))
                {
                    throw CliParseError{ L"Unknown bookmark: " + *flags.bookmarkName };
                }
                plan.start.fractalType = bmType;
                plan.start.SetCenter(bm.centerX, bm.centerY);
                plan.start.zoom = bm.zoom;
                plan.start.maxIterations = bm.maxIterations;
                if (!flags.juliaRequested) plan.start.juliaSet = false;
            }

            // 5. Explicit Julia configuration.
            if (flags.juliaRequested || plan.start.juliaSet)
            {
                if (!SupportsJuliaCompanion(plan.start.fractalType))
                {
                    throw CliParseError{ L"Julia mode is only supported for Mandelbrot and Burning Ship." };
                }
                if (flags.juliaRequested || (flags.fractalImpliedJulia && *flags.fractalImpliedJulia))
                {
                    plan.start.juliaSet = true;
                    if (flags.juliaX) plan.start.juliaX = *flags.juliaX;
                    if (flags.juliaY) plan.start.juliaY = *flags.juliaY;
                    if (!configWasJulia)
                    {
                        ResetJuliaView(plan.start);
                    }
                }
            }

            // 6. Explicit camera coordinates & view overrides.
            if (flags.centerX || flags.centerY)
            {
                plan.start.SetCenter(
                    flags.centerX.value_or(plan.start.hpCenterX),
                    flags.centerY.value_or(plan.start.hpCenterY));
            }
            if (flags.startZoom) plan.start.zoom = *flags.startZoom;
            if (flags.smooth) plan.start.smooth = *flags.smooth;
            if (flags.coloringMode) plan.start.coloringMode = *flags.coloringMode;
            if (flags.interiorColoringMode) plan.start.interiorColoringMode = *flags.interiorColoringMode;

            // 7. Color & theme overrides.
            const bool applyPaletteFile = flags.paletteFilePath &&
                (!flags.themePreset || flags.paletteFileOrder >= flags.themeOrder);
            if (flags.themePreset && !applyPaletteFile)
            {
                plan.palette.theme.SetPreset(*flags.themePreset);
            }
            else if (applyPaletteFile)
            {
                try
                {
                    const std::filesystem::path palPath(*flags.paletteFilePath);
                    std::wstring ext = palPath.extension().wstring();
                    for (wchar_t& wc : ext) wc = static_cast<wchar_t>(std::towlower(wc));
                    if (ext == L".json")
                    {
                        std::ifstream in(palPath, std::ios::binary);
                        if (!in) throw std::runtime_error("Cannot open palette JSON file.");
                        in.seekg(0, std::ios::end);
                        const std::streamoff sz = in.tellg();
                        if (sz <= 0 || static_cast<uint64_t>(sz) > static_cast<uint64_t>(kMaxUserLibraryFileBytes))
                            throw std::invalid_argument("Palette JSON file is empty or too large.");
                        std::string bytes(static_cast<size_t>(sz), '\0');
                        in.seekg(0, std::ios::beg);
                        if (!in.read(bytes.data(), static_cast<std::streamsize>(sz)))
                            throw std::runtime_error("Failed reading palette JSON file.");
                        const auto parsedPals = UserLibraryStore::ParsePalettesJson(bytes);
                        if (parsedPals.empty())
                            throw std::invalid_argument("No palettes found in JSON file.");
                        plan.palette.theme.SetInterpolation(parsedPals[0].interpolation);
                        plan.palette.theme.SetStops(parsedPals[0].stops);
                    }
                    else
                    {
                        const auto parsedPals = LoadExternalPalettesFromFile(palPath);
                        if (parsedPals.empty())
                            throw std::invalid_argument("No palettes found in external palette file.");
                        plan.palette.theme.SetInterpolation(parsedPals[0].interpolation);
                        plan.palette.theme.SetStops(parsedPals[0].stops);
                    }
                }
                catch (const std::exception& ex)
                {
                    throw CliParseError{ detail::Utf8ToWide(ex.what()) + L" (" + *flags.paletteFilePath + L")" };
                }
            }
            if (flags.interpolation) plan.palette.theme.SetInterpolation(*flags.interpolation);
            if (flags.frequency) plan.palette.frequency = *flags.frequency;
            if (flags.phase) plan.palette.phaseOffset = *flags.phase;
            if (flags.invert) plan.palette.invert = *flags.invert;
            if (flags.interiorColor) plan.palette.interiorColor = *flags.interiorColor;
            if (flags.histogramEqualize) plan.palette.histogramEqualize = *flags.histogramEqualize;
            if (flags.lightAzimuth) plan.palette.lighting.azimuthDeg = *flags.lightAzimuth;
            if (flags.lightElevation) plan.palette.lighting.elevationDeg = *flags.lightElevation;
            if (flags.lightStrength) plan.palette.lighting.strength = *flags.lightStrength;
            if (flags.lightingEnabled)
            {
                plan.palette.lighting.enabled = *flags.lightingEnabled;
            }
            else if (flags.lightAzimuth || flags.lightElevation || flags.lightStrength)
            {
                plan.palette.lighting.enabled = true;
            }

            // 8. Rendering overrides.
            if (flags.useGpu) plan.useGpu = *flags.useGpu;

            // 9. Iteration budget & auto-scaling.
            if (flags.autoIterations)
            {
                plan.autoScaleIterations = *flags.autoIterations;
            }
            else if (flags.iterations || configLoadedIterations)
            {
                plan.autoScaleIterations = false;
            }
            else
            {
                plan.autoScaleIterations = true;
            }

            if (flags.iterations)
            {
                plan.baseIterations = *flags.iterations;
                plan.start.maxIterations = *flags.iterations;
            }
            else if (configLoadedIterations || flags.bookmarkName)
            {
                plan.baseIterations = plan.start.maxIterations;
            }
            else
            {
                plan.baseIterations = 500;
                plan.start.maxIterations = 500;
            }

            if (plan.autoScaleIterations)
            {
                plan.start.maxIterations = RecommendMaxIterations(
                    plan.start.zoom, plan.start.fractalType, plan.baseIterations);
            }
        }

        CliParseResult BuildImageOptions(const ParsedCliFlags& flags, const MoviePlan& sharedPlan)
        {
            ImagePlan imagePlan;
            imagePlan.view = sharedPlan.start;
            imagePlan.width = sharedPlan.width;
            imagePlan.height = sharedPlan.height;
            imagePlan.palette = sharedPlan.palette;
            imagePlan.useGpu = sharedPlan.useGpu;
            imagePlan.Validate();

            CliParseResult result;
            result.action = CliAction::ExportImage;
            result.imageOptions.plan = std::move(imagePlan);
            result.imageOptions.outputPath = flags.outputPath;
            result.imageOptions.quiet = flags.quiet;
            return result;
        }

        CliParseResult BuildConsoleAsciiOptions(const ParsedCliFlags& flags, const MoviePlan& sharedPlan)
        {
            ConsoleAsciiOptions consoleOpts;
            consoleOpts.start = sharedPlan.start;
            consoleOpts.palette = sharedPlan.palette;

            consoleOpts.cols = flags.asciiCols.value_or(flags.overrideWidth.value_or(0));
            consoleOpts.rows = flags.asciiRows.value_or(flags.overrideHeight.value_or(0));
            consoleOpts.charAspect = flags.asciiCharAspect.value_or(DefaultConsoleCharAspect);
            if (flags.asciiCharsetPreset)
            {
                consoleOpts.charsetPreset = *flags.asciiCharsetPreset;
                consoleOpts.customCharset = flags.asciiCustomCharset;
            }
            if (flags.asciiColorMode)
            {
                consoleOpts.colorMode = *flags.asciiColorMode;
            }
            consoleOpts.showHud = flags.asciiHud.value_or(true) && !flags.quiet;
            consoleOpts.quiet = flags.quiet;

            consoleOpts.autoScaleIterations = sharedPlan.autoScaleIterations;
            consoleOpts.baseIterations = sharedPlan.baseIterations;
            consoleOpts.useGpu = flags.useGpu.value_or(false);
            consoleOpts.fps = flags.fps.value_or(DefaultConsoleFps);
            consoleOpts.maxDurationSeconds = flags.duration.value_or(0);
            consoleOpts.maxFrames = flags.asciiFrames.value_or(0);
            consoleOpts.once = flags.asciiOnce;
            consoleOpts.zoomSpeed = flags.zoomSpeed.value_or(1.0);
            consoleOpts.endZoom = flags.endZoom;

            if (flags.endZoom.has_value())
            {
                if (flags.zoomInDirection.has_value())
                {
                    if (*flags.zoomInDirection && *flags.endZoom < consoleOpts.start.zoom)
                    {
                        throw CliParseError{ L"--end-zoom must be >= --start-zoom when --direction is 'in'." };
                    }
                    if (!*flags.zoomInDirection && *flags.endZoom > consoleOpts.start.zoom)
                    {
                        throw CliParseError{ L"--end-zoom must be <= --start-zoom when --direction is 'out'." };
                    }
                    consoleOpts.zoomIn = *flags.zoomInDirection;
                }
                else
                {
                    consoleOpts.zoomIn = (*flags.endZoom >= consoleOpts.start.zoom);
                }
            }
            else
            {
                consoleOpts.zoomIn = flags.zoomInDirection.value_or(true);
            }

            consoleOpts.autoTarget = flags.autoTarget.value_or(false);
            if (consoleOpts.autoTarget)
            {
                if (consoleOpts.start.juliaSet)
                {
                    throw CliParseError{ L"--auto-target is not supported in Julia mode." };
                }
                if (!consoleOpts.zoomIn || (consoleOpts.endZoom.has_value() && *consoleOpts.endZoom <= consoleOpts.start.zoom))
                {
                    throw CliParseError{ L"--auto-target requires zooming in." };
                }
                consoleOpts.targetX = consoleOpts.start.hpCenterX;
                consoleOpts.targetY = consoleOpts.start.hpCenterY;
                consoleOpts.targetSeed = flags.seed.value_or(0);
            }
            else
            {
                consoleOpts.targetX = flags.targetX.value_or(consoleOpts.start.hpCenterX);
                consoleOpts.targetY = flags.targetY.value_or(consoleOpts.start.hpCenterY);
            }

            if (flags.asciiAutoZoom.has_value())
            {
                consoleOpts.autoZoom = *flags.asciiAutoZoom;
            }
            else if (consoleOpts.once || consoleOpts.maxFrames == 1)
            {
                consoleOpts.autoZoom = false;
            }
            else if (consoleOpts.autoTarget || consoleOpts.endZoom.has_value() ||
                     consoleOpts.maxDurationSeconds > 0 || consoleOpts.maxFrames > 1)
            {
                consoleOpts.autoZoom = true;
            }
            else
            {
                consoleOpts.autoZoom = false;
            }

            consoleOpts.Validate();
            CliParseResult result;
            result.action = CliAction::ConsoleAscii;
            result.consoleOptions = std::move(consoleOpts);
            return result;
        }

        CliParseResult BuildMovieOptions(const ParsedCliFlags& flags, MoviePlan plan)
        {
            if (flags.fps) plan.fps = *flags.fps;
            if (flags.duration) plan.seconds = *flags.duration;
            if (flags.codec) plan.codec = *flags.codec;
            if (flags.motionSmoothing) plan.motionSmoothing = *flags.motionSmoothing;
            if (flags.cycleSpeed) plan.cycleSpeed = *flags.cycleSpeed;

            if (flags.audioPath)
            {
                plan.audioPath = *flags.audioPath;
                plan.audioStartOffsetSeconds = flags.audioOffset.value_or(0.0);
                plan.audioReactEnabled = !flags.audioNoReact;
                plan.audioMuxEnabled = !flags.audioNoMux;
                plan.audioReactivity = AudioReactivitySettings::FromPreset(
                    flags.audioPreset.value_or(AudioReactivityPreset::BeatPulse));
                if (flags.audioSensitivity) plan.audioReactivity.sensitivity = *flags.audioSensitivity;
                if (flags.audioSmoothing) plan.audioReactivity.smoothing = *flags.audioSmoothing;
                plan.audioReactivity.Sanitize();

                if (flags.matchAudioDuration)
                {
                    const double totalDur = ProbeAudioTrackDuration(plan.audioPath);
                    const double remaining = totalDur - plan.audioStartOffsetSeconds;
                    if (!std::isfinite(remaining) || remaining < 0.5)
                    {
                        throw CliParseError{
                            L"Could not determine remaining audio duration for --match-audio-duration: " + plan.audioPath
                        };
                    }
                    plan.seconds = std::clamp(static_cast<int>(std::ceil(remaining)), 1, 3600);
                }
            }

            if (flags.endZoom)
            {
                plan.endZoom = *flags.endZoom;
            }
            else
            {
                plan.SetZoomMotion(flags.zoomInDirection.value_or(true), flags.zoomSpeed.value_or(1.0));
            }

            plan.autoRetarget = flags.autoTarget.value_or(false);
            if (plan.autoRetarget)
            {
                plan.targetX = plan.start.hpCenterX;
                plan.targetY = plan.start.hpCenterY;
                if (flags.seed)
                {
                    plan.targetSeed = *flags.seed;
                }
                else
                {
                    std::random_device rd;
                    const uint64_t generated = (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
                    plan.targetSeed = (generated == 0) ? 1ULL : generated;
                }
            }
            else
            {
                plan.targetX = flags.targetX.value_or(plan.start.hpCenterX);
                plan.targetY = flags.targetY.value_or(plan.start.hpCenterY);
            }

            plan.ValidateForEncoding();

            CliParseResult result;
            result.action = CliAction::ExportMovie;
            result.options.plan = std::move(plan);
            result.options.outputPath = flags.outputPath;
            result.options.quiet = flags.quiet;
            return result;
        }
    }

    void ApplyViewStateJson(const std::string& jsonUtf8, MoviePlan& plan, bool& outLoadedIterations)
    {
        ViewState state{ plan.start, plan.palette };
        ApplyViewStateJson(jsonUtf8, state, outLoadedIterations);
        plan.start = std::move(state.config);
        plan.palette = std::move(state.palette);
        if (outLoadedIterations)
        {
            plan.baseIterations = plan.start.maxIterations;
        }
    }

    CliParseResult ParseMovieCli(const std::vector<std::wstring>& args)
    {
        CliParseResult result;
        if (args.empty())
        {
            result.action = CliAction::LaunchGui;
            return result;
        }

        auto fail = [](std::wstring message) -> CliParseResult
        {
            CliParseResult err;
            err.action = CliAction::Error;
            err.errorMessage = std::move(message);
            return err;
        };

        try
        {
            ParsedCliFlags flags;
            if (!TokenizeFlags(args, flags))
            {
                result.action = CliAction::ShowHelp;
                return result;
            }

            ValidateFlagCombinations(flags);

            MoviePlan sharedPlan;
            ResolveSharedViewState(flags, sharedPlan);

            if (flags.exportImage)
            {
                return BuildImageOptions(flags, sharedPlan);
            }
            if (flags.ascii)
            {
                return BuildConsoleAsciiOptions(flags, sharedPlan);
            }
            return BuildMovieOptions(flags, std::move(sharedPlan));
        }
        catch (const CliParseError& e)
        {
            return fail(e.message);
        }
        catch (const std::exception& e)
        {
            return fail(detail::Utf8ToWide(e.what()));
        }
    }
}
