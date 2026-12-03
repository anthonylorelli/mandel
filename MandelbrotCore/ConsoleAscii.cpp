#include "ConsoleAscii.h"
#include "ConsoleTerminal.h"
#include "ViewStateJson.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace Mandelbrot
{
    int RunConsoleAsciiCli(
        const ConsoleAsciiOptions& options,
        std::ostream& out,
        std::wostream& err,
        const std::atomic<bool>* externalCancel,
        bool interactiveTerminal)
    {
        try
        {
            if (externalCancel && externalCancel->load(std::memory_order_relaxed))
            {
                return 130;
            }

            const bool isRealStdout = (&out == &std::cout);
            const bool singleSnapshot = options.once ||
                options.maxFrames == 1 ||
                (!interactiveTerminal && !options.autoZoom && options.maxFrames == 0 && options.maxDurationSeconds == 0);

            const bool useInteractiveScreen = interactiveTerminal && !singleSnapshot;
            detail::ScopedTerminalSession terminal(out, useInteractiveScreen, interactiveTerminal, isRealStdout);
            const bool vtEnabled = terminal.VtEnabled();

            auto resolveDimensions = [&](bool showHud, int& outCols, int& outCanvasRows, int& outHudRows)
            {
                int termCols = DefaultConsoleCols;
                int termRows = DefaultConsoleRows;
                if (isRealStdout && interactiveTerminal)
                {
                    detail::QueryRealTerminalSize(termCols, termRows);
                }

                const int targetCols = (options.cols > 0)
                    ? std::clamp(options.cols, MinConsoleCols, MaxConsoleCols)
                    : termCols;
                const int totalRows = (options.rows > 0)
                    ? std::clamp(options.rows, MinConsoleRows, MaxConsoleRows)
                    : termRows;

                outCols = targetCols;
                if (useInteractiveScreen)
                {
                    outHudRows = detail::ComputeHudRowCount(totalRows, showHud, true);
                    outCanvasRows = std::max(MinConsoleRows, totalRows - outHudRows);
                    if (outCanvasRows + outHudRows > totalRows)
                    {
                        outHudRows = std::max(0, totalRows - outCanvasRows);
                    }
                }
                else
                {
                    outHudRows = showHud ? 1 : 0;
                    outCanvasRows = totalRows;
                }
            };

            int cols = DefaultConsoleCols;
            int canvasRows = DefaultConsoleRows;
            int hudRows = 0;
            resolveDimensions(options.showHud && !options.quiet, cols, canvasRows, hudRows);

            ConsoleAsciiSession session(options, cols, canvasRows);

            if (singleSnapshot)
            {
                const AsciiColorMode colorMode = detail::ResolveColorMode(
                    session.PreferredColorMode(), interactiveTerminal, interactiveTerminal ? vtEnabled : true);
                const std::string frame = session.RenderFrame(0.0, 0.0, colorMode, externalCancel);
                if (externalCancel && externalCancel->load(std::memory_order_relaxed))
                {
                    return 130;
                }
                out.write(frame.data(), static_cast<std::streamsize>(frame.size()));
                if (session.ShowHud())
                {
                    const std::string hud = FormatConsoleHudPrimaryLine(
                        session.DisplayedConfig(), session.Theme(), session.LastStats(), session.Cols());
                    out << hud << "\n";
                }
                out.flush();
                return 0;
            }

            const auto startTime = std::chrono::steady_clock::now();
            auto lastStepTime = startTime;
            const int targetFps = std::clamp(options.fps, MinConsoleFps, MaxConsoleFps);
            const auto frameBudget = std::chrono::microseconds(1000000 / targetFps);
            const bool realTimePacing = interactiveTerminal || options.maxDurationSeconds > 0;
            double smoothedFps = static_cast<double>(targetFps);

            int renderedFrames = 0;
            for (;;)
            {
                if (externalCancel && externalCancel->load(std::memory_order_relaxed))
                {
                    return 130;
                }

                // Poll all queued keyboard inputs before rendering the next frame.
                if (useInteractiveScreen)
                {
                    for (;;)
                    {
                        const ConsoleKeyAction action = terminal.PollKey();
                        if (action == ConsoleKeyAction::None) break;
                        if (!session.ApplyKeyAction(action))
                        {
                            return 0;
                        }
                    }
                }

                // Track dynamic terminal resize and HUD visibility changes.
                if (useInteractiveScreen)
                {
                    int newCols = cols;
                    int newCanvasRows = canvasRows;
                    int newHudRows = hudRows;
                    resolveDimensions(session.ShowHud(), newCols, newCanvasRows, newHudRows);
                    if (newCols != cols || newCanvasRows != canvasRows || newHudRows != hudRows)
                    {
                        cols = newCols;
                        canvasRows = newCanvasRows;
                        hudRows = newHudRows;
                        session.Resize(cols, canvasRows);
                    }
                }

                const auto frameStart = std::chrono::steady_clock::now();
                const double elapsedSeconds = realTimePacing
                    ? std::chrono::duration<double>(frameStart - startTime).count()
                    : static_cast<double>(renderedFrames) / static_cast<double>(targetFps);

                const AsciiColorMode colorMode = detail::ResolveColorMode(
                    session.PreferredColorMode(), useInteractiveScreen, useInteractiveScreen ? vtEnabled : true);

                const std::string asciiFrame = session.RenderFrame(elapsedSeconds, smoothedFps, colorMode, externalCancel);
                if (externalCancel && externalCancel->load(std::memory_order_relaxed))
                {
                    return 130;
                }

                if (useInteractiveScreen)
                {
                    std::string screen;
                    screen.reserve(asciiFrame.size() + static_cast<size_t>(cols) * 4u + 128u);
                    if (vtEnabled)
                    {
                        screen.append("\x1b[H");
                    }
                    else
                    {
                        terminal.MoveCursorHomeFallback();
                    }

                    // Emit fractal lines with clear-to-EOL so resizing or shorter lines never leave artifacts.
                    if (vtEnabled)
                    {
                        size_t pos = 0;
                        int lineCount = 0;
                        while (pos < asciiFrame.size())
                        {
                            const size_t nl = asciiFrame.find('\n', pos);
                            const size_t end = (nl == std::string::npos) ? asciiFrame.size() : nl;
                            screen.append(asciiFrame, pos, end - pos);
                            screen.append("\x1b[K");
                            ++lineCount;
                            if (lineCount < canvasRows || hudRows > 0)
                            {
                                screen.push_back('\n');
                            }
                            if (nl == std::string::npos) break;
                            pos = nl + 1;
                        }
                    }
                    else
                    {
                        screen.append(asciiFrame);
                    }

                    if (hudRows >= 1)
                    {
                        const std::string line1 = FormatConsoleHudPrimaryLine(
                            session.DisplayedConfig(), session.Theme(), session.LastStats(), cols);
                        if (vtEnabled) screen.append("\x1b[0m\x1b[7m");
                        screen.append(line1);
                        if (static_cast<int>(line1.size()) < cols)
                        {
                            screen.append(static_cast<size_t>(cols - static_cast<int>(line1.size())), ' ');
                        }
                        if (vtEnabled) screen.append("\x1b[0m\x1b[K");
                    }
                    if (hudRows >= 2)
                    {
                        screen.push_back('\n');
                        const std::string line2 = FormatConsoleHudControlsLine(cols);
                        if (vtEnabled) screen.append("\x1b[2m");
                        screen.append(line2);
                        if (vtEnabled) screen.append("\x1b[0m\x1b[K");
                    }
                    if (vtEnabled)
                    {
                        // Clear any trailing rows left behind after shrinking the HUD or terminal height.
                        screen.append("\x1b[J");
                    }

                    out.write(screen.data(), static_cast<std::streamsize>(screen.size()));
                    out.flush();
                }
                else
                {
                    if (renderedFrames > 0)
                    {
                        out.put('\n');
                    }
                    out.write(asciiFrame.data(), static_cast<std::streamsize>(asciiFrame.size()));
                    if (session.ShowHud())
                    {
                        const std::string hud = FormatConsoleHudPrimaryLine(
                            session.DisplayedConfig(), session.Theme(), session.LastStats(), cols);
                        out << hud << "\n";
                    }
                    out.flush();
                }

                ++renderedFrames;

                if (options.maxFrames > 0 && renderedFrames >= options.maxFrames)
                {
                    break;
                }

                if (options.maxDurationSeconds > 0)
                {
                    const double nowElapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count();
                    if (nowElapsed >= static_cast<double>(options.maxDurationSeconds))
                    {
                        break;
                    }
                }

                // If auto-zoom reached an explicit --end-zoom or zoom limit:
                // in non-interactive or bounded runs exit cleanly; in interactive terminal stay open so user can inspect/quit.
                if (session.ReachedZoomBound() && (!useInteractiveScreen || !isRealStdout || options.endZoom.has_value()))
                {
                    break;
                }

                // Frame pacing with responsive input polling during sleep.
                if (realTimePacing)
                {
                    const auto nextTarget = frameStart + frameBudget;
                    while (std::chrono::steady_clock::now() < nextTarget)
                    {
                        if (externalCancel && externalCancel->load(std::memory_order_relaxed))
                        {
                            return 130;
                        }
                        if (useInteractiveScreen)
                        {
                            const ConsoleKeyAction action = terminal.PollKey();
                            if (action != ConsoleKeyAction::None)
                            {
                                if (!session.ApplyKeyAction(action))
                                {
                                    return 0;
                                }
                                break;
                            }
                        }
                        const auto remaining = nextTarget - std::chrono::steady_clock::now();
                        if (remaining <= std::chrono::microseconds::zero()) break;
                        const auto slice = std::min(remaining, std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::milliseconds(15)));
                        std::this_thread::sleep_for(slice);
                    }
                    const auto afterPace = std::chrono::steady_clock::now();
                    const double stepDt = std::chrono::duration<double>(afterPace - lastStepTime).count();
                    lastStepTime = afterPace;

                    const double frameSecs = std::chrono::duration<double>(afterPace - frameStart).count();
                    if (frameSecs > 1e-4)
                    {
                        const double instFps = 1.0 / frameSecs;
                        smoothedFps = (renderedFrames == 1) ? instFps : (0.8 * smoothedFps + 0.2 * instFps);
                    }

                    if (session.IsZooming())
                    {
                        session.StepAutoZoom(stepDt);
                    }
                }
                else
                {
                    const double fixedDt = 1.0 / static_cast<double>(targetFps);
                    if (session.IsZooming())
                    {
                        session.StepAutoZoom(fixedDt);
                    }
                }

                // In non-real-time / non-interactive stream tests without maxFrames/duration/endZoom, don't spin forever.
                if (!isRealStdout && options.maxFrames == 0 && options.maxDurationSeconds == 0 && !options.endZoom.has_value())
                {
                    break;
                }
            }

            return 0;
        }
        catch (const std::exception& e)
        {
            err << L"Console ASCII mode failed: " << detail::Utf8ToWide(e.what()) << L"\n";
            err.flush();
            return 1;
        }
        catch (...)
        {
            err << L"Console ASCII mode failed: Unexpected error.\n";
            err.flush();
            return 1;
        }
    }
}
