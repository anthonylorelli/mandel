#include "AsciiRasterizer.h"
#include "ColorTheme.h"
#include "ViewportTransform.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace Mandelbrot
{
    namespace
    {
        void AppendUint(std::string& out, unsigned value)
        {
            char buf[16];
            size_t n = 0;
            do
            {
                buf[n++] = static_cast<char>('0' + (value % 10u));
                value /= 10u;
            } while (value > 0u);
            while (n > 0u)
            {
                out.push_back(buf[--n]);
            }
        }

        void AppendTrueColorFg(std::string& out, uint8_t r, uint8_t g, uint8_t b)
        {
            out.append("\x1b[38;2;");
            AppendUint(out, r);
            out.push_back(';');
            AppendUint(out, g);
            out.push_back(';');
            AppendUint(out, b);
            out.push_back('m');
        }

        void AppendAnsi256Fg(std::string& out, uint8_t code)
        {
            out.append("\x1b[38;5;");
            AppendUint(out, code);
            out.push_back('m');
        }
    }

    std::string GetAsciiCharset(AsciiCharsetPreset preset)
    {
        switch (preset)
        {
        case AsciiCharsetPreset::Standard:
            return " .:-=+*#%@";
        case AsciiCharsetPreset::Dense:
            return " .,:;i1tfLCG08@";
        case AsciiCharsetPreset::Detailed:
            return " .'`^\",:;Il!i><~+_-?][}{1)(|/tfjrxnuvczXYUJCLQ0OZmwqpdbkhao*#MW&8%B@$";
        case AsciiCharsetPreset::Simple:
            return " .oO@#";
        case AsciiCharsetPreset::Custom:
        default:
            return " .:-=+*#%@";
        }
    }

    const char* GetAsciiCharsetPresetName(AsciiCharsetPreset preset) noexcept
    {
        switch (preset)
        {
        case AsciiCharsetPreset::Standard: return "standard";
        case AsciiCharsetPreset::Dense:    return "dense";
        case AsciiCharsetPreset::Detailed: return "detailed";
        case AsciiCharsetPreset::Simple:   return "simple";
        case AsciiCharsetPreset::Custom:   return "custom";
        default:                           return "standard";
        }
    }

    const char* GetAsciiColorModeName(AsciiColorMode mode) noexcept
    {
        switch (mode)
        {
        case AsciiColorMode::Auto:      return "auto";
        case AsciiColorMode::None:      return "mono";
        case AsciiColorMode::Ansi256:   return "256";
        case AsciiColorMode::TrueColor: return "truecolor";
        default:                        return "mono";
        }
    }

    bool IsValidAsciiCharset(std::string_view chars) noexcept
    {
        if (chars.size() < 2u || chars.size() > static_cast<size_t>(std::numeric_limits<uint16_t>::max()))
        {
            return false;
        }
        for (char c : chars)
        {
            const unsigned char uc = static_cast<unsigned char>(c);
            if (uc < 0x20u || uc > 0x7Eu) return false;
        }
        return true;
    }

    uint8_t RgbToAnsi256(uint8_t r, uint8_t g, uint8_t b) noexcept
    {
        // Compare closest 6x6x6 color-cube entry against closest 24-level grayscale ramp entry.
        static constexpr int kCubeLevels[6] = { 0, 95, 135, 175, 215, 255 };
        auto nearestCubeIdx = [](uint8_t channel) noexcept -> int
        {
            int bestIdx = 0;
            int bestDist = 1000;
            for (int i = 0; i < 6; ++i)
            {
                const int d = std::abs(static_cast<int>(channel) - kCubeLevels[i]);
                if (d < bestDist)
                {
                    bestDist = d;
                    bestIdx = i;
                }
            }
            return bestIdx;
        };

        const int ri = nearestCubeIdx(r);
        const int gi = nearestCubeIdx(g);
        const int bi = nearestCubeIdx(b);
        const int cr = kCubeLevels[ri];
        const int cg = kCubeLevels[gi];
        const int cb = kCubeLevels[bi];
        const int cubeDist =
            (static_cast<int>(r) - cr) * (static_cast<int>(r) - cr) +
            (static_cast<int>(g) - cg) * (static_cast<int>(g) - cg) +
            (static_cast<int>(b) - cb) * (static_cast<int>(b) - cb);

        const int grayAvg = (static_cast<int>(r) + static_cast<int>(g) + static_cast<int>(b)) / 3;
        const int grayIdx = std::clamp((grayAvg - 8 + 5) / 10, 0, 23);
        const int gv = 8 + grayIdx * 10;
        const int grayDist =
            (static_cast<int>(r) - gv) * (static_cast<int>(r) - gv) +
            (static_cast<int>(g) - gv) * (static_cast<int>(g) - gv) +
            (static_cast<int>(b) - gv) * (static_cast<int>(b) - gv);

        if (grayDist < cubeDist)
        {
            return static_cast<uint8_t>(232 + grayIdx);
        }
        return static_cast<uint8_t>(16 + 36 * ri + 6 * gi + bi);
    }

    int ComputeAsciiPixelHeight(int rows, double charAspect) noexcept
    {
        const int safeRows = std::max(1, rows);
        const double clampedAspect = std::clamp(charAspect, MinConsoleCharAspect, MaxConsoleCharAspect);
        return std::max(1, static_cast<int>(std::lround(static_cast<double>(safeRows) * clampedAspect)));
    }

    void ComputeAsciiSupersampleDimensions(
        int cols,
        int rows,
        double charAspect,
        int& outPixelWidth,
        int& outPixelHeight) noexcept
    {
        const int safeCols = std::max(1, cols);
        const int safeRows = std::max(1, rows);
        const int baseHeight = ComputeAsciiPixelHeight(safeRows, charAspect);
        // Use 2x spatial supersampling (8 pixel centers per cell at 2:1 aspect, plus 4x adaptive
        // subpixel refinement on detail) for normal terminal sizes to eliminate point-sampling sparkle.
        const int scale = (static_cast<int64_t>(safeCols) * static_cast<int64_t>(safeRows) <= 16384) ? 2 : 1;
        outPixelWidth = safeCols * scale;
        outPixelHeight = baseHeight * scale;
    }

    std::string RenderAsciiFrameStabilized(
        const std::vector<float>& iterations,
        const std::vector<uint32_t>& bgraPixels,
        const FractalConfig& currentConfig,
        int cols,
        int rows,
        std::string_view charset,
        AsciiColorMode resolvedColorMode,
        AsciiTemporalState* temporalState)
    {
        const int pixelWidth = currentConfig.width;
        const int pixelHeight = currentConfig.height;
        if (pixelWidth <= 0 || pixelHeight <= 0 || cols <= 0 || rows <= 0)
        {
            return {};
        }
        const size_t expectedPixels = static_cast<size_t>(pixelWidth) * static_cast<size_t>(pixelHeight);
        if (iterations.size() < expectedPixels || bgraPixels.size() < expectedPixels)
        {
            return {};
        }

        const std::string fallbackCharset = GetAsciiCharset(AsciiCharsetPreset::Standard);
        const std::string_view ramp = IsValidAsciiCharset(charset) ? charset : std::string_view(fallbackCharset);
        const size_t maxRampIdx = ramp.size() - 1u;
        const size_t minExteriorIdx = (ramp[0] == ' ' && ramp.size() > 2u) ? 1u : 0u;
        const auto& srgb = detail::LinearSrgbTables::Instance();
        const size_t maxEnc = srgb.encode.size() - 1u;

        const size_t cellCount = static_cast<size_t>(cols) * static_cast<size_t>(rows);
        std::vector<AsciiCellHistory> currCells(cellCount);

        // 1. Resample linear RGB and continuous exterior coverage into terminal cells.
        //    Evaluate tent filtering independently per axis so mixed up/downsample aspect ratios
        //    never narrow an upsampled axis radius below the distance to the nearest input pixel.
        const bool tentX = (pixelWidth > cols);
        const bool tentY = (pixelHeight > rows);
        const float cellScaleX = static_cast<float>(pixelWidth) / static_cast<float>(cols);
        const float cellScaleY = static_cast<float>(pixelHeight) / static_cast<float>(rows);
        const float radiusX = tentX ? (0.75f * cellScaleX) : 0.5f;
        const float radiusY = tentY ? (0.75f * cellScaleY) : 0.5f;

        for (int ry = 0; ry < rows; ++ry)
        {
            const float centerY = (static_cast<float>(ry) + 0.5f) * cellScaleY;
            int y0 = 0;
            int y1 = 0;
            if (tentY)
            {
                y0 = std::max(0, static_cast<int>(std::floor(centerY - radiusY)));
                y1 = std::min(pixelHeight, std::max(y0 + 1, static_cast<int>(std::ceil(centerY + radiusY))));
            }
            else
            {
                y0 = std::clamp(static_cast<int>(std::floor(centerY)), 0, pixelHeight - 1);
                y1 = y0 + 1;
            }
            const size_t cellRowOffset = static_cast<size_t>(ry) * static_cast<size_t>(cols);

            for (int cx = 0; cx < cols; ++cx)
            {
                const float centerX = (static_cast<float>(cx) + 0.5f) * cellScaleX;
                int x0 = 0;
                int x1 = 0;
                if (tentX)
                {
                    x0 = std::max(0, static_cast<int>(std::floor(centerX - radiusX)));
                    x1 = std::min(pixelWidth, std::max(x0 + 1, static_cast<int>(std::ceil(centerX + radiusX))));
                }
                else
                {
                    x0 = std::clamp(static_cast<int>(std::floor(centerX)), 0, pixelWidth - 1);
                    x1 = x0 + 1;
                }

                float linR = 0.0f;
                float linG = 0.0f;
                float linB = 0.0f;
                float totalWeight = 0.0f;
                float exteriorWeight = 0.0f;

                for (int py = y0; py < y1; ++py)
                {
                    const float wy = tentY
                        ? std::max(0.0f, 1.0f - std::abs((static_cast<float>(py) + 0.5f) - centerY) / radiusY)
                        : 1.0f;
                    if (wy <= 0.0f) continue;

                    const size_t rowOffset = static_cast<size_t>(py) * static_cast<size_t>(pixelWidth);
                    for (int px = x0; px < x1; ++px)
                    {
                        const float wx = tentX
                            ? std::max(0.0f, 1.0f - std::abs((static_cast<float>(px) + 0.5f) - centerX) / radiusX)
                            : 1.0f;
                        const float w = wx * wy;
                        if (w <= 0.0f) continue;

                        const size_t idx = rowOffset + static_cast<size_t>(px);
                        const float iter = iterations[idx];
                        if (iter >= 0.0f && !std::isnan(iter))
                        {
                            exteriorWeight += w;
                        }
                        const uint32_t bgra = bgraPixels[idx];
                        const uint8_t b = static_cast<uint8_t>(bgra & 0xFFu);
                        const uint8_t g = static_cast<uint8_t>((bgra >> 8) & 0xFFu);
                        const uint8_t r = static_cast<uint8_t>((bgra >> 16) & 0xFFu);
                        linR += w * srgb.decode[r];
                        linG += w * srgb.decode[g];
                        linB += w * srgb.decode[b];
                        totalWeight += w;
                    }
                }

                const float invWeight = (totalWeight > 0.0f) ? (1.0f / totalWeight) : 0.0f;
                const float avgLinR = std::clamp(linR * invWeight, 0.0f, 1.0f);
                const float avgLinG = std::clamp(linG * invWeight, 0.0f, 1.0f);
                const float avgLinB = std::clamp(linB * invWeight, 0.0f, 1.0f);

                const uint8_t outR = srgb.encode[static_cast<size_t>(avgLinR * static_cast<float>(maxEnc) + 0.5f)];
                const uint8_t outG = srgb.encode[static_cast<size_t>(avgLinG * static_cast<float>(maxEnc) + 0.5f)];
                const uint8_t outB = srgb.encode[static_cast<size_t>(avgLinB * static_cast<float>(maxEnc) + 0.5f)];

                const float luma = (0.2126f * static_cast<float>(outR) +
                                    0.7152f * static_cast<float>(outG) +
                                    0.0722f * static_cast<float>(outB)) / 255.0f;

                // Continuous exterior floor avoids abrupt space/dot cliff on shoreline cells.
                const float exteriorRatio = std::clamp(exteriorWeight * invWeight, 0.0f, 1.0f);
                const float exteriorFloor = static_cast<float>(minExteriorIdx) * exteriorRatio;
                const float rampPos = exteriorFloor +
                    std::clamp(luma, 0.0f, 1.0f) * (static_cast<float>(maxRampIdx) - exteriorFloor);

                AsciiCellHistory& cell = currCells[cellRowOffset + static_cast<size_t>(cx)];
                cell.rampPos = rampPos;
                cell.linR = avgLinR;
                cell.linG = avgLinG;
                cell.linB = avgLinB;
            }
        }

        // 2. Check whether previous frame history is compatible for motion-compensated temporal filtering.
        bool canReproject = false;
        double currSpanX = 0.0;
        double currSpanY = 0.0;
        double prevSpanX = 0.0;
        double prevSpanY = 0.0;
        double deltaCenterX = 0.0;
        double deltaCenterY = 0.0;

        if (temporalState &&
            temporalState->valid &&
            temporalState->cols == cols &&
            temporalState->rows == rows &&
            temporalState->charset == ramp &&
            temporalState->cells.size() == cellCount &&
            temporalState->config.fractalType == currentConfig.fractalType &&
            temporalState->config.juliaSet == currentConfig.juliaSet &&
            temporalState->config.smooth == currentConfig.smooth &&
            temporalState->config.coloringMode == currentConfig.coloringMode &&
            temporalState->config.interiorColoringMode == currentConfig.interiorColoringMode &&
            temporalState->config.width > 0 &&
            temporalState->config.height > 0 &&
            temporalState->config.zoom > 0.0 &&
            currentConfig.zoom > 0.0)
        {
            const bool sameJulia = !currentConfig.juliaSet ||
                (temporalState->config.juliaX == currentConfig.juliaX &&
                 temporalState->config.juliaY == currentConfig.juliaY);
            const double zoomRatio = currentConfig.zoom / temporalState->config.zoom;
            if (sameJulia && zoomRatio >= 0.5 && zoomRatio <= 2.0)
            {
                const auto currVt = ViewportTransform::FromRenderConfig(currentConfig);
                const auto prevVt = ViewportTransform::FromRenderConfig(temporalState->config);
                currSpanX = currVt.spanX;
                currSpanY = currVt.spanY;
                prevSpanX = prevVt.spanX;
                prevSpanY = prevVt.spanY;
                deltaCenterX = (currentConfig.hpCenterX - temporalState->config.hpCenterX).ToDouble();
                deltaCenterY = (currentConfig.hpCenterY - temporalState->config.hpCenterY).ToDouble();

                if (std::isfinite(deltaCenterX) && std::isfinite(deltaCenterY) &&
                    std::abs(deltaCenterX) < prevSpanX && std::abs(deltaCenterY) < prevSpanY)
                {
                    canReproject = true;
                }
            }
        }

        // 3. Motion-compensated temporal accumulation (with 3x3 neighborhood clamping) + glyph hysteresis.
        std::vector<AsciiCellHistory> nextCells(cellCount);
        const bool useTrueColor = (resolvedColorMode == AsciiColorMode::TrueColor);
        const bool useAnsi256 = (resolvedColorMode == AsciiColorMode::Ansi256);
        const bool useColor = useTrueColor || useAnsi256;

        std::string out;
        const size_t bytesPerCell = useTrueColor ? 16u : (useAnsi256 ? 8u : 1u);
        out.reserve(cellCount * bytesPerCell + static_cast<size_t>(rows) * 8u);

        constexpr float kCurrentWeight = 0.45f;
        constexpr float kHistoryWeight = 1.0f - kCurrentWeight;
        constexpr float kHysteresis = 0.34f;

        for (int ry = 0; ry < rows; ++ry)
        {
            const size_t cellRowOffset = static_cast<size_t>(ry) * static_cast<size_t>(cols);
            bool hasActiveColor = false;
            uint8_t lastR = 0;
            uint8_t lastG = 0;
            uint8_t lastB = 0;
            uint8_t lastAnsi = 0;

            const double v = 0.5 - (static_cast<double>(ry) + 0.5) / static_cast<double>(rows);

            for (int cx = 0; cx < cols; ++cx)
            {
                const size_t cellIdx = cellRowOffset + static_cast<size_t>(cx);
                AsciiCellHistory filtered = currCells[cellIdx];
                bool hasReprojectedPrev = false;
                size_t reprojectedPrevIdx = 0;

                if (canReproject)
                {
                    const double u = (static_cast<double>(cx) + 0.5) / static_cast<double>(cols) - 0.5;
                    const double relPrevX = deltaCenterX + u * currSpanX;
                    const double relPrevY = deltaCenterY + v * currSpanY;
                    const double prevCx = (relPrevX / prevSpanX + 0.5) * static_cast<double>(cols) - 0.5;
                    const double prevRy = (0.5 - relPrevY / prevSpanY) * static_cast<double>(rows) - 0.5;

                    if (prevCx >= 0.0 && prevCx <= static_cast<double>(cols - 1) &&
                        prevRy >= 0.0 && prevRy <= static_cast<double>(rows - 1))
                    {
                        const int ix0 = static_cast<int>(std::floor(prevCx));
                        const int iy0 = static_cast<int>(std::floor(prevRy));
                        const int ix1 = std::min(cols - 1, ix0 + 1);
                        const int iy1 = std::min(rows - 1, iy0 + 1);
                        const float fx = static_cast<float>(prevCx - static_cast<double>(ix0));
                        const float fy = static_cast<float>(prevRy - static_cast<double>(iy0));

                        const auto& c00 = temporalState->cells[static_cast<size_t>(iy0) * static_cast<size_t>(cols) + static_cast<size_t>(ix0)];
                        const auto& c10 = temporalState->cells[static_cast<size_t>(iy0) * static_cast<size_t>(cols) + static_cast<size_t>(ix1)];
                        const auto& c01 = temporalState->cells[static_cast<size_t>(iy1) * static_cast<size_t>(cols) + static_cast<size_t>(ix0)];
                        const auto& c11 = temporalState->cells[static_cast<size_t>(iy1) * static_cast<size_t>(cols) + static_cast<size_t>(ix1)];

                        const int nearestPrevX = std::clamp(static_cast<int>(std::lround(prevCx)), 0, cols - 1);
                        const int nearestPrevY = std::clamp(static_cast<int>(std::lround(prevRy)), 0, rows - 1);
                        reprojectedPrevIdx = std::min<size_t>(
                            temporalState->cells[static_cast<size_t>(nearestPrevY) * static_cast<size_t>(cols) + static_cast<size_t>(nearestPrevX)].rampIdx,
                            maxRampIdx);
                        hasReprojectedPrev = true;

                        const float w00 = (1.0f - fx) * (1.0f - fy);
                        const float w10 = fx * (1.0f - fy);
                        const float w01 = (1.0f - fx) * fy;
                        const float w11 = fx * fy;

                        const float histPos = w00 * c00.rampPos + w10 * c10.rampPos + w01 * c01.rampPos + w11 * c11.rampPos;
                        const float histR = w00 * c00.linR + w10 * c10.linR + w01 * c01.linR + w11 * c11.linR;
                        const float histG = w00 * c00.linG + w10 * c10.linG + w01 * c01.linG + w11 * c11.linG;
                        const float histB = w00 * c00.linB + w10 * c10.linB + w01 * c01.linB + w11 * c11.linB;

                        // Clamp reprojected history to current 3x3 neighborhood to eliminate motion ghosting.
                        float minPos = filtered.rampPos;
                        float maxPos = filtered.rampPos;
                        float minR = filtered.linR;
                        float maxR = filtered.linR;
                        float minG = filtered.linG;
                        float maxG = filtered.linG;
                        float minB = filtered.linB;
                        float maxB = filtered.linB;

                        const int ny0 = std::max(0, ry - 1);
                        const int ny1 = std::min(rows - 1, ry + 1);
                        const int nx0 = std::max(0, cx - 1);
                        const int nx1 = std::min(cols - 1, cx + 1);
                        for (int ny = ny0; ny <= ny1; ++ny)
                        {
                            const size_t nRow = static_cast<size_t>(ny) * static_cast<size_t>(cols);
                            for (int nx = nx0; nx <= nx1; ++nx)
                            {
                                const auto& nb = currCells[nRow + static_cast<size_t>(nx)];
                                minPos = std::min(minPos, nb.rampPos);
                                maxPos = std::max(maxPos, nb.rampPos);
                                minR = std::min(minR, nb.linR);
                                maxR = std::max(maxR, nb.linR);
                                minG = std::min(minG, nb.linG);
                                maxG = std::max(maxG, nb.linG);
                                minB = std::min(minB, nb.linB);
                                maxB = std::max(maxB, nb.linB);
                            }
                        }

                        filtered.rampPos = kCurrentWeight * filtered.rampPos + kHistoryWeight * std::clamp(histPos, minPos, maxPos);
                        filtered.linR = kCurrentWeight * filtered.linR + kHistoryWeight * std::clamp(histR, minR, maxR);
                        filtered.linG = kCurrentWeight * filtered.linG + kHistoryWeight * std::clamp(histG, minG, maxG);
                        filtered.linB = kCurrentWeight * filtered.linB + kHistoryWeight * std::clamp(histB, minB, maxB);
                    }
                }

                const float clampedPos = std::clamp(filtered.rampPos, 0.0f, static_cast<float>(maxRampIdx));
                size_t rampIdx = std::clamp(
                    static_cast<size_t>(std::lround(clampedPos)),
                    static_cast<size_t>(0u),
                    maxRampIdx);

                if (hasReprojectedPrev)
                {
                    if (std::abs(clampedPos - static_cast<float>(reprojectedPrevIdx)) < 0.5f + kHysteresis)
                    {
                        rampIdx = reprojectedPrevIdx;
                    }
                }

                filtered.rampPos = clampedPos;
                filtered.rampIdx = static_cast<uint16_t>(rampIdx);
                nextCells[cellIdx] = filtered;

                const char ch = ramp[rampIdx];
                if (useColor && ch != ' ')
                {
                    const uint8_t outR = srgb.encode[static_cast<size_t>(std::clamp(filtered.linR, 0.0f, 1.0f) * static_cast<float>(maxEnc) + 0.5f)];
                    const uint8_t outG = srgb.encode[static_cast<size_t>(std::clamp(filtered.linG, 0.0f, 1.0f) * static_cast<float>(maxEnc) + 0.5f)];
                    const uint8_t outB = srgb.encode[static_cast<size_t>(std::clamp(filtered.linB, 0.0f, 1.0f) * static_cast<float>(maxEnc) + 0.5f)];

                    if (useTrueColor)
                    {
                        if (!hasActiveColor || outR != lastR || outG != lastG || outB != lastB)
                        {
                            AppendTrueColorFg(out, outR, outG, outB);
                            lastR = outR;
                            lastG = outG;
                            lastB = outB;
                            hasActiveColor = true;
                        }
                    }
                    else
                    {
                        const uint8_t code = RgbToAnsi256(outR, outG, outB);
                        if (!hasActiveColor || code != lastAnsi)
                        {
                            AppendAnsi256Fg(out, code);
                            lastAnsi = code;
                            hasActiveColor = true;
                        }
                    }
                }
                out.push_back(ch);
            }

            if (hasActiveColor)
            {
                out.append("\x1b[0m");
            }
            out.push_back('\n');
        }

        if (temporalState)
        {
            temporalState->valid = true;
            temporalState->cols = cols;
            temporalState->rows = rows;
            temporalState->charset.assign(ramp);
            temporalState->config = currentConfig;
            temporalState->cells = std::move(nextCells);
        }

        return out;
    }

    std::string RenderAsciiFrame(
        const std::vector<float>& iterations,
        const std::vector<uint32_t>& bgraPixels,
        int pixelWidth,
        int pixelHeight,
        int cols,
        int rows,
        std::string_view charset,
        AsciiColorMode resolvedColorMode)
    {
        FractalConfig cfg;
        cfg.width = pixelWidth;
        cfg.height = pixelHeight;
        return RenderAsciiFrameStabilized(
            iterations, bgraPixels, cfg, cols, rows, charset, resolvedColorMode, nullptr);
    }
}
