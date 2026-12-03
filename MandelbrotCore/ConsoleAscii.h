#pragma once
#include "AsciiRasterizer.h"
#include "PaletteSettings.h"
#include "MandelbrotEngine.h"
#include <atomic>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Mandelbrot
{
    inline constexpr int DefaultConsoleCols = 100;
    inline constexpr int DefaultConsoleRows = 32;
    inline constexpr int MinConsoleCols = 10;
    inline constexpr int MaxConsoleCols = 512;
    inline constexpr int MinConsoleRows = 5;
    inline constexpr int MaxConsoleRows = 256;
    inline constexpr int DefaultConsoleFps = 15;
    inline constexpr int MinConsoleFps = 1;
    inline constexpr int MaxConsoleFps = 60;
    inline constexpr double MinConsoleZoomSpeed = 0.2;
    inline constexpr double MaxConsoleZoomSpeed = 5.0;

    enum class ConsoleKeyAction
    {
        None = 0,
        Quit,
        ToggleAutoZoom,
        ToggleAutoTarget,
        ToggleDirection,
        ZoomInStep,
        ZoomOutStep,
        SpeedUp,
        SpeedDown,
        PanLeft,
        PanRight,
        PanUp,
        PanDown,
        NextFractal,
        NextTheme,
        CycleColorMode,
        CycleCharset,
        ToggleHud,
        ResetView
    };

    struct ConsoleAsciiOptions
    {
        FractalConfig start;
        PaletteSettings palette{};

        // Terminal grid dimensions (0 = auto-detect from console window, fallback to defaults)
        int cols{ 0 };
        int rows{ 0 };
        double charAspect{ DefaultConsoleCharAspect };

        // ASCII rendering style
        AsciiCharsetPreset charsetPreset{ AsciiCharsetPreset::Standard };
        std::string customCharset;
        AsciiColorMode colorMode{ AsciiColorMode::Auto };
        bool showHud{ true };

        // Auto-zoom & target configuration (matching GUI)
        bool autoZoom{ false };
        bool zoomIn{ true };
        double zoomSpeed{ 1.0 }; // octaves/sec
        std::optional<double> endZoom;
        BigFloat targetX{ -0.75 };
        BigFloat targetY{ 0.0 };
        bool autoTarget{ false };
        uint64_t targetSeed{ 0 };

        // Iteration & compute settings
        bool autoScaleIterations{ true };
        int baseIterations{ 500 };
        bool useGpu{ false };

        // Live playback settings
        int fps{ DefaultConsoleFps };
        int maxDurationSeconds{ 0 }; // 0 = unlimited until quit or endZoom/maxFrames reached
        int maxFrames{ 0 };          // 0 = unlimited
        bool once{ false };
        bool quiet{ false };

        void Validate() const;
    };

    struct ConsoleFrameStats
    {
        int cols{ 0 };
        int rows{ 0 };
        int pixelWidth{ 0 };
        int pixelHeight{ 0 };
        double computeMs{ 0.0 };
        double colorMs{ 0.0 };
        double actualFps{ 0.0 };
        double elapsedSeconds{ 0.0 };
        uint64_t frameIndex{ 0 };
        bool isZooming{ false };
        bool zoomIn{ true };
        bool autoTarget{ false };
        double zoomSpeed{ 1.0 };
        AsciiColorMode activeColorMode{ AsciiColorMode::None };
    };

    // Formats the live telemetry status line (and optional interactive controls hint line) clipped to `cols`.
    std::string FormatConsoleHudPrimaryLine(
        const FractalConfig& config,
        const ColorTheme& theme,
        const ConsoleFrameStats& stats,
        int cols);

    std::string FormatConsoleHudControlsLine(int cols);

    // Stateful controller for console ASCII rendering, live auto-zoom, auto-target exploration,
    // and interactive keyboard navigation. Decoupled from OS terminal I/O for full unit testing.
    class ConsoleAsciiSession
    {
    public:
        explicit ConsoleAsciiSession(const ConsoleAsciiOptions& options, int initialCols, int initialRows);

        void Resize(int cols, int rows);

        // Computes and renders the current view to an ASCII frame string.
        std::string RenderFrame(
            double elapsedSeconds,
            double actualFps,
            AsciiColorMode resolvedColorMode,
            const std::atomic<bool>* cancelToken = nullptr);

        // Advances auto-zoom by `dtSeconds`. Returns true if auto-zoom remains active after the step.
        bool StepAutoZoom(double dtSeconds);

        // Applies an interactive keyboard command. Returns false if the session should quit.
        bool ApplyKeyAction(ConsoleKeyAction action);

        const FractalConfig& Config() const noexcept { return m_config; }
        const FractalConfig& DisplayedConfig() const noexcept { return m_displayedConfig; }
        const ColorTheme& Theme() const noexcept { return m_options.palette.theme; }
        const ConsoleFrameStats& LastStats() const noexcept { return m_lastStats; }
        const BigFloat& TargetX() const noexcept { return m_targetX; }
        const BigFloat& TargetY() const noexcept { return m_targetY; }

        int Cols() const noexcept { return m_cols; }
        int Rows() const noexcept { return m_rows; }
        bool IsZooming() const noexcept { return m_isZooming; }
        bool IsZoomIn() const noexcept { return m_zoomIn; }
        bool IsAutoTarget() const noexcept { return m_autoTarget; }
        bool ShowHud() const noexcept { return m_showHud; }
        bool ReachedZoomBound() const noexcept { return m_reachedZoomBound; }
        double ZoomSpeed() const noexcept { return m_zoomSpeed; }
        AsciiColorMode PreferredColorMode() const noexcept { return m_colorMode; }
        std::string_view ActiveCharset() const noexcept { return m_charset; }

    private:
        void PickAndApplyAutoTarget();
        uint64_t NextRetargetSeed() noexcept;
        void SyncRecommendedIterations();
        void RefreshCharset();

        ConsoleAsciiOptions m_options;
        FractalConfig m_config;
        FractalConfig m_displayedConfig;
        MandelbrotEngine m_engine;
        std::vector<float> m_iterations;
        std::vector<SubpixelSamples> m_subpixelSamples;
        std::vector<uint32_t> m_pixels;
        AsciiTemporalState m_temporalState;

        int m_cols{ DefaultConsoleCols };
        int m_rows{ DefaultConsoleRows };
        bool m_isZooming{ false };
        bool m_zoomIn{ true };
        bool m_autoTarget{ false };
        bool m_showHud{ true };
        bool m_reachedZoomBound{ false };
        double m_zoomSpeed{ 1.0 };

        BigFloat m_targetX;
        BigFloat m_targetY;
        bool m_hasActiveRandomTarget{ false };
        double m_retargetPanProgress{ 1.0 };
        int m_framesSinceRetarget{ 0 };
        uint64_t m_retargetCount{ 0 };
        uint64_t m_frameIndex{ 0 };
        bool m_hasRenderedFrame{ false };

        AsciiColorMode m_colorMode{ AsciiColorMode::Auto };
        AsciiCharsetPreset m_charsetPreset{ AsciiCharsetPreset::Standard };
        std::string m_charset;
        ConsoleFrameStats m_lastStats{};
    };

    // Runs Console ASCII mode (static snapshot or live auto-zoom/interactive terminal loop).
    // Returns 0 on normal completion, 1 on failure, or 130 if canceled via `externalCancel`.
    int RunConsoleAsciiCli(
        const ConsoleAsciiOptions& options,
        std::ostream& out,
        std::wostream& err,
        const std::atomic<bool>* externalCancel = nullptr,
        bool interactiveTerminal = false);
}
