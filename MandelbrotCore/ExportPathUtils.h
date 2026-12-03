#pragma once
#include "ViewStateJson.h"

#include <exception>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <system_error>
#endif

namespace Mandelbrot::detail
{
    // Converts std::exception::what() to a wide string, trying strict UTF-8 first and
    // falling back to Windows CP_ACP so localized OS std::system_error messages stay intact.
    inline std::wstring ExceptionMessageToWide(const std::exception& error, const wchar_t* fallback)
    {
        const std::string_view message(error.what());
        if (message.empty())
        {
            return fallback ? std::wstring(fallback) : std::wstring();
        }
#ifdef _WIN32
        const int utf8Len = MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, message.data(), static_cast<int>(message.size()), nullptr, 0);
        if (utf8Len > 0)
        {
            std::wstring out(static_cast<size_t>(utf8Len), L'\0');
            MultiByteToWideChar(
                CP_UTF8, MB_ERR_INVALID_CHARS, message.data(), static_cast<int>(message.size()), out.data(), utf8Len);
            return out;
        }
        const int acpLen = MultiByteToWideChar(
            CP_ACP, 0, message.data(), static_cast<int>(message.size()), nullptr, 0);
        if (acpLen > 0)
        {
            std::wstring out(static_cast<size_t>(acpLen), L'\0');
            MultiByteToWideChar(
                CP_ACP, 0, message.data(), static_cast<int>(message.size()), out.data(), acpLen);
            return out;
        }
#endif
        return Utf8ToWide(message);
    }

#ifdef _WIN32
    struct ScopedComInit
    {
        HRESULT status{ CoInitializeEx(nullptr, COINIT_MULTITHREADED) };
        DWORD ownerThread{ GetCurrentThreadId() };

        bool Ok() const noexcept
        {
            return SUCCEEDED(status) || status == RPC_E_CHANGED_MODE;
        }

        ~ScopedComInit() noexcept
        {
            if (SUCCEEDED(status) && GetCurrentThreadId() == ownerThread)
            {
                CoUninitialize();
            }
        }
    };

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
#endif
}
