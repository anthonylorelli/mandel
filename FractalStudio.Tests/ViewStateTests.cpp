#include "pch.h"
#include "TestHarness.h"
#include "ViewState.h"
#include "ViewStateJson.h"
#include "SimpleJson.h"
#include "UserLibrary.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace Fractal;

namespace
{
    std::wstring JsonValue(const std::wstring& json, const std::wstring& name)
    {
        const std::wstring key = L"\"" + name + L"\": ";
        const size_t start = json.find(key);
        ASSERT_TRUE(start != std::wstring::npos);
        const size_t valueStart = start + key.size();
        if (json[valueStart] == L'"')
        {
            const size_t end = json.find(L'"', valueStart + 1);
            return json.substr(valueStart + 1, end - valueStart - 1);
        }
        return json.substr(valueStart, json.find_first_of(L",\n}", valueStart) - valueStart);
    }
}

TEST_CASE(ViewState, CoordinatesRetainSubpixelPrecisionAtDeepZoom)
{
    FractalConfig config;
    config.width = 1920;
    config.height = 1080;
    ColorTheme theme;
    for (double zoom : { 1.0, 1e14, 1e40, 1e100, 1e200 })
    {
        config.zoom = zoom;
        const double pixelSpan = 3.0 / zoom / config.width;
        config.SetCenter(BigFloat(-0.75) + BigFloat(pixelSpan * 0.123456789),
            BigFloat(0.125) - BigFloat(pixelSpan * 0.987654321));
        const auto json = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000);
        BigFloat restoredX;
        BigFloat restoredY;
        ASSERT_TRUE(BigFloat::TryParse(JsonValue(json, L"centerX"), restoredX));
        ASSERT_TRUE(BigFloat::TryParse(JsonValue(json, L"centerY"), restoredY));
        ASSERT_LT(std::abs((restoredX - config.hpCenterX).ToDouble()) / pixelSpan, 0.0001);
        ASSERT_LT(std::abs((restoredY - config.hpCenterY).ToDouble()) / pixelSpan, 0.0001);
    }
    ASSERT_EQ(static_cast<size_t>(308), CoordinateDecimalPlaces(FractalEngine::MaxZoom));
}

TEST_CASE(ViewState, CopyIncludesCustomPaletteAndRenderSettings)
{
    FractalConfig config;
    config.zoom = 123456789.12345679;
    config.smooth = false;
    ColorTheme theme;
    theme.SetStops({ { 0.0f, 1, 2, 3 }, { 0.5f, 4, 5, 6 }, { 1.0f, 7, 8, 9 } });
    const auto json = SerializeViewState(config, theme, 0.125f, 0.25f, true, 0xFF123456);

    ASSERT_TRUE(JsonValue(json, L"theme") == L"Custom Palette");
    ASSERT_TRUE(JsonValue(json, L"invert") == L"true");
    ASSERT_TRUE(JsonValue(json, L"smooth") == L"false");
    ASSERT_TRUE(JsonValue(json, L"interiorColor") == std::to_wstring(0xFF123456u));
    ASSERT_TRUE(JsonValue(json, L"width") == std::to_wstring(config.width));
    ASSERT_TRUE(JsonValue(json, L"height") == std::to_wstring(config.height));
    ASSERT_EQ(config.zoom, std::stod(JsonValue(json, L"zoom")));
    ASSERT_TRUE(json.find(L"{\"position\": 0.5, \"r\": 4, \"g\": 5, \"b\": 6}") != std::wstring::npos);
}

TEST_CASE(ViewState, JsonUsesInvariantNumbersRegardlessOfUserLocale)
{
    struct CommaDecimal : std::numpunct<wchar_t>
    {
        wchar_t do_decimal_point() const override { return L','; }
        wchar_t do_thousands_sep() const override { return L'.'; }
        std::string do_grouping() const override { return "\3"; }
    };
    struct RestoreLocale
    {
        std::locale previous = std::locale();
        ~RestoreLocale() { std::locale::global(previous); }
    } restore;
    std::locale::global(std::locale(std::locale::classic(), new CommaDecimal));
    FractalConfig config;
    config.zoom = 1234.5;
    const auto json = SerializeViewState(config, ColorTheme(), 0.125f, 0.25f, false, 0xFF000000);
    ASSERT_TRUE(JsonValue(json, L"zoom") == L"1234.5");
    ASSERT_TRUE(JsonValue(json, L"frequency") == L"0.125");
    ASSERT_TRUE(JsonValue(json, L"phaseOffset") == L"0.25");
    ASSERT_TRUE(JsonValue(json, L"width") == L"1024");
}

TEST_CASE(ViewState, AppThemeDefaultsToSystemAndResolvesLightAndDarkModes)
{
    constexpr auto themes = GetAllAppThemes();
    ASSERT_EQ(static_cast<size_t>(3), themes.size());
    ASSERT_TRUE(themes[0] == AppTheme::System);
    ASSERT_TRUE(themes[1] == AppTheme::Light);
    ASSERT_TRUE(themes[2] == AppTheme::Dark);

    ASSERT_TRUE(std::wstring(GetAppThemeName(AppTheme::System)) == L"System Default");
    ASSERT_TRUE(std::wstring(GetAppThemeName(AppTheme::Light)) == L"Light");
    ASSERT_TRUE(std::wstring(GetAppThemeName(AppTheme::Dark)) == L"Dark");

    // System Default adopts the OS dark/light theme dynamically.
    ASSERT_TRUE(IsDarkAppTheme(AppTheme::System, true));
    ASSERT_TRUE(!IsDarkAppTheme(AppTheme::System, false));

    // Explicit Light / Dark overrides ignore the OS theme.
    ASSERT_TRUE(!IsDarkAppTheme(AppTheme::Light, true));
    ASSERT_TRUE(!IsDarkAppTheme(AppTheme::Light, false));
    ASSERT_TRUE(IsDarkAppTheme(AppTheme::Dark, true));
    ASSERT_TRUE(IsDarkAppTheme(AppTheme::Dark, false));

    // Quick-cycle order covers System -> Light -> Dark -> System.
    ASSERT_TRUE(CycleAppTheme(AppTheme::System) == AppTheme::Light);
    ASSERT_TRUE(CycleAppTheme(AppTheme::Light) == AppTheme::Dark);
    ASSERT_TRUE(CycleAppTheme(AppTheme::Dark) == AppTheme::System);

    // UISettings perceptual background luma check (0.299 R + 0.587 G + 0.114 B < 128).
    ASSERT_TRUE(IsSystemBackgroundDark(0, 0, 0));
    ASSERT_TRUE(IsSystemBackgroundDark(32, 32, 32));
    ASSERT_TRUE(!IsSystemBackgroundDark(255, 255, 255));
    ASSERT_TRUE(!IsSystemBackgroundDark(243, 243, 243));
    // Pure green has higher perceptual luminance than pure red or pure blue at equal intensity.
    ASSERT_FALSE(IsSystemBackgroundDark(0, 230, 0));
    ASSERT_TRUE(IsSystemBackgroundDark(230, 0, 0));
    ASSERT_TRUE(IsSystemBackgroundDark(0, 0, 230));
}

TEST_CASE(ViewState, DirectionalLightingSerializesOnlyWhenEnabled)
{
    FractalConfig config;
    ColorTheme theme;

    const auto offJson = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000);
    ASSERT_TRUE(offJson.find(L"lighting3d") == std::wstring::npos);

    DirectionalLightingParams lit{};
    lit.enabled = true;
    lit.azimuthDeg = 210.0f;
    lit.elevationDeg = 35.0f;
    lit.strength = 1.75f;
    const auto onJson = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000, lit);
    ASSERT_TRUE(JsonValue(onJson, L"lighting3d") == L"true");
    ASSERT_NEAR(210.0, std::stod(JsonValue(onJson, L"lightAzimuth")), 1e-4);
    ASSERT_NEAR(35.0, std::stod(JsonValue(onJson, L"lightElevation")), 1e-4);
    ASSERT_NEAR(1.75, std::stod(JsonValue(onJson, L"lightStrength")), 1e-4);
}

TEST_CASE(ViewState, HistogramEqualizeSerializesOnlyWhenEnabled)
{
    FractalConfig config;
    ColorTheme theme;

    const auto offJson = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000);
    ASSERT_TRUE(offJson.find(L"histogramEqualize") == std::wstring::npos);

    const auto onJson = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000, {}, true);
    ASSERT_TRUE(JsonValue(onJson, L"histogramEqualize") == L"true");
}

TEST_CASE(ViewState, ColoringModeSerializesOnlyWhenNonDefault)
{
    FractalConfig config;
    ColorTheme theme;

    const auto stdJson = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000);
    ASSERT_TRUE(stdJson.find(L"coloringMode") == std::wstring::npos);

    for (ColoringMode mode : { ColoringMode::StripeAverage, ColoringMode::OrbitTrapPoint,
                                ColoringMode::OrbitTrapCross, ColoringMode::OrbitTrapRing,
                                ColoringMode::DistanceEstimate })
    {
        config.coloringMode = mode;
        const auto json = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000);
        ASSERT_TRUE(JsonValue(json, L"coloringMode") == GetColoringModeName(mode));
    }
}

TEST_CASE(ViewState, InteriorColoringModeSerializesOnlyWhenNonDefaultAndRoundTrips)
{
    ViewState defState{};
    ASSERT_TRUE(defState.config.interiorColoringMode == InteriorColoringMode::Solid);
    const auto solidJson = SerializeViewState(defState);
    ASSERT_TRUE(solidJson.find(L"interiorColoringMode") == std::wstring::npos);

    // Legacy JSON without interiorColoringMode defaults cleanly to Solid.
    ViewState legacy{};
    bool legacyIters = false;
    ApplyViewStateJson(R"({"fractalType":"Mandelbrot","centerX":"-0.75","centerY":"0","zoom":1.0})", legacy, legacyIters);
    ASSERT_TRUE(legacy.config.interiorColoringMode == InteriorColoringMode::Solid);

    for (InteriorColoringMode mode : { InteriorColoringMode::AtomDomain,
                                       InteriorColoringMode::MinOrbit,
                                       InteriorColoringMode::InteriorDistance })
    {
        ViewState vs{};
        vs.config.coloringMode = ColoringMode::DistanceEstimate;
        vs.config.interiorColoringMode = mode;
        const auto wideJson = SerializeViewState(vs);
        ASSERT_TRUE(JsonValue(wideJson, L"coloringMode") == GetColoringModeName(ColoringMode::DistanceEstimate));
        ASSERT_TRUE(JsonValue(wideJson, L"interiorColoringMode") == GetInteriorColoringModeName(mode));

        ViewState restored{};
        bool loadedIters = false;
        ApplyViewStateJson(SerializeViewStateUtf8(vs), restored, loadedIters);
        ASSERT_TRUE(restored.config.coloringMode == ColoringMode::DistanceEstimate);
        ASSERT_TRUE(restored.config.interiorColoringMode == mode);
    }

    // Invalid interiorColoringMode string throws std::invalid_argument.
    ViewState bad{};
    bool dummy = false;
    ASSERT_THROWS(
        ApplyViewStateJson(R"({"interiorColoringMode":"unknown-mode"})", bad, dummy),
        std::invalid_argument);
}

TEST_CASE(ViewState, EscapeJsonStringEscapesQuotesBackslashesAndControlChars)
{
    ASSERT_TRUE(EscapeJsonString(L"plain text") == L"plain text");
    ASSERT_TRUE(EscapeJsonString(L"a\"b\\c") == L"a\\\"b\\\\c");
    ASSERT_TRUE(EscapeJsonString(L"\b\f\n\r\t") == L"\\b\\f\\n\\r\\t");
    std::wstring ctrl;
    ctrl.push_back(L'\x01');
    ctrl.push_back(L'\x1f');
    ASSERT_TRUE(EscapeJsonString(ctrl) == L"\\u0001\\u001f");
}

TEST_CASE(ViewState, SerializeViewStateSanitizesNonFiniteInputsAndRoundTrips)
{
    const double qnanD = std::numeric_limits<double>::quiet_NaN();
    const double infD = std::numeric_limits<double>::infinity();
    const float qnanF = std::numeric_limits<float>::quiet_NaN();
    const float infF = std::numeric_limits<float>::infinity();

    ASSERT_EQ(static_cast<size_t>(16), CoordinateDecimalPlaces(qnanD));
    ASSERT_EQ(static_cast<size_t>(16), CoordinateDecimalPlaces(infD));
    ASSERT_EQ(static_cast<size_t>(16), CoordinateDecimalPlaces(-5.0));
    ASSERT_EQ(static_cast<size_t>(16), CoordinateDecimalPlaces(0.0));

    ViewState bad{};
    bad.config.zoom = qnanD;
    bad.config.maxIterations = -5;
    bad.config.hpCenterX = BigFloat::FromMantExp(1.0, 2000); // ToDouble() == +inf
    bad.config.hpCenterY = BigFloat::FromMantExp(-1.0, 2000);
    bad.palette.frequency = infF;
    bad.palette.phaseOffset = qnanF;
    bad.palette.lighting.enabled = true;
    bad.palette.lighting.azimuthDeg = qnanF;
    bad.palette.lighting.elevationDeg = infF;
    bad.palette.lighting.strength = -infF;
    bad.palette.theme.SetStops({ { qnanF, 10, 20, 30 }, { infF, 40, 50, 60 } });

    const std::wstring wideJson = SerializeViewState(bad);
    ASSERT_TRUE(wideJson.find(L"nan") == std::wstring::npos);
    ASSERT_TRUE(wideJson.find(L"NaN") == std::wstring::npos);
    ASSERT_TRUE(wideJson.find(L"inf") == std::wstring::npos);
    ASSERT_TRUE(wideJson.find(L"Inf") == std::wstring::npos);

    std::string utf8Json = detail::WideToAsciiLossy(wideJson);
    ViewState parsed{};
    bool loadedIters = false;
    ApplyViewStateJson(utf8Json, parsed, loadedIters);
    ASSERT_TRUE(loadedIters);
    ASSERT_EQ(1, parsed.config.maxIterations);
    ASSERT_TRUE(std::isfinite(parsed.config.zoom));
    ASSERT_NEAR(1.0, parsed.config.zoom, 1e-9);
    ASSERT_NEAR(0.0, parsed.config.CenterX(), 1e-9);
    ASSERT_NEAR(0.0, parsed.config.CenterY(), 1e-9);
    ASSERT_NEAR(1.0f, parsed.palette.frequency, 1e-6f);
    ASSERT_NEAR(0.0f, parsed.palette.phaseOffset, 1e-6f);
    ASSERT_TRUE(parsed.palette.lighting.enabled);
    ASSERT_NEAR(135.0f, parsed.palette.lighting.azimuthDeg, 1e-4f);
    ASSERT_NEAR(45.0f, parsed.palette.lighting.elevationDeg, 1e-4f);
    ASSERT_NEAR(1.0f, parsed.palette.lighting.strength, 1e-4f);

    // Full valid ViewState round-trip via ApplyViewStateJson(ViewState&)
    ViewState rich{};
    rich.config.fractalType = FractalType::BurningShip;
    rich.config.juliaSet = true;
    rich.config.juliaX = BigFloat("-0.451234567890123456789");
    rich.config.juliaY = BigFloat("0.51234567890123456789");
    rich.config.SetCenter(BigFloat("-0.125"), BigFloat("0.25"));
    rich.config.zoom = 12345.5;
    rich.config.maxIterations = 2400;
    rich.config.smooth = false;
    rich.config.coloringMode = ColoringMode::OrbitTrapCross;
    rich.palette.theme.SetPreset(PresetTheme::Inferno);
    rich.palette.frequency = 1.75f;
    rich.palette.phaseOffset = 0.375f;
    rich.palette.invert = true;
    rich.palette.interiorColor = 0xFF112233u;
    rich.palette.histogramEqualize = true;
    rich.palette.lighting.enabled = true;
    rich.palette.lighting.azimuthDeg = 225.0f;
    rich.palette.lighting.elevationDeg = 30.0f;
    rich.palette.lighting.strength = 1.5f;

    const std::string richUtf8 = detail::WideToAsciiLossy(SerializeViewState(rich));
    ViewState roundTripped{};
    bool richIters = false;
    ApplyViewStateJson(richUtf8, roundTripped, richIters);
    ASSERT_TRUE(richIters);
    ASSERT_TRUE(roundTripped.config.fractalType == FractalType::BurningShip);
    ASSERT_TRUE(roundTripped.config.juliaSet);
    ASSERT_LT(std::abs((roundTripped.config.juliaX - rich.config.juliaX).ToDouble()), 1e-18);
    ASSERT_LT(std::abs((roundTripped.config.juliaY - rich.config.juliaY).ToDouble()), 1e-18);
    ASSERT_NEAR(rich.config.CenterX(), roundTripped.config.CenterX(), 1e-12);
    ASSERT_NEAR(rich.config.CenterY(), roundTripped.config.CenterY(), 1e-12);
    ASSERT_NEAR(rich.config.zoom, roundTripped.config.zoom, 1e-9);
    ASSERT_EQ(2400, roundTripped.config.maxIterations);
    ASSERT_FALSE(roundTripped.config.smooth);
    ASSERT_TRUE(roundTripped.config.coloringMode == ColoringMode::OrbitTrapCross);
    ASSERT_TRUE(roundTripped.palette.theme.CurrentPreset() == PresetTheme::Inferno);
    ASSERT_NEAR(1.75f, roundTripped.palette.frequency, 1e-5f);
    ASSERT_NEAR(0.375f, roundTripped.palette.phaseOffset, 1e-5f);
    ASSERT_TRUE(roundTripped.palette.invert);
    ASSERT_EQ(0xFF112233u, roundTripped.palette.interiorColor);
    ASSERT_TRUE(roundTripped.palette.histogramEqualize);
    ASSERT_TRUE(roundTripped.palette.lighting.enabled);
    ASSERT_NEAR(225.0f, roundTripped.palette.lighting.azimuthDeg, 1e-4f);
    ASSERT_NEAR(30.0f, roundTripped.palette.lighting.elevationDeg, 1e-4f);
    ASSERT_NEAR(1.5f, roundTripped.palette.lighting.strength, 1e-4f);

    // Reject out-of-range BigFloat strings whose ToDouble() overflows to infinity.
    ViewState overflowOut{};
    bool dummy = false;
    ASSERT_THROWS(
        ApplyViewStateJson(R"({"centerX": "1e400", "centerY": "0.0"})", overflowOut, dummy),
        std::invalid_argument);
}

TEST_CASE(ViewState, WideToUtf8AndUtf8ToWideRoundTripUnicodeAndSurrogates)
{
    // ASCII + 2-byte (U+00E9 'é') + 3-byte (U+2014 '—', U+00B0 '°') + 4-byte SMP (U+1F300)
    std::wstring sample = L"Mandelbrot \u00E9 \u2014 45\u00B0 ";
    if constexpr (sizeof(wchar_t) == 2)
    {
        sample.push_back(static_cast<wchar_t>(0xD83Cu));
        sample.push_back(static_cast<wchar_t>(0xDF00u));
    }
    else
    {
        sample.push_back(static_cast<wchar_t>(0x1F300u));
    }

    const std::string utf8 = detail::WideToUtf8(sample);
    ASSERT_TRUE(utf8.find("Mandelbrot ") == 0);
    ASSERT_TRUE(detail::Utf8ToWide(utf8) == sample);

    // Malformed UTF-8 sequences (invalid lead byte, truncated multibyte, overlong 2-byte) recover cleanly with '?'.
    const std::string badUtf8 = std::string("A") + "\xFF" + "\xC0\xAF" + "\xE2\x82" + "Z";
    const std::wstring recovered = detail::Utf8ToWide(badUtf8);
    ASSERT_TRUE(recovered.front() == L'A');
    ASSERT_TRUE(recovered.back() == L'Z');
    ASSERT_TRUE(recovered.find(L'?') != std::wstring::npos);

    // SerializeViewStateUtf8 matches SerializeViewState and round-trips cleanly.
    ViewState vs{};
    vs.config.fractalType = FractalType::Celtic;
    vs.config.SetCenter(BigFloat("-0.51234567890123456789012345"), BigFloat("0.62345678901234567890123456"));
    vs.config.zoom = 1e25;
    vs.config.maxIterations = 1234;
    vs.palette.theme.SetPreset(PresetTheme::Viridis);
    vs.palette.histogramEqualize = true;

    const std::string jsonUtf8 = SerializeViewStateUtf8(vs);
    ASSERT_TRUE(detail::Utf8ToWide(jsonUtf8) == SerializeViewState(vs));

    ViewState restored{};
    bool loadedIters = false;
    ApplyViewStateJson(jsonUtf8, restored, loadedIters);
    ASSERT_TRUE(loadedIters);
    ASSERT_TRUE(restored.config.fractalType == FractalType::Celtic);
    ASSERT_EQ(1234, restored.config.maxIterations);
    ASSERT_TRUE(restored.palette.histogramEqualize);
    ASSERT_TRUE(restored.palette.theme.CurrentPreset() == PresetTheme::Viridis);
    ASSERT_LT(std::abs((restored.config.hpCenterX - vs.config.hpCenterX).ToDouble()), 1e-28);
    ASSERT_LT(std::abs((restored.config.hpCenterY - vs.config.hpCenterY).ToDouble()), 1e-28);
}

TEST_CASE(ViewState, InterpolationRoundTripsThroughJsonAndDefaultsToSrgb)
{
    // Default sRGB omits "interpolation" for backwards compatibility.
    ViewState defState{};
    ASSERT_TRUE(defState.palette.theme.Interpolation() == GradientInterpolation::Srgb);
    const std::wstring defJson = SerializeViewState(defState);
    ASSERT_TRUE(defJson.find(L"\"interpolation\"") == std::wstring::npos);

    // Legacy JSON without "interpolation" defaults cleanly to Srgb.
    ViewState legacyOut{};
    bool legacyIters = false;
    ApplyViewStateJson(R"({"fractalType":"Mandelbrot","centerX":"-0.75","centerY":"0","zoom":2.0})", legacyOut, legacyIters);
    ASSERT_TRUE(legacyOut.palette.theme.Interpolation() == GradientInterpolation::Srgb);

    // OKLab & OKLCh emit "interpolation" and round-trip identically (both preset and custom stops).
    for (GradientInterpolation mode : { GradientInterpolation::OkLab, GradientInterpolation::OkLch })
    {
        ViewState presetVs{};
        presetVs.palette.theme.SetPreset(PresetTheme::Inferno);
        presetVs.palette.theme.SetInterpolation(mode);
        ViewState parsedPreset{};
        bool presetIters = false;
        ApplyViewStateJson(SerializeViewStateUtf8(presetVs), parsedPreset, presetIters);
        ASSERT_TRUE(parsedPreset.palette.theme.CurrentPreset() == PresetTheme::Inferno);
        ASSERT_TRUE(parsedPreset.palette.theme.Interpolation() == mode);

        ViewState vs{};
        vs.palette.theme.SetInterpolation(mode);
        vs.palette.theme.SetStops({ { 0.0f, 10, 20, 30 }, { 0.5f, 240, 120, 40 }, { 1.0f, 10, 20, 30 } });

        const std::string utf8 = SerializeViewStateUtf8(vs);
        ASSERT_TRUE(utf8.find("\"interpolation\":") != std::string::npos);

        ViewState parsed{};
        bool loadedIters = false;
        ApplyViewStateJson(utf8, parsed, loadedIters);
        ASSERT_TRUE(parsed.palette.theme.Interpolation() == mode);
        ASSERT_EQ(static_cast<size_t>(3), parsed.palette.theme.Stops().size());
        ASSERT_EQ(240, parsed.palette.theme.Stops()[1].r);
    }

    // Unknown interpolation string fails cleanly with std::invalid_argument.
    ViewState badOut{};
    bool dummy = false;
    ASSERT_THROWS(
        ApplyViewStateJson(R"({"interpolation":"cmyk"})", badOut, dummy),
        std::invalid_argument);
}

TEST_CASE(UserLibrary, BookmarksAndPalettesCrudAtomicPersistenceAndBundleRoundTrip)
{
    static std::atomic<uint64_t> dirSeq{};
    const auto tempRoot = std::filesystem::temp_directory_path() /
        (L"fractal-userlib-test-" +
         std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count()) +
         L"-" + std::to_wstring(++dirSeq));

    struct TempDirCleanup
    {
        std::filesystem::path dir;
        ~TempDirCleanup()
        {
            std::error_code ignored;
            std::filesystem::remove_all(dir, ignored);
        }
    } cleanup{ tempRoot };

    // 1. Create bookmarks (including deep BigFloat + Julia + Unicode) and custom palettes, persist atomically.
    UserLibraryStore store(tempRoot);
    const auto initialLoad = store.LoadAll();
    ASSERT_FALSE(initialLoad.recoveredFromCorruption);
    ASSERT_TRUE(store.Bookmarks().empty());
    ASSERT_TRUE(store.Palettes().empty());

    UserBookmark bm1{};
    bm1.name = L"Deep Seahorse \u2605";
    bm1.notes = L"1e120 deep spire";
    bm1.includePalette = true;
    bm1.hasExplicitIterations = true;
    bm1.state.config.fractalType = FractalType::Mandelbrot;
    bm1.state.config.SetCenter(
        BigFloat("-0.74364388703715870475219150611477452412345678901234567890123456789012345678901234567890123456789012345678901234567890123456789"),
        BigFloat("0.13182590420531197049313205638513914998765432109876543210987654321098765432109876543210987654321098765432109876543210987654321"));
    bm1.state.config.zoom = 1e120;
    bm1.state.config.maxIterations = 4500;
    bm1.state.palette.theme.SetInterpolation(GradientInterpolation::OkLch);
    bm1.state.palette.theme.SetStops({ { 0.0f, 5, 10, 40 }, { 0.5f, 255, 120, 30 }, { 1.0f, 5, 10, 40 } });

    UserBookmark bm2{};
    bm2.name = L"Burning Ship Spire";
    bm2.includePalette = false;
    bm2.state.config.fractalType = FractalType::BurningShip;
    bm2.state.config.SetCenter(BigFloat("-1.755"), BigFloat("-0.03"));
    bm2.state.config.zoom = 45.0;

    UserBookmark bm3{};
    bm3.name = L"Julia Spiral";
    bm3.includePalette = true;
    bm3.state.config.fractalType = FractalType::Mandelbrot;
    bm3.state.config.juliaSet = true;
    bm3.state.config.juliaX = BigFloat("-0.74543");
    bm3.state.config.juliaY = BigFloat("0.11301");
    bm3.state.config.SetCenter(BigFloat("0.05"), BigFloat("-0.02"));
    bm3.state.config.zoom = 12.0;

    const std::string bm1Id = store.AddBookmark(bm1).id;
    const std::string bm2Id = store.AddBookmark(bm2).id;
    const std::string bm3Id = store.AddBookmark(bm3).id;
    ASSERT_EQ(static_cast<size_t>(3), store.Bookmarks().size());
    ASSERT_TRUE(store.RenameBookmark(bm2Id, L"Renamed Ship"));
    ASSERT_TRUE(store.MoveBookmark(1, 0));
    ASSERT_EQ(bm2Id, store.Bookmarks()[0].id);
    ASSERT_EQ(static_cast<size_t>(2), store.BookmarkIndicesForFractal(FractalType::Mandelbrot).size());
    ASSERT_EQ(static_cast<size_t>(1), store.BookmarkIndicesForFractal(FractalType::BurningShip).size());

    UserPalette pal1{};
    pal1.name = L"Perceptual Dusk";
    pal1.interpolation = GradientInterpolation::OkLab;
    pal1.stops = { { 0.0f, 10, 20, 60 }, { 0.5f, 250, 140, 80 }, { 1.0f, 10, 20, 60 } };

    UserPalette pal2{};
    pal2.name = L"Solar Neon";
    pal2.interpolation = GradientInterpolation::OkLch;
    pal2.stops = { { 0.0f, 0, 0, 0 }, { 1.0f, 255, 220, 40 } };

    // Oversized in-memory AddPalette must cap cleanly at kMaxGradientStops while preserving endpoints.
    UserPalette oversizedPal{};
    oversizedPal.name = L"Oversized";
    oversizedPal.stops.reserve(kMaxGradientStops + 200);
    for (size_t i = 0; i < kMaxGradientStops + 200; ++i)
    {
        const float pos = static_cast<float>(i) / static_cast<float>(kMaxGradientStops + 199);
        oversizedPal.stops.push_back(GradientStop{ pos, static_cast<uint8_t>(i == 0 ? 11 : 222), 128, 64 });
    }
    const auto& cappedAdded = store.AddPalette(std::move(oversizedPal));
    ASSERT_EQ(kMaxGradientStops, cappedAdded.stops.size());
    ASSERT_EQ(11, cappedAdded.stops.front().r);
    ASSERT_EQ(222, cappedAdded.stops.back().r);
    ASSERT_TRUE(store.RemovePalette(cappedAdded.id));

    const std::string pal1Id = store.AddPalette(pal1).id;
    const std::string pal2Id = store.AddPalette(pal2).id;
    ASSERT_TRUE(store.RenamePalette(pal1Id, L"Dusk Glow"));
    ASSERT_TRUE(store.MovePalette(1, 0));
    ASSERT_EQ(pal2Id, store.Palettes()[0].id);

    store.SaveBookmarks();
    store.SavePalettes();

    // 2. Reload from disk in a fresh store and verify exact fidelity (including 1e120 BigFloat & Julia).
    UserLibraryStore reloaded(tempRoot);
    const auto reloadRes = reloaded.LoadAll();
    ASSERT_FALSE(reloadRes.recoveredFromCorruption);
    ASSERT_EQ(static_cast<size_t>(3), reloaded.Bookmarks().size());
    ASSERT_TRUE(reloaded.Bookmarks()[0].name == L"Renamed Ship");
    ASSERT_FALSE(reloaded.Bookmarks()[0].includePalette);
    ASSERT_TRUE(reloaded.Bookmarks()[1].name == L"Deep Seahorse \u2605");
    ASSERT_TRUE(reloaded.Bookmarks()[1].notes == L"1e120 deep spire");
    ASSERT_TRUE(reloaded.Bookmarks()[1].includePalette);
    ASSERT_TRUE(reloaded.Bookmarks()[1].hasExplicitIterations);
    ASSERT_EQ(4500, reloaded.Bookmarks()[1].state.config.maxIterations);
    ASSERT_TRUE(reloaded.Bookmarks()[1].state.palette.theme.Interpolation() == GradientInterpolation::OkLch);
    ASSERT_LT(std::abs((reloaded.Bookmarks()[1].state.config.hpCenterX - bm1.state.config.hpCenterX).ToDouble()), 1e-118);
    ASSERT_LT(std::abs((reloaded.Bookmarks()[1].state.config.hpCenterY - bm1.state.config.hpCenterY).ToDouble()), 1e-118);
    ASSERT_EQ(bm3Id, reloaded.Bookmarks()[2].id);
    ASSERT_TRUE(reloaded.Bookmarks()[2].state.config.juliaSet);
    ASSERT_NEAR(-0.74543, reloaded.Bookmarks()[2].state.config.juliaX.ToDouble(), 1e-9);
    ASSERT_NEAR(0.11301, reloaded.Bookmarks()[2].state.config.juliaY.ToDouble(), 1e-9);

    ASSERT_EQ(static_cast<size_t>(2), reloaded.Palettes().size());
    ASSERT_TRUE(reloaded.Palettes()[0].name == L"Solar Neon");
    ASSERT_TRUE(reloaded.Palettes()[0].interpolation == GradientInterpolation::OkLch);
    ASSERT_TRUE(reloaded.Palettes()[1].name == L"Dusk Glow");
    ASSERT_TRUE(reloaded.Palettes()[1].interpolation == GradientInterpolation::OkLab);
    ASSERT_EQ(static_cast<size_t>(3), reloaded.Palettes()[1].stops.size());

    // 3. Portable JSON bundle export/import, duplicate-ID deduplication on re-import, and single ViewState import.
    const auto bmBundle = tempRoot / L"exported_bookmarks.json";
    const auto palBundle = tempRoot / L"exported_palettes.json";
    reloaded.ExportBookmarksToFile(bmBundle);
    reloaded.ExportPalettesToFile(palBundle);

    UserLibraryStore importedStore(tempRoot / L"imported");
    ASSERT_EQ(static_cast<size_t>(3), importedStore.ImportBookmarksFromFile(bmBundle));
    ASSERT_EQ(static_cast<size_t>(2), importedStore.ImportPalettesFromFile(palBundle));

    // Re-importing the exact same bundles deduplicates IDs so all entries have unique IDs.
    ASSERT_EQ(static_cast<size_t>(3), importedStore.ImportBookmarksFromFile(bmBundle));
    ASSERT_EQ(static_cast<size_t>(2), importedStore.ImportPalettesFromFile(palBundle));
    ASSERT_EQ(static_cast<size_t>(6), importedStore.Bookmarks().size());
    ASSERT_EQ(static_cast<size_t>(4), importedStore.Palettes().size());
    for (size_t i = 0; i < importedStore.Bookmarks().size(); ++i)
    {
        for (size_t j = i + 1; j < importedStore.Bookmarks().size(); ++j)
        {
            ASSERT_NE(importedStore.Bookmarks()[i].id, importedStore.Bookmarks()[j].id);
        }
    }
    for (size_t i = 0; i < importedStore.Palettes().size(); ++i)
    {
        for (size_t j = i + 1; j < importedStore.Palettes().size(); ++j)
        {
            ASSERT_NE(importedStore.Palettes()[i].id, importedStore.Palettes()[j].id);
        }
    }

    ASSERT_TRUE(importedStore.RemoveBookmark(importedStore.Bookmarks()[0].id));
    ASSERT_EQ(static_cast<size_t>(5), importedStore.Bookmarks().size());
    ASSERT_TRUE(importedStore.RemovePalette(importedStore.Palettes()[0].id));
    ASSERT_EQ(static_cast<size_t>(3), importedStore.Palettes().size());

    // Single ViewState JSON can also be imported into either bookmarks or palettes and preserves all fields.
    const auto singleViewPath = tempRoot / L"single_view.json";
    {
        const std::string singleJson = SerializeViewStateUtf8(bm1.state);
        std::ofstream f(singleViewPath, std::ios::binary);
        f.write(singleJson.data(), static_cast<std::streamsize>(singleJson.size()));
    }
    ASSERT_EQ(static_cast<size_t>(1), importedStore.ImportBookmarksFromFile(singleViewPath));
    ASSERT_NEAR(1e120, importedStore.Bookmarks().back().state.config.zoom, 1e108);
    ASSERT_EQ(4500, importedStore.Bookmarks().back().state.config.maxIterations);
    ASSERT_EQ(static_cast<size_t>(1), importedStore.ImportPalettesFromFile(singleViewPath));
    ASSERT_TRUE(importedStore.Palettes().back().interpolation == GradientInterpolation::OkLch);
    ASSERT_EQ(static_cast<size_t>(3), importedStore.Palettes().back().stops.size());

    // FindBookmark / FindPalette, forward MoveBookmark, and negative CRUD / validation guards.
    const std::string firstBmId = importedStore.Bookmarks().front().id;
    ASSERT_TRUE(importedStore.FindBookmark(firstBmId) != nullptr);
    ASSERT_TRUE(importedStore.FindBookmark("nonexistent-id") == nullptr);
    ASSERT_TRUE(importedStore.MoveBookmark(0, 2));
    ASSERT_EQ(firstBmId, importedStore.Bookmarks()[2].id);
    ASSERT_FALSE(importedStore.MoveBookmark(99, 0));
    ASSERT_FALSE(importedStore.RenameBookmark("nonexistent-id", L"Valid"));
    ASSERT_FALSE(importedStore.RenameBookmark(firstBmId, L"   "));
    ASSERT_FALSE(importedStore.RemoveBookmark("nonexistent-id"));

    const std::string firstPalId = importedStore.Palettes().front().id;
    ASSERT_TRUE(importedStore.FindPalette(firstPalId) != nullptr);
    ASSERT_TRUE(importedStore.FindPalette("nonexistent-pal") == nullptr);
    ASSERT_FALSE(importedStore.RenamePalette(firstPalId, L"   "));
    ASSERT_FALSE(importedStore.RemovePalette("nonexistent-pal"));
    ASSERT_THROWS(importedStore.ImportBookmarksFromFile(tempRoot / L"does_not_exist.json"), std::runtime_error);
    ASSERT_THROWS(importedStore.ImportPalettesFromFile(tempRoot / L"does_not_exist.json"), std::runtime_error);
    {
        UserPalette oneStop{};
        oneStop.name = L"TooFew";
        oneStop.stops = { { 0.0f, 10, 20, 30 } };
        ASSERT_THROWS(importedStore.AddPalette(oneStop), std::invalid_argument);
    }

    // 4. Corrupt bookmarks.json recovery backs up to .corrupt.bak and starts clean.
    {
        std::ofstream corrupt(tempRoot / L"bookmarks.json", std::ios::binary | std::ios::trunc);
        corrupt << "{ not valid json !!!";
    }
    UserLibraryStore recovered(tempRoot);
    const auto recRes = recovered.LoadAll();
    ASSERT_TRUE(recRes.recoveredFromCorruption);
    ASSERT_FALSE(recRes.warningMessage.empty());
    ASSERT_TRUE(recovered.Bookmarks().empty());
    ASSERT_TRUE(std::filesystem::exists(tempRoot / L"bookmarks.json.corrupt.bak"));
    // Palettes remained intact despite bookmarks.json corruption.
    ASSERT_EQ(static_cast<size_t>(2), recovered.Palettes().size());

    // 5. Corrupt palettes.json recovery backs up to .corrupt.bak while preserving saved bookmarks.
    recovered.AddBookmark(bm2);
    recovered.SaveBookmarks();
    {
        std::ofstream corruptPal(tempRoot / L"palettes.json", std::ios::binary | std::ios::trunc);
        corruptPal << "[ truncated";
    }
    UserLibraryStore recoveredPal(tempRoot);
    const auto recPalRes = recoveredPal.LoadAll();
    ASSERT_TRUE(recPalRes.recoveredFromCorruption);
    ASSERT_TRUE(recoveredPal.Palettes().empty());
    ASSERT_TRUE(std::filesystem::exists(tempRoot / L"palettes.json.corrupt.bak"));
    ASSERT_EQ(static_cast<size_t>(1), recoveredPal.Bookmarks().size());
}

TEST_CASE(SimpleJson, ParserEscapesSurrogatesDepthLimitsAndViewStateValidation)
{
    // UTF-8 BOM stripping, \uXXXX BMP + surrogate pair decoding, standard escapes, literals, and numbers.
    const std::string bomJson =
        "\xEF\xBB\xBF"
        R"({"esc":"a\"b\\c\/d\b\f\n\r\t","bmp":"\u00E9","smp":"\uD83C\uDF00","flag":true,"nil":null,"num":-1.25e2,"arr":[1,2]})";
    const detail::JsonValue root = detail::JsonParser(bomJson).Parse();
    const auto* obj = std::get_if<detail::JsonValue::Object>(&root.data);
    ASSERT_TRUE(obj != nullptr);
    ASSERT_EQ(std::string("a\"b\\c/d\b\f\n\r\t"), std::get<std::string>(obj->at("esc").data));
    ASSERT_EQ(std::string("\xC3\xA9"), std::get<std::string>(obj->at("bmp").data));
    ASSERT_EQ(std::string("\xF0\x9F\x8C\x80"), std::get<std::string>(obj->at("smp").data));
    ASSERT_TRUE(std::get<bool>(obj->at("flag").data));
    ASSERT_TRUE(std::holds_alternative<std::nullptr_t>(obj->at("nil").data));
    ASSERT_NEAR(-125.0, std::get<detail::JsonValue::Number>(obj->at("num").data).numeric, 1e-12);
    ASSERT_EQ(static_cast<size_t>(2), std::get<detail::JsonValue::Array>(obj->at("arr").data).size());

    // EscapeJsonUtf8 round-trips back through JsonParser identically.
    const std::string rawCtrl = std::string("quote\"slash\\ctrl") + '\x01' + '\x1F' + '\n';
    const std::string encoded = "\"" + detail::EscapeJsonUtf8(rawCtrl) + "\"";
    ASSERT_EQ(rawCtrl, std::get<std::string>(detail::JsonParser(encoded).Parse().data));

    // Malformed JSON documents throw std::invalid_argument.
    for (const char* bad : {
             "",
             R"({"a":1,})",
             R"([1,2,])",
             R"({"a":01})",
             R"({"a":1.})",
             R"({"a":1e})",
             R"("unterminated)",
             R"("\u123")",
             R"("\uD83C")",        // lone high surrogate
             R"("\uDC00")",        // lone low surrogate
             R"({"a":1} trailing)",
             R"(tru)",
         })
    {
        ASSERT_THROWS(detail::JsonParser(bad).Parse(), std::invalid_argument);
    }

    // Nesting depth > 64 is rejected cleanly without stack overflow.
    std::string deepNest(70, '[');
    deepNest.append(70, ']');
    ASSERT_THROWS(detail::JsonParser(deepNest).Parse(), std::invalid_argument);

    // ViewStateJson hex interiorColor parsing (#AARRGGBB, #RRGGBB, 0x...) and validation rejections.
    ViewState hexOut{};
    bool loadedIters = false;
    ApplyViewStateJson(R"({"interiorColor":"#FF12AB34"})", hexOut, loadedIters);
    ASSERT_EQ(0xFF12AB34u, hexOut.palette.interiorColor);
    ApplyViewStateJson(R"({"interiorColor":"#12AB34"})", hexOut, loadedIters);
    ASSERT_EQ(0xFF12AB34u, hexOut.palette.interiorColor);
    ApplyViewStateJson(R"({"interiorColor":"0x80ABCDEF"})", hexOut, loadedIters);
    ASSERT_EQ(0x80ABCDEFu, hexOut.palette.interiorColor);

    ViewState badState{};
    ASSERT_THROWS(ApplyViewStateJson(R"({"fractalType":"NotAFractal"})", badState, loadedIters), std::invalid_argument);
    ASSERT_THROWS(ApplyViewStateJson(R"({"coloringMode":"NotAMode"})", badState, loadedIters), std::invalid_argument);
    ASSERT_THROWS(ApplyViewStateJson(R"({"zoom":0})", badState, loadedIters), std::invalid_argument);
    ASSERT_THROWS(ApplyViewStateJson(R"({"zoom":-5})", badState, loadedIters), std::invalid_argument);
    ASSERT_THROWS(ApplyViewStateJson(R"({"interiorColor":"not-a-color"})", badState, loadedIters), std::invalid_argument);
    ASSERT_THROWS(ApplyViewStateJson(R"({"theme":"Custom","gradientStops":[]})", badState, loadedIters), std::invalid_argument);
    ASSERT_THROWS(ApplyViewStateJson(R"({"theme":"Custom"})", badState, loadedIters), std::invalid_argument);
    ASSERT_THROWS(ApplyViewStateJson(R"({"gradientStops":[{"position":0.0,"r":300,"g":0,"b":0}]})", badState, loadedIters), std::invalid_argument);
}

TEST_CASE(ViewState, InspectorStateHelpersCoverTargetVisibilitySummaryAndActivity)
{
    // Manual zoom target stays visible unless both Auto-Pick and Zoom-In are active.
    ASSERT_TRUE(ShouldShowManualZoomTarget(false, true));
    ASSERT_TRUE(ShouldShowManualZoomTarget(false, false));
    ASSERT_TRUE(ShouldShowManualZoomTarget(true, false));
    ASSERT_FALSE(ShouldShowManualZoomTarget(true, true));

    // Iterations expander header reflects Auto vs Fixed mode and clamps invalid non-positive counts.
    ASSERT_TRUE(FormatIterationsSummaryHeader(500, true) == L"Quality & Iterations \u00B7 Auto (500)");
    ASSERT_TRUE(FormatIterationsSummaryHeader(2400, false) == L"Quality & Iterations \u00B7 Fixed (2400)");
    ASSERT_TRUE(FormatIterationsSummaryHeader(0, true) == L"Quality & Iterations \u00B7 Auto (1)");
    ASSERT_TRUE(FormatIterationsSummaryHeader(-50, false) == L"Quality & Iterations \u00B7 Fixed (1)");

    // Active tab indicators vs live-activity strip.
    InspectorActiveState idle{};
    ASSERT_FALSE(idle.ExploreActive());
    ASSERT_FALSE(idle.ColorActive());
    ASSERT_FALSE(idle.MotionActive());
    ASSERT_FALSE(idle.AudioActive());
    ASSERT_FALSE(idle.AnyLiveActivity());

    InspectorActiveState juliaOnly{};
    juliaOnly.juliaVisible = true;
    ASSERT_TRUE(juliaOnly.ExploreActive());
    ASSERT_FALSE(juliaOnly.AnyLiveActivity());

    InspectorActiveState juliaTour{};
    juliaTour.juliaTourRunning = true;
    ASSERT_TRUE(juliaTour.ExploreActive());
    ASSERT_TRUE(juliaTour.AnyLiveActivity());

    InspectorActiveState cycling{};
    cycling.colorCycling = true;
    ASSERT_TRUE(cycling.ColorActive());
    ASSERT_TRUE(cycling.AnyLiveActivity());

    InspectorActiveState zooming{};
    zooming.zoomAnimating = true;
    ASSERT_TRUE(zooming.MotionActive());
    ASSERT_TRUE(zooming.AnyLiveActivity());

    InspectorActiveState audio{};
    audio.audioActive = true;
    ASSERT_TRUE(audio.AudioActive());
    ASSERT_TRUE(audio.AnyLiveActivity());
}
