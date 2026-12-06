#pragma once

#include "ColorTheme.h"
#include "FractalCatalog.h"
#include "PaletteSettings.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Mandelbrot
{
    inline constexpr int kUserLibrarySchemaVersion = 1;
    inline constexpr size_t kMaxUserLibraryFileBytes = 8ULL * 1024ULL * 1024ULL; // 8 MiB safety cap

    struct UserBookmark
    {
        std::string id;
        std::wstring name;
        std::wstring notes;
        bool includePalette{ true };
        bool hasExplicitIterations{ true };
        ViewState state{};
    };

    struct UserPalette
    {
        std::string id;
        std::wstring name;
        std::vector<GradientStop> stops;
        GradientInterpolation interpolation{ GradientInterpolation::Srgb };
    };

    struct LibraryLoadResult
    {
        bool loaded{ false };
        bool recoveredFromCorruption{ false };
        std::wstring warningMessage;
    };

    class UserLibraryStore
    {
    public:
        // Resolves %LOCALAPPDATA%\MandelbrotViewer on Windows (MSIX-VFS transparent).
        static std::filesystem::path DefaultDirectory();

        explicit UserLibraryStore(std::filesystem::path directory = DefaultDirectory());

        const std::filesystem::path& Directory() const noexcept { return m_directory; }
        std::filesystem::path BookmarksFilePath() const { return m_directory / L"bookmarks.json"; }
        std::filesystem::path PalettesFilePath() const { return m_directory / L"palettes.json"; }

        LibraryLoadResult LoadAll();
        LibraryLoadResult LoadBookmarks();
        LibraryLoadResult LoadPalettes();
        void SaveBookmarks() const;
        void SavePalettes() const;

        // Bookmark CRUD
        const std::vector<UserBookmark>& Bookmarks() const noexcept { return m_bookmarks; }
        std::vector<size_t> BookmarkIndicesForFractal(FractalType type) const;
        const UserBookmark* FindBookmark(std::string_view id) const noexcept;
        UserBookmark& AddBookmark(UserBookmark bookmark);
        bool RenameBookmark(
            std::string_view id,
            std::wstring newName,
            std::optional<std::wstring> newNotes = std::nullopt);
        bool MoveBookmark(size_t fromIndex, size_t toIndex);
        bool RemoveBookmark(std::string_view id);

        // Palette CRUD
        const std::vector<UserPalette>& Palettes() const noexcept { return m_palettes; }
        const UserPalette* FindPalette(std::string_view id) const noexcept;
        UserPalette& AddPalette(UserPalette palette);
        bool RenamePalette(std::string_view id, std::wstring newName);
        bool MovePalette(size_t fromIndex, size_t toIndex);
        bool RemovePalette(std::string_view id);

        // Portable JSON serialization & parsing (supports library bundles and single ViewState JSON)
        static std::string SerializeBookmarksJson(std::span<const UserBookmark> bookmarks);
        static std::vector<UserBookmark> ParseBookmarksJson(std::string_view jsonUtf8);
        static std::string SerializePalettesJson(std::span<const UserPalette> palettes);
        static std::vector<UserPalette> ParsePalettesJson(std::string_view jsonUtf8);

        // Import/export helpers (merge with deduplicated IDs; returns number of added items)
        size_t ImportBookmarksFromFile(const std::filesystem::path& path);
        void ExportBookmarksToFile(const std::filesystem::path& path) const;
        size_t ImportPalettesFromFile(const std::filesystem::path& path);
        void ExportPalettesToFile(const std::filesystem::path& path) const;

        static std::string GenerateUniqueId(std::string_view prefix);
        static std::wstring TrimWide(std::wstring_view raw);

    private:
        std::filesystem::path m_directory;
        std::vector<UserBookmark> m_bookmarks;
        std::vector<UserPalette> m_palettes;
    };
}
