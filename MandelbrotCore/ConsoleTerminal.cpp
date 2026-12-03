#include "ConsoleTerminal.h"

#ifndef _WIN32
#include <sys/ioctl.h>
#include <sys/select.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <ostream>

namespace Mandelbrot::detail
{
    namespace
    {
        ConsoleKeyAction MapArrowSuffix(char ch) noexcept
        {
            switch (ch)
            {
            case 'A': return ConsoleKeyAction::PanUp;
            case 'B': return ConsoleKeyAction::PanDown;
            case 'C': return ConsoleKeyAction::PanRight;
            case 'D': return ConsoleKeyAction::PanLeft;
            default:  return ConsoleKeyAction::None;
            }
        }
    }

    bool QueryRealTerminalSize(int& outCols, int& outRows) noexcept
    {
#ifdef _WIN32
        const HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE && GetConsoleScreenBufferInfo(handle, &info))
        {
            const int cols = static_cast<int>(info.srWindow.Right) - static_cast<int>(info.srWindow.Left) + 1;
            const int rows = static_cast<int>(info.srWindow.Bottom) - static_cast<int>(info.srWindow.Top) + 1;
            if (cols >= MinConsoleCols && rows >= MinConsoleRows)
            {
                outCols = std::clamp(cols, MinConsoleCols, MaxConsoleCols);
                outRows = std::clamp(rows, MinConsoleRows, MaxConsoleRows);
                return true;
            }
        }
#else
        struct winsize ws{};
        if (isatty(STDOUT_FILENO) && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 &&
            ws.ws_col >= MinConsoleCols && ws.ws_row >= MinConsoleRows)
        {
            outCols = std::clamp(static_cast<int>(ws.ws_col), MinConsoleCols, MaxConsoleCols);
            outRows = std::clamp(static_cast<int>(ws.ws_row), MinConsoleRows, MaxConsoleRows);
            return true;
        }
#endif
        return false;
    }

    ConsoleKeyAction MapAsciiCharToKeyAction(char ch) noexcept
    {
        switch (ch)
        {
        case 3:   // Ctrl+C
        case 27:  // Escape
        case 'q':
        case 'Q':
            return ConsoleKeyAction::Quit;
        case ' ':
        case 'p':
        case 'P':
            return ConsoleKeyAction::ToggleAutoZoom;
        case 'e':
        case 'E':
            return ConsoleKeyAction::ToggleAutoTarget;
        case 'v':
        case 'V':
            return ConsoleKeyAction::ToggleDirection;
        case '+':
        case '=':
            return ConsoleKeyAction::ZoomInStep;
        case '-':
        case '_':
            return ConsoleKeyAction::ZoomOutStep;
        case ']':
        case '}':
            return ConsoleKeyAction::SpeedUp;
        case '[':
        case '{':
            return ConsoleKeyAction::SpeedDown;
        case 'w':
        case 'W':
            return ConsoleKeyAction::PanUp;
        case 's':
        case 'S':
            return ConsoleKeyAction::PanDown;
        case 'a':
        case 'A':
            return ConsoleKeyAction::PanLeft;
        case 'd':
        case 'D':
            return ConsoleKeyAction::PanRight;
        case 'f':
        case 'F':
            return ConsoleKeyAction::NextFractal;
        case 't':
        case 'T':
            return ConsoleKeyAction::NextTheme;
        case 'c':
        case 'C':
            return ConsoleKeyAction::CycleColorMode;
        case 'm':
        case 'M':
            return ConsoleKeyAction::CycleCharset;
        case 'h':
        case 'H':
            return ConsoleKeyAction::ToggleHud;
        case 'r':
        case 'R':
            return ConsoleKeyAction::ResetView;
        default:
            return ConsoleKeyAction::None;
        }
    }

    int ComputeHudRowCount(int termRows, bool showHud, bool interactive) noexcept
    {
        if (!showHud) return 0;
        if (!interactive) return 1;
        if (termRows >= 8) return 2;
        if (termRows >= 5) return 1;
        return 0;
    }

    AsciiColorMode ResolveColorMode(AsciiColorMode preferred, bool interactive, bool vtEnabled) noexcept
    {
        if (preferred == AsciiColorMode::Auto)
        {
            return (interactive && vtEnabled) ? AsciiColorMode::TrueColor : AsciiColorMode::None;
        }
        if (interactive && !vtEnabled)
        {
            return AsciiColorMode::None;
        }
        return preferred;
    }

    void ConsoleEscapeParser::Feed(std::string_view bytes)
    {
        m_buffer.append(bytes);
    }

    bool ConsoleEscapeParser::HasPendingEscape() const noexcept
    {
        if (m_buffer.empty() || m_buffer[0] != '\x1b')
        {
            return false;
        }
        if (m_buffer.size() == 1u)
        {
            return true;
        }
        if (m_buffer[1] == 'O')
        {
            return m_buffer.size() < 3u;
        }
        if (m_buffer[1] == '[')
        {
            constexpr size_t kMaxCsiBytes = 16u;
            const size_t limit = std::min(m_buffer.size(), kMaxCsiBytes);
            for (size_t i = 2u; i < limit; ++i)
            {
                const unsigned char b = static_cast<unsigned char>(m_buffer[i]);
                if (b < 0x20u || b > 0x7Eu || (b >= 0x40u && b <= 0x7Eu))
                {
                    return false;
                }
            }
            return m_buffer.size() < kMaxCsiBytes;
        }
        return false;
    }

    ConsoleKeyAction ConsoleEscapeParser::NextAction(bool flushPendingEscape) noexcept
    {
        while (!m_buffer.empty())
        {
            const char first = m_buffer[0];
            if (first != '\x1b')
            {
                m_buffer.erase(0, 1);
                const ConsoleKeyAction action = MapAsciiCharToKeyAction(first);
                if (action != ConsoleKeyAction::None)
                {
                    return action;
                }
                continue;
            }

            if (m_buffer.size() == 1u)
            {
                if (!flushPendingEscape)
                {
                    return ConsoleKeyAction::None;
                }
                m_buffer.erase(0, 1);
                return ConsoleKeyAction::Quit;
            }

            const char second = m_buffer[1];
            if (second == 'O')
            {
                // SS3 sequence (application cursor mode, e.g. \x1bOA..D for arrows).
                if (m_buffer.size() < 3u)
                {
                    if (!flushPendingEscape)
                    {
                        return ConsoleKeyAction::None;
                    }
                    m_buffer.erase(0, 2);
                    continue;
                }
                const char third = m_buffer[2];
                m_buffer.erase(0, 3);
                const ConsoleKeyAction arrow = MapArrowSuffix(third);
                if (arrow != ConsoleKeyAction::None)
                {
                    return arrow;
                }
                continue;
            }

            if (second == '[')
            {
                // CSI sequence (\x1b[A..D or parameterized \x1b[1;5A).
                constexpr size_t kMaxCsiBytes = 16u;
                const size_t limit = std::min(m_buffer.size(), kMaxCsiBytes);
                size_t finalIdx = std::string::npos;
                size_t abortIdx = std::string::npos;
                for (size_t i = 2u; i < limit; ++i)
                {
                    const unsigned char b = static_cast<unsigned char>(m_buffer[i]);
                    if (b < 0x20u || b > 0x7Eu)
                    {
                        abortIdx = i;
                        break;
                    }
                    if (b >= 0x40u && b <= 0x7Eu)
                    {
                        finalIdx = i;
                        break;
                    }
                }
                if (abortIdx != std::string::npos)
                {
                    // Drop the malformed CSI prefix but preserve the interrupting byte (e.g. Ctrl+C or next Esc).
                    m_buffer.erase(0, abortIdx);
                    continue;
                }
                if (finalIdx == std::string::npos)
                {
                    if (!flushPendingEscape && m_buffer.size() < kMaxCsiBytes)
                    {
                        return ConsoleKeyAction::None;
                    }
                    m_buffer.erase(0, limit);
                    continue;
                }
                const char finalCh = m_buffer[finalIdx];
                m_buffer.erase(0, finalIdx + 1u);
                const ConsoleKeyAction arrow = MapArrowSuffix(finalCh);
                if (arrow != ConsoleKeyAction::None)
                {
                    return arrow;
                }
                continue;
            }

            // Unrecognized Escape-prefixed byte: treat Escape itself as Quit and leave following byte intact.
            m_buffer.erase(0, 1);
            return ConsoleKeyAction::Quit;
        }
        return ConsoleKeyAction::None;
    }

    ScopedTerminalSession::ScopedTerminalSession(
        std::ostream& out,
        bool interactiveScreen,
        bool enableVtOutput,
        bool realStdout) noexcept
        : m_out(out)
        , m_interactive(interactiveScreen)
        , m_realStdout(realStdout)
    {
        if (!m_interactive && !enableVtOutput) return;

        if (!m_realStdout)
        {
            // Stream-backed interactive mode (e.g. unit tests): enable VT sequences without touching OS handles.
            m_vtEnabled = true;
            return;
        }

#ifdef _WIN32
        m_hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (m_hOut != nullptr && m_hOut != INVALID_HANDLE_VALUE && GetConsoleMode(m_hOut, &m_savedOutMode))
        {
            m_hasSavedOutMode = true;
            DWORD newMode = m_savedOutMode | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
#ifdef DISABLE_NEWLINE_AUTO_WRAP
            if (m_interactive && SetConsoleMode(m_hOut, newMode | DISABLE_NEWLINE_AUTO_WRAP))
            {
                m_vtEnabled = true;
            }
            else
#endif
            if (SetConsoleMode(m_hOut, newMode))
            {
                m_vtEnabled = true;
            }
        }

        if (m_interactive)
        {
            m_hIn = GetStdHandle(STD_INPUT_HANDLE);
            if (m_hIn != nullptr && m_hIn != INVALID_HANDLE_VALUE && GetConsoleMode(m_hIn, &m_savedInMode))
            {
                m_hasSavedInMode = true;
                const DWORD newInMode = (m_savedInMode & ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT)) |
                    ENABLE_WINDOW_INPUT | ENABLE_PROCESSED_INPUT;
                SetConsoleMode(m_hIn, newInMode);
            }
        }
#else
        if (isatty(STDOUT_FILENO))
        {
            m_vtEnabled = true;
        }
        if (m_interactive && isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &m_savedTermios) == 0)
        {
            m_hasSavedTermios = true;
            termios raw = m_savedTermios;
            raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO));
            raw.c_cc[VMIN] = 0;
            raw.c_cc[VTIME] = 0;
            tcsetattr(STDIN_FILENO, TCSANOW, &raw);
        }
#endif

        if (m_interactive && m_vtEnabled)
        {
            m_out << "\x1b[?1049h\x1b[?25l\x1b[2J\x1b[H";
            m_out.flush();
            m_altScreenEntered = true;
        }
    }

    ScopedTerminalSession::~ScopedTerminalSession() noexcept
    {
        if (m_altScreenEntered)
        {
            m_out << "\x1b[0m\x1b[?25h\x1b[?1049l";
            m_out.flush();
        }
#ifdef _WIN32
        if (m_hasSavedInMode && m_hIn != nullptr && m_hIn != INVALID_HANDLE_VALUE)
        {
            SetConsoleMode(m_hIn, m_savedInMode);
        }
        if (m_hasSavedOutMode && m_hOut != nullptr && m_hOut != INVALID_HANDLE_VALUE)
        {
            SetConsoleMode(m_hOut, m_savedOutMode);
        }
#else
        if (m_hasSavedTermios)
        {
            tcsetattr(STDIN_FILENO, TCSANOW, &m_savedTermios);
        }
#endif
    }

    void ScopedTerminalSession::MoveCursorHomeFallback() const noexcept
    {
#ifdef _WIN32
        if (m_realStdout && !m_vtEnabled && m_hOut != nullptr && m_hOut != INVALID_HANDLE_VALUE)
        {
            COORD origin{ 0, 0 };
            SetConsoleCursorPosition(m_hOut, origin);
        }
#endif
    }

    ConsoleKeyAction ScopedTerminalSession::PollKey() noexcept
    {
        if (!m_interactive || !m_realStdout) return ConsoleKeyAction::None;

#ifdef _WIN32
        if (m_hIn == nullptr || m_hIn == INVALID_HANDLE_VALUE) return ConsoleKeyAction::None;
        DWORD available = 0;
        if (!GetNumberOfConsoleInputEvents(m_hIn, &available) || available == 0)
        {
            return ConsoleKeyAction::None;
        }

        while (available > 0)
        {
            INPUT_RECORD record{};
            DWORD readCount = 0;
            if (!ReadConsoleInputW(m_hIn, &record, 1, &readCount) || readCount == 0)
            {
                break;
            }
            --available;

            if (record.EventType != KEY_EVENT || !record.Event.KeyEvent.bKeyDown)
            {
                continue;
            }

            const WORD vk = record.Event.KeyEvent.wVirtualKeyCode;
            switch (vk)
            {
            case VK_ESCAPE:   return ConsoleKeyAction::Quit;
            case VK_UP:       return ConsoleKeyAction::PanUp;
            case VK_DOWN:     return ConsoleKeyAction::PanDown;
            case VK_LEFT:     return ConsoleKeyAction::PanLeft;
            case VK_RIGHT:    return ConsoleKeyAction::PanRight;
            case VK_ADD:      return ConsoleKeyAction::ZoomInStep;
            case VK_SUBTRACT: return ConsoleKeyAction::ZoomOutStep;
            default: break;
            }

            const wchar_t wc = record.Event.KeyEvent.uChar.UnicodeChar;
            if (wc > 0 && wc <= 127)
            {
                const ConsoleKeyAction action = MapAsciiCharToKeyAction(static_cast<char>(wc));
                if (action != ConsoleKeyAction::None) return action;
            }
        }
        return ConsoleKeyAction::None;
#else
        if (!isatty(STDIN_FILENO)) return ConsoleKeyAction::None;

        auto drainStdin = [&](int timeoutUs) noexcept -> bool
        {
            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(STDIN_FILENO, &readSet);
            timeval tv{};
            tv.tv_usec = std::max(0, timeoutUs);
            if (select(STDIN_FILENO + 1, &readSet, nullptr, nullptr, &tv) > 0)
            {
                char buf[32]{};
                const ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
                if (n > 0)
                {
                    m_escapeParser.Feed(std::string_view(buf, static_cast<size_t>(n)));
                    return true;
                }
            }
            return false;
        };

        drainStdin(0);
        ConsoleKeyAction action = m_escapeParser.NextAction(false);
        if (action != ConsoleKeyAction::None)
        {
            return action;
        }
        if (m_escapeParser.HasPendingEscape())
        {
            // Give split multi-byte escape sequences (including 3-part reads like \x1b, [, A)
            // up to 15ms total to arrive before flushing a bare Escape as Quit.
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(15);
            while (m_escapeParser.HasPendingEscape())
            {
                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline) break;
                const auto remUs = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
                if (!drainStdin(static_cast<int>(remUs))) break;
                action = m_escapeParser.NextAction(false);
                if (action != ConsoleKeyAction::None)
                {
                    return action;
                }
            }
            return m_escapeParser.NextAction(true);
        }
        return ConsoleKeyAction::None;
#endif
    }
}
