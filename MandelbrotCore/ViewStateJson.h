#pragma once
#include "PaletteSettings.h"
#include "SimpleJson.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Mandelbrot
{
    // Serializes view, coordinates, and palette settings to UTF-8 JSON (matching SerializeViewState()).
    std::string SerializeViewStateUtf8(const ViewState& state);

    // Loads view, coordinates, and palette settings from a JSON document produced by SerializeViewState().
    // Throws std::invalid_argument on malformed JSON or invalid values.
    void ApplyViewStateJson(const std::string& jsonUtf8, ViewState& outState, bool& outLoadedIterations);

    namespace detail
    {
        std::wstring Utf8ToWide(std::string_view utf8);
        std::string WideToUtf8(std::wstring_view wide);
        bool TryWideToAscii(std::wstring_view wide, std::string& ascii);
        std::string WideToAsciiLossy(std::wstring_view wide);
        std::string NormalizeToken(std::string_view raw);
        std::string NormalizeToken(std::wstring_view raw);
        std::string TrimAscii(std::string_view s);

        bool TryParseColor(std::string_view raw, uint32_t& out);
        bool TryParseFractalType(std::string_view text, FractalType& outType, std::optional<bool>& outJulia);
        bool TryParsePresetTheme(std::string_view text, PresetTheme& outTheme);
        bool TryParseColoringMode(std::string_view text, ColoringMode& outMode);
        bool TryParseInteriorColoringMode(std::string_view text, InteriorColoringMode& outMode);
        bool TryParseGradientInterpolation(std::string_view text, GradientInterpolation& outMode);
        void ApplyViewStateJsonObject(const JsonValue::Object& obj, ViewState& outState, bool& outLoadedIterations);
    }
}
