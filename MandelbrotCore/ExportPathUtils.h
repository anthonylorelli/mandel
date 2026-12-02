#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>

namespace Mandelbrot::detail
{
    inline std::wstring ToExtendedWin32Path(const std::wstring& path)
    {
        if (path.empty() || path.rfind(L"\\\\?\\", 0) == 0 || path.rfind(L"\\\\.\\", 0) == 0)
        {
            return path;
        }
        const DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
        if (needed == 0) return path;
        std::wstring full(needed, L'\0');
        const DWORD written = GetFullPathNameW(path.c_str(), needed, full.data(), nullptr);
        if (written == 0 || written >= needed) return path;
        full.resize(written);
        if (full.size() < 248) return full;
        if (full.rfind(L"\\\\", 0) == 0)
        {
            return L"\\\\?\\UNC\\" + full.substr(2);
        }
        return L"\\\\?\\" + full;
    }

    inline std::wstring CreateUniqueSiblingStagingFile(
        const std::wstring& destination,
        const char* errorContext)
    {
        const std::filesystem::path destPath(destination);
        const std::filesystem::path parentDir = destPath.parent_path();
        static std::atomic<uint64_t> sequence{};
        for (;;)
        {
            const std::wstring stagingName =
                L".mandel-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++sequence) + L".tmp";
            const std::filesystem::path candidatePath = parentDir.empty()
                ? std::filesystem::path(stagingName)
                : (parentDir / stagingName);
            std::wstring staging = ToExtendedWin32Path(candidatePath.wstring());
            HANDLE handle = CreateFileW(
                staging.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle != INVALID_HANDLE_VALUE)
            {
                CloseHandle(handle);
                return staging;
            }
            if (GetLastError() != ERROR_FILE_EXISTS)
            {
                throw std::system_error(GetLastError(), std::system_category(), errorContext);
            }
        }
    }

    // RAII sibling staging file that atomically replaces the destination on Commit()
    // and deletes the temporary file on any early exit, exception, or cancellation.
    class ScopedStagingFile
    {
    public:
        ScopedStagingFile(const std::wstring& destination, const char* createErrorContext)
            : m_destWin32(ToExtendedWin32Path(destination))
            , m_stagingWin32(CreateUniqueSiblingStagingFile(destination, createErrorContext))
        {
        }

        ~ScopedStagingFile() noexcept
        {
            Cleanup();
        }

        ScopedStagingFile(const ScopedStagingFile&) = delete;
        ScopedStagingFile& operator=(const ScopedStagingFile&) = delete;

        const std::wstring& StagingPath() const noexcept { return m_stagingWin32; }

        void Commit(const char* commitErrorContext)
        {
            if (m_stagingWin32.empty()) return;
            if (!MoveFileExW(
                    m_stagingWin32.c_str(),
                    m_destWin32.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                throw std::system_error(GetLastError(), std::system_category(), commitErrorContext);
            }
            m_stagingWin32.clear();
        }

        void Cleanup() noexcept
        {
            if (!m_stagingWin32.empty())
            {
                DeleteFileW(m_stagingWin32.c_str());
                m_stagingWin32.clear();
            }
        }

    private:
        std::wstring m_destWin32;
        std::wstring m_stagingWin32;
    };
}
#endif
