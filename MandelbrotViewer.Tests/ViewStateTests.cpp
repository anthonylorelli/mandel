#include "pch.h"
#include "TestHarness.h"
#include "ViewState.h"
#include "ViewStateJson.h"
#include <limits>

using namespace Mandelbrot;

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
    MandelbrotConfig config;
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
    ASSERT_EQ(static_cast<size_t>(308), CoordinateDecimalPlaces(MandelbrotEngine::MaxZoom));
}

TEST_CASE(ViewState, CopyIncludesCustomPaletteAndRenderSettings)
{
    MandelbrotConfig config;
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
    MandelbrotConfig config;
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

    // UISettings perceptual background luma check.
    ASSERT_TRUE(IsSystemBackgroundDark(0, 0, 0));
    ASSERT_TRUE(IsSystemBackgroundDark(32, 32, 32));
    ASSERT_TRUE(!IsSystemBackgroundDark(255, 255, 255));
    ASSERT_TRUE(!IsSystemBackgroundDark(243, 243, 243));
}

TEST_CASE(ViewState, DirectionalLightingSerializesOnlyWhenEnabled)
{
    MandelbrotConfig config;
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
    MandelbrotConfig config;
    ColorTheme theme;

    const auto offJson = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000);
    ASSERT_TRUE(offJson.find(L"histogramEqualize") == std::wstring::npos);

    const auto onJson = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000, {}, true);
    ASSERT_TRUE(JsonValue(onJson, L"histogramEqualize") == L"true");
}

TEST_CASE(ViewState, ColoringModeSerializesOnlyWhenNonDefault)
{
    MandelbrotConfig config;
    ColorTheme theme;

    const auto stdJson = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000);
    ASSERT_TRUE(stdJson.find(L"coloringMode") == std::wstring::npos);

    for (ColoringMode mode : { ColoringMode::StripeAverage, ColoringMode::OrbitTrapPoint, ColoringMode::OrbitTrapCross, ColoringMode::OrbitTrapRing })
    {
        config.coloringMode = mode;
        const auto json = SerializeViewState(config, theme, 1.0f, 0.0f, false, 0xFF000000);
        ASSERT_TRUE(JsonValue(json, L"coloringMode") == GetColoringModeName(mode));
    }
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
