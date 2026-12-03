#include "ConsoleAscii.h"
#include "FractalCatalog.h"
#include "ViewStateJson.h"
#include "ViewportNavigation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace Mandelbrot
{
    namespace
    {
        uint64_t SplitMix64(uint64_t x) noexcept
        {
            x += 0x9E3779B97F4A7C15ULL;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
            return x ^ (x >> 31);
        }

        std::string FormatZoomAscii(double zoom)
        {
            std::ostringstream ss;
            ss.imbue(std::locale::classic());
            if (zoom < 10000.0 && zoom >= 0.01)
            {
                ss << std::fixed << std::setprecision(zoom < 10.0 ? 2 : 1) << zoom << "x";
            }
            else
            {
                ss << std::scientific << std::setprecision(2) << zoom << "x";
            }
            return ss.str();
        }

        std::string FormatCoordCompact(const BigFloat& value, double zoom)
        {
            const double depth = std::log10(std::max(1.0, zoom));
            const size_t decimals = static_cast<size_t>(std::clamp(std::ceil(depth) + 5.0, 6.0, 18.0));
            return value.ToString(decimals);
        }

        std::string ClipToWidth(std::string text, int maxCols)
        {
            if (maxCols <= 0) return {};
            const size_t limit = static_cast<size_t>(maxCols);
            if (text.size() <= limit) return text;
            if (limit <= 3u)
            {
                text.resize(limit);
                return text;
            }
            text.resize(limit - 3u);
            text.append("...");
            return text;
        }
    }

    void ConsoleAsciiOptions::Validate() const
    {
        if ((cols != 0 && (cols < MinConsoleCols || cols > MaxConsoleCols)) ||
            (rows != 0 && (rows < MinConsoleRows || rows > MaxConsoleRows)) ||
            !std::isfinite(charAspect) || charAspect < MinConsoleCharAspect || charAspect > MaxConsoleCharAspect ||
            fps < MinConsoleFps || fps > MaxConsoleFps ||
            maxDurationSeconds < 0 || maxDurationSeconds > 3600 ||
            maxFrames < 0 || maxFrames > 1000000 ||
            !std::isfinite(zoomSpeed) || zoomSpeed < MinConsoleZoomSpeed || zoomSpeed > MaxConsoleZoomSpeed ||
            !std::isfinite(start.zoom) || start.zoom < MandelbrotEngine::MinZoom || start.zoom > MandelbrotEngine::MaxZoom ||
            (endZoom.has_value() && (!std::isfinite(*endZoom) || *endZoom < MandelbrotEngine::MinZoom || *endZoom > MandelbrotEngine::MaxZoom)) ||
            start.maxIterations < 1 || (autoScaleIterations && baseIterations < 1) ||
            !std::isfinite(start.hpCenterX.ToDouble()) || !std::isfinite(start.hpCenterY.ToDouble()) ||
            !std::isfinite(targetX.ToDouble()) || !std::isfinite(targetY.ToDouble()) ||
            !palette.HasValidFrequencyAndPhase())
        {
            throw std::invalid_argument("Invalid Console ASCII dimensions, zoom, iteration, or playback parameters.");
        }
        if (charsetPreset == AsciiCharsetPreset::Custom && !IsValidAsciiCharset(customCharset))
        {
            throw std::invalid_argument("Invalid custom ASCII charset.");
        }
        if (!palette.HasValidLighting())
        {
            throw std::invalid_argument("Invalid 3D directional lighting parameters.");
        }
        if (once && (autoZoom || maxFrames > 1 || maxDurationSeconds > 0))
        {
            throw std::invalid_argument("Single-frame --once mode cannot be combined with animation or duration limits.");
        }
        if (maxFrames == 1 && autoZoom)
        {
            throw std::invalid_argument("--auto-zoom cannot be combined with --frames 1.");
        }
        if (autoTarget && (start.juliaSet || !zoomIn || (endZoom.has_value() && *endZoom <= start.zoom)))
        {
            throw std::invalid_argument("--auto-target requires zooming in on a non-Julia fractal.");
        }
    }

    std::string FormatConsoleHudPrimaryLine(
        const FractalConfig& config,
        const ColorTheme& theme,
        const ConsoleFrameStats& stats,
        int cols)
    {
        const std::wstring wideName = config.juliaSet
            ? (config.fractalType == FractalType::BurningShip ? L"Burning Ship Julia" : L"Julia")
            : GetFractalTypeName(config.fractalType);
        const std::string fractalName = detail::WideToAsciiLossy(wideName);
        const std::string themeName = detail::WideToAsciiLossy(GetPresetName(theme.CurrentPreset()));

        std::ostringstream ss;
        ss.imbue(std::locale::classic());
        ss << fractalName
           << " | Zoom: " << FormatZoomAscii(config.zoom)
           << " | ";

        if (stats.isZooming)
        {
            ss << "AUTO-ZOOM " << (stats.zoomIn ? "IN" : "OUT") << " "
               << std::fixed << std::setprecision(1) << stats.zoomSpeed << "x/s";
            if (stats.autoTarget && stats.zoomIn && !config.juliaSet)
            {
                ss << " [AUTO-TARGET]";
            }
        }
        else
        {
            ss << "PAUSED";
        }

        ss << " | Iter: " << config.maxIterations
           << " | Center: (" << FormatCoordCompact(config.hpCenterX, config.zoom)
           << ", " << FormatCoordCompact(config.hpCenterY, config.zoom) << ")"
           << " | " << themeName
           << " | " << std::fixed << std::setprecision(1) << (stats.computeMs + stats.colorMs) << "ms";
        if (stats.actualFps > 0.05)
        {
            ss << " (" << std::fixed << std::setprecision(1) << stats.actualFps << " fps)";
        }

        return ClipToWidth(ss.str(), cols);
    }

    std::string FormatConsoleHudControlsLine(int cols)
    {
        const std::string full =
            "[Space] Zoom  [E] Auto-Target  [V] Dir  [+/-] Step  [[/]] Speed  [WASD/Arrows] Pan  [F] Fractal  [T] Theme  [C] Color  [M] Chars  [R] Reset  [Q] Quit";
        if (cols >= static_cast<int>(full.size()))
        {
            return full;
        }
        const std::string medium =
            "[Space] Zoom [E] AutoTarget [V] Dir [+/-] Step [[/]] Spd [WASD] Pan [F] Frac [T] Theme [C] Color [R] Reset [Q] Quit";
        if (cols >= static_cast<int>(medium.size()))
        {
            return medium;
        }
        return ClipToWidth("[Space] Zoom [E] AutoTarget [+/-] Step [WASD] Pan [F/T/C/R] [Q] Quit", cols);
    }

    ConsoleAsciiSession::ConsoleAsciiSession(const ConsoleAsciiOptions& options, int initialCols, int initialRows)
        : m_options(options)
        , m_config(options.start)
        , m_displayedConfig(options.start)
        , m_engine(options.useGpu ? ExecutionMode::Gpu : ExecutionMode::Automatic)
        , m_isZooming(options.autoZoom)
        , m_zoomIn(options.zoomIn)
        , m_autoTarget(options.autoTarget && !options.start.juliaSet)
        , m_showHud(options.showHud && !options.quiet)
        , m_zoomSpeed(std::clamp(options.zoomSpeed, MinConsoleZoomSpeed, MaxConsoleZoomSpeed))
        , m_targetX(options.targetX)
        , m_targetY(options.targetY)
        , m_colorMode(options.colorMode)
        , m_charsetPreset(options.charsetPreset)
    {
        m_config.renderStride = 1;
        m_config.edgeRefine = false;
        RefreshCharset();
        Resize(initialCols, initialRows);
        SyncRecommendedIterations();
        m_displayedConfig = m_config;
    }

    void ConsoleAsciiSession::Resize(int cols, int rows)
    {
        const int clampedCols = std::clamp(cols, MinConsoleCols, MaxConsoleCols);
        const int clampedRows = std::clamp(rows, MinConsoleRows, MaxConsoleRows);
        int pixelW = 0;
        int pixelH = 0;
        ComputeAsciiSupersampleDimensions(clampedCols, clampedRows, m_options.charAspect, pixelW, pixelH);
        if (clampedCols != m_cols || clampedRows != m_rows || pixelW != m_config.width || pixelH != m_config.height)
        {
            m_temporalState.Reset();
        }
        m_cols = clampedCols;
        m_rows = clampedRows;
        m_config.width = pixelW;
        m_config.height = pixelH;
    }

    void ConsoleAsciiSession::RefreshCharset()
    {
        if (m_charsetPreset == AsciiCharsetPreset::Custom && IsValidAsciiCharset(m_options.customCharset))
        {
            m_charset = m_options.customCharset;
        }
        else
        {
            m_charset = GetAsciiCharset(m_charsetPreset);
        }
    }

    void ConsoleAsciiSession::SyncRecommendedIterations()
    {
        if (m_options.autoScaleIterations)
        {
            m_config.maxIterations = MandelbrotEngine::RecommendMaxIterations(
                m_config.zoom, m_config.fractalType, m_options.baseIterations);
        }
    }

    uint64_t ConsoleAsciiSession::NextRetargetSeed() noexcept
    {
        ++m_retargetCount;
        if (m_options.targetSeed == 0)
        {
            return 0;
        }
        const uint64_t mixed = SplitMix64(m_options.targetSeed ^ (m_retargetCount * 0x9E3779B97F4A7C15ULL));
        return (mixed == 0) ? 1ULL : mixed;
    }

    void ConsoleAsciiSession::PickAndApplyAutoTarget()
    {
        if (!m_hasRenderedFrame || m_iterations.empty() || m_displayedConfig.juliaSet)
        {
            m_targetX = m_config.hpCenterX;
            m_targetY = m_config.hpCenterY;
            m_hasActiveRandomTarget = false;
            return;
        }

        m_hasActiveRandomTarget = MandelbrotEngine::PickInterestingTarget(
            m_displayedConfig,
            m_iterations,
            m_targetX,
            m_targetY,
            NextRetargetSeed());
        m_retargetPanProgress = 0.0;
        m_framesSinceRetarget = 0;
    }

    std::string ConsoleAsciiSession::RenderFrame(
        double elapsedSeconds,
        double actualFps,
        AsciiColorMode resolvedColorMode,
        const std::atomic<bool>* cancelToken)
    {
        const size_t pixelCount = static_cast<size_t>(m_config.width) * static_cast<size_t>(m_config.height);
        if (m_iterations.size() != pixelCount)
        {
            m_iterations.resize(pixelCount);
        }
        if (m_pixels.size() != pixelCount)
        {
            m_pixels.resize(pixelCount);
        }

        const double computeMs = m_engine.Compute(m_config, m_iterations, cancelToken, &m_subpixelSamples);
        if (cancelToken && cancelToken->load(std::memory_order_relaxed))
        {
            return {};
        }

        const auto colorStart = std::chrono::steady_clock::now();
        m_options.palette.theme.Recolor(
            m_iterations,
            m_pixels.data(),
            pixelCount,
            m_options.palette,
            RecolorContext{ m_config.fractalType, m_config.width, &m_subpixelSamples, true });
        const std::string ascii = RenderAsciiFrameStabilized(
            m_iterations,
            m_pixels,
            m_config,
            m_cols,
            m_rows,
            m_charset,
            resolvedColorMode,
            &m_temporalState);
        const auto colorEnd = std::chrono::steady_clock::now();
        const double colorMs = std::chrono::duration<double, std::milli>(colorEnd - colorStart).count();

        m_displayedConfig = m_config;
        m_hasRenderedFrame = true;
        ++m_frameIndex;

        // Match GUI auto-retarget logic (MainWindow.xaml.cpp): check after completed frames with cooldown.
        if (m_isZooming && m_autoTarget && m_zoomIn && !m_config.juliaSet)
        {
            ++m_framesSinceRetarget;
            const int retargetCooldown = std::clamp(m_options.fps / 2, 5, 15);
            if (!m_hasActiveRandomTarget ||
                (m_framesSinceRetarget >= retargetCooldown &&
                 MandelbrotEngine::ShouldRetargetZoom(m_displayedConfig, m_iterations, m_targetX, m_targetY)))
            {
                PickAndApplyAutoTarget();
            }
        }

        m_lastStats.cols = m_cols;
        m_lastStats.rows = m_rows;
        m_lastStats.pixelWidth = m_config.width;
        m_lastStats.pixelHeight = m_config.height;
        m_lastStats.computeMs = computeMs;
        m_lastStats.colorMs = colorMs;
        m_lastStats.actualFps = actualFps;
        m_lastStats.elapsedSeconds = elapsedSeconds;
        m_lastStats.frameIndex = m_frameIndex;
        m_lastStats.isZooming = m_isZooming;
        m_lastStats.zoomIn = m_zoomIn;
        m_lastStats.autoTarget = m_autoTarget;
        m_lastStats.zoomSpeed = m_zoomSpeed;
        m_lastStats.activeColorMode = resolvedColorMode;

        return ascii;
    }

    bool ConsoleAsciiSession::StepAutoZoom(double dtSeconds)
    {
        if (!m_isZooming)
        {
            return false;
        }

        const double dt = std::clamp(dtSeconds, 0.005, 0.25);
        const double boundZoom = m_options.endZoom.value_or(m_zoomIn ? MandelbrotEngine::MaxZoom : MandelbrotEngine::MinZoom);

        if ((m_zoomIn && m_config.zoom >= boundZoom - 1e-12 * std::max(1.0, boundZoom)) ||
            (!m_zoomIn && m_config.zoom <= boundZoom + 1e-12 * std::max(1.0, boundZoom)))
        {
            m_isZooming = false;
            m_reachedZoomBound = true;
            return false;
        }

        const double exponent = (m_zoomIn ? 1.0 : -1.0) * m_zoomSpeed * dt;
        double factor = std::pow(2.0, exponent);
        bool hitExplicitEnd = false;

        if (m_options.endZoom.has_value())
        {
            const double targetEnd = *m_options.endZoom;
            const double candidateZoom = m_config.zoom * factor;
            if (m_zoomIn && candidateZoom >= targetEnd)
            {
                factor = targetEnd / std::max(m_config.zoom, MandelbrotEngine::MinZoom);
                hitExplicitEnd = true;
            }
            else if (!m_zoomIn && candidateZoom <= targetEnd)
            {
                factor = targetEnd / std::max(m_config.zoom, MandelbrotEngine::MinZoom);
                hitExplicitEnd = true;
            }
        }

        // Smoothstep pan blending after auto-retarget, matching GUI MainWindow.xaml.cpp.
        m_retargetPanProgress = std::min(1.0, m_retargetPanProgress + dt / 0.40);
        const double s = m_retargetPanProgress;
        const double panBlend = std::clamp(s * s * (3.0 - 2.0 * s), 0.08, 1.0);

        const bool engineCanContinue = MandelbrotEngine::StepZoomAnimation(
            m_config, m_targetX, m_targetY, factor, panBlend);
        SyncRecommendedIterations();

        const bool stillGoing = engineCanContinue && !hitExplicitEnd;
        if (!stillGoing)
        {
            m_isZooming = false;
            m_reachedZoomBound = true;
        }
        return stillGoing;
    }

    bool ConsoleAsciiSession::ApplyKeyAction(ConsoleKeyAction action)
    {
        switch (action)
        {
        case ConsoleKeyAction::None:
            return true;

        case ConsoleKeyAction::Quit:
            return false;

        case ConsoleKeyAction::ToggleAutoZoom:
            m_isZooming = !m_isZooming;
            m_reachedZoomBound = false;
            if (m_isZooming)
            {
                if (m_autoTarget && m_zoomIn && !m_config.juliaSet)
                {
                    if (!m_hasActiveRandomTarget ||
                        (m_hasRenderedFrame &&
                         MandelbrotEngine::ShouldRetargetZoom(m_displayedConfig, m_iterations, m_targetX, m_targetY)))
                    {
                        PickAndApplyAutoTarget();
                    }
                }
            }
            return true;

        case ConsoleKeyAction::ToggleAutoTarget:
            if (!m_config.juliaSet)
            {
                m_autoTarget = !m_autoTarget;
                if (m_autoTarget && m_zoomIn && m_hasRenderedFrame)
                {
                    PickAndApplyAutoTarget();
                }
                else if (!m_autoTarget)
                {
                    m_targetX = m_config.hpCenterX;
                    m_targetY = m_config.hpCenterY;
                    m_hasActiveRandomTarget = false;
                    m_retargetPanProgress = 1.0;
                }
            }
            return true;

        case ConsoleKeyAction::ToggleDirection:
            m_zoomIn = !m_zoomIn;
            m_reachedZoomBound = false;
            if (m_zoomIn && m_autoTarget && !m_config.juliaSet && m_hasRenderedFrame)
            {
                PickAndApplyAutoTarget();
            }
            return true;

        case ConsoleKeyAction::ZoomInStep:
            MandelbrotEngine::ZoomViewport(
                m_config, 2.0,
                (static_cast<double>(m_config.width) - 1.0) * 0.5,
                (static_cast<double>(m_config.height) - 1.0) * 0.5);
            m_targetX = m_config.hpCenterX;
            m_targetY = m_config.hpCenterY;
            m_hasActiveRandomTarget = false;
            m_reachedZoomBound = false;
            SyncRecommendedIterations();
            return true;

        case ConsoleKeyAction::ZoomOutStep:
            MandelbrotEngine::ZoomViewport(
                m_config, 0.5,
                (static_cast<double>(m_config.width) - 1.0) * 0.5,
                (static_cast<double>(m_config.height) - 1.0) * 0.5);
            m_targetX = m_config.hpCenterX;
            m_targetY = m_config.hpCenterY;
            m_hasActiveRandomTarget = false;
            m_reachedZoomBound = false;
            SyncRecommendedIterations();
            return true;

        case ConsoleKeyAction::SpeedUp:
            m_zoomSpeed = std::clamp(m_zoomSpeed + 0.25, MinConsoleZoomSpeed, MaxConsoleZoomSpeed);
            return true;

        case ConsoleKeyAction::SpeedDown:
            m_zoomSpeed = std::clamp(m_zoomSpeed - 0.25, MinConsoleZoomSpeed, MaxConsoleZoomSpeed);
            return true;

        case ConsoleKeyAction::PanLeft:
        case ConsoleKeyAction::PanRight:
        case ConsoleKeyAction::PanUp:
        case ConsoleKeyAction::PanDown:
        {
            const double panStepX = std::max(1.0, static_cast<double>(m_config.width) * 0.12);
            const double panStepY = std::max(1.0, static_cast<double>(m_config.height) * 0.12);
            double dxPx = 0.0;
            double dyPx = 0.0;
            if (action == ConsoleKeyAction::PanLeft)  dxPx = panStepX;
            if (action == ConsoleKeyAction::PanRight) dxPx = -panStepX;
            if (action == ConsoleKeyAction::PanUp)    dyPx = panStepY;
            if (action == ConsoleKeyAction::PanDown)  dyPx = -panStepY;

            const BigFloat startX = m_config.hpCenterX;
            const BigFloat startY = m_config.hpCenterY;
            MandelbrotEngine::PanViewport(m_config, startX, startY, dxPx, dyPx);
            m_targetX = m_config.hpCenterX;
            m_targetY = m_config.hpCenterY;
            m_hasActiveRandomTarget = false;
            m_retargetPanProgress = 1.0;
            return true;
        }

        case ConsoleKeyAction::NextFractal:
        {
            const auto& all = GetAllFractalTypes();
            if (!all.empty())
            {
                auto it = std::find(all.begin(), all.end(), m_config.fractalType);
                const size_t nextIdx = (it == all.end()) ? 0u : ((static_cast<size_t>(it - all.begin()) + 1u) % all.size());
                m_config.fractalType = all[nextIdx];
                m_config.juliaSet = false;
                const auto& bms = GetBookmarks(m_config.fractalType);
                if (!bms.empty())
                {
                    m_config.SetCenter(bms[0].centerX, bms[0].centerY);
                    m_config.zoom = bms[0].zoom;
                }
                else
                {
                    m_config.SetCenter(-0.75, 0.0);
                    m_config.zoom = 1.0;
                }
                m_targetX = m_config.hpCenterX;
                m_targetY = m_config.hpCenterY;
                m_hasActiveRandomTarget = false;
                m_hasRenderedFrame = false;
                m_reachedZoomBound = false;
                m_temporalState.Reset();
                m_engine.InvalidateDeepCache();
                SyncRecommendedIterations();
            }
            return true;
        }

        case ConsoleKeyAction::NextTheme:
        {
            const auto& presets = GetAllPresets();
            if (!presets.empty())
            {
                auto& theme = m_options.palette.theme;
                auto it = std::find(presets.begin(), presets.end(), theme.CurrentPreset());
                const size_t nextIdx = (it == presets.end()) ? 0u : ((static_cast<size_t>(it - presets.begin()) + 1u) % presets.size());
                theme.SetPreset(presets[nextIdx]);
                m_temporalState.Reset();
            }
            return true;
        }

        case ConsoleKeyAction::CycleColorMode:
            switch (m_colorMode)
            {
            case AsciiColorMode::Auto:
            case AsciiColorMode::TrueColor:
                m_colorMode = AsciiColorMode::Ansi256;
                break;
            case AsciiColorMode::Ansi256:
                m_colorMode = AsciiColorMode::None;
                break;
            case AsciiColorMode::None:
            default:
                m_colorMode = AsciiColorMode::TrueColor;
                break;
            }
            return true;

        case ConsoleKeyAction::CycleCharset:
            switch (m_charsetPreset)
            {
            case AsciiCharsetPreset::Standard: m_charsetPreset = AsciiCharsetPreset::Dense; break;
            case AsciiCharsetPreset::Dense:    m_charsetPreset = AsciiCharsetPreset::Detailed; break;
            case AsciiCharsetPreset::Detailed: m_charsetPreset = AsciiCharsetPreset::Simple; break;
            case AsciiCharsetPreset::Simple:
            case AsciiCharsetPreset::Custom:
            default:                           m_charsetPreset = AsciiCharsetPreset::Standard; break;
            }
            RefreshCharset();
            m_temporalState.Reset();
            return true;

        case ConsoleKeyAction::ToggleHud:
            m_showHud = !m_showHud;
            return true;

        case ConsoleKeyAction::ResetView:
        {
            m_config = m_options.start;
            m_config.renderStride = 1;
            m_config.edgeRefine = false;
            ComputeAsciiSupersampleDimensions(m_cols, m_rows, m_options.charAspect, m_config.width, m_config.height);
            m_autoTarget = m_options.autoTarget && !m_options.start.juliaSet;
            m_zoomIn = m_options.zoomIn;
            m_targetX = m_options.targetX;
            m_targetY = m_options.targetY;
            m_hasActiveRandomTarget = false;
            m_hasRenderedFrame = false;
            m_reachedZoomBound = false;
            m_retargetPanProgress = 1.0;
            m_temporalState.Reset();
            m_engine.InvalidateDeepCache();
            SyncRecommendedIterations();
            return true;
        }

        default:
            return true;
        }
    }
}
