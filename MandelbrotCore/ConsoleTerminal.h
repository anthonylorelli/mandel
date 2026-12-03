#pragma once
#include "ConsoleAscii.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <termios.h>
#endif

#include <iosfwd>
#include <string>
#include <string_view>

namespace Mandelbrot::detail
{
    bool QueryRealTerminalSize(int& outCols, int& outRows) noexcept;
    ConsoleKeyAction MapAsciiCharToKeyAction(char ch) noexcept;
    int ComputeHudRowCount(int termRows, bool showHud, bool interactive) noexcept;
    AsciiColorMode ResolveColorMode(AsciiColorMode preferred, bool interactive, bool vtEnabled) noexcept;

    // Stateful ANSI/VT keyboard byte-stream decoder supporting ASCII keys, CSI arrows
    // (\x1b[A..D and modified CSI forms), SS3 arrows (\x1bOA..D), and multi-byte/split reads.
    class ConsoleEscapeParser
    {
    public:
        void Feed(std::string_view bytes);
        bool HasBufferedBytes() const noexcept { return !m_buffer.empty(); }
        bool HasPendingEscape() const noexcept;
        ConsoleKeyAction NextAction(bool flushPendingEscape = false) noexcept;

    private:
        std::string m_buffer;
    };

    // RAII terminal session managing Win32/POSIX VT processing, raw keyboard input,
    // alternate screen buffer, cursor visibility, and non-blocking key polling.
    class ScopedTerminalSession
    {
    public:
        ScopedTerminalSession(std::ostream& out, bool interactiveScreen, bool enableVtOutput, bool realStdout) noexcept;
        ~ScopedTerminalSession() noexcept;

        ScopedTerminalSession(const ScopedTerminalSession&) = delete;
        ScopedTerminalSession& operator=(const ScopedTerminalSession&) = delete;

        bool VtEnabled() const noexcept { return m_vtEnabled; }
        void MoveCursorHomeFallback() const noexcept;
        ConsoleKeyAction PollKey() noexcept;

    private:
        std::ostream& m_out;
        bool m_interactive{ false };
        bool m_realStdout{ false };
        bool m_vtEnabled{ false };
        bool m_altScreenEntered{ false };
#ifdef _WIN32
        HANDLE m_hOut{ nullptr };
        HANDLE m_hIn{ nullptr };
        DWORD m_savedOutMode{ 0 };
        DWORD m_savedInMode{ 0 };
        bool m_hasSavedOutMode{ false };
        bool m_hasSavedInMode{ false };
#else
        termios m_savedTermios{};
        bool m_hasSavedTermios{ false };
        ConsoleEscapeParser m_escapeParser;
#endif
    };
}
