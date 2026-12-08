#include "UserLibrary.h"
#include "ExportPathUtils.h"
#include "SimpleJson.h"
#include "ViewState.h"
#include "ViewStateJson.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#include <knownfolders.h>
#include <shlobj.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace Mandelbrot
{
    namespace
    {
        std::string ReadUtf8FileBounded(const std::filesystem::path& path, size_t maxBytes)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file)
            {
                throw std::runtime_error("Cannot open library file.");
            }
            file.seekg(0, std::ios::end);
            const std::streamoff size = file.tellg();
            if (size < 0)
            {
                throw std::runtime_error("Cannot determine library file size.");
            }
            if (static_cast<uint64_t>(size) > static_cast<uint64_t>(maxBytes))
            {
                throw std::invalid_argument("Library file exceeds maximum supported size (8 MB).");
            }
            std::string contents(static_cast<size_t>(size), '\0');
            if (size > 0)
            {
                file.seekg(0, std::ios::beg);
                if (!file.read(contents.data(), static_cast<std::streamsize>(size)))
                {
                    throw std::runtime_error("Failed reading library file.");
                }
            }
            return contents;
        }

        void WriteUtf8FileAtomically(const std::filesystem::path& targetPath, std::string_view utf8)
        {
            const std::filesystem::path parent = targetPath.parent_path();
            if (!parent.empty())
            {
                std::error_code ec;
                std::filesystem::create_directories(parent, ec);
                if (ec)
                {
                    throw std::system_error(ec, "Cannot create user library directory");
                }
            }

#ifdef _WIN32
            detail::ScopedStagingFile staging(targetPath.wstring(), "Cannot create staging file for user library");
            {
                std::ofstream out(std::filesystem::path(staging.StagingPath()), std::ios::binary | std::ios::trunc);
                if (!out)
                {
                    throw std::runtime_error("Cannot open staging file for user library.");
                }
                if (!utf8.empty())
                {
                    out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
                }
                out.flush();
                if (!out)
                {
                    throw std::runtime_error("Failed writing user library staging file.");
                }
            }
            staging.Commit("Cannot save user library file");
#else
            static std::atomic<uint64_t> seq{};
            const std::filesystem::path tmpPath = parent.empty()
                ? std::filesystem::path(L".mandel-lib-" + std::to_wstring(++seq) + L".tmp")
                : (parent / (L".mandel-lib-" + std::to_wstring(++seq) + L".tmp"));
            {
                std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
                if (!out)
                {
                    throw std::runtime_error("Cannot open temporary file for user library.");
                }
                if (!utf8.empty())
                {
                    out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
                }
                out.flush();
                if (!out)
                {
                    std::error_code ignored;
                    std::filesystem::remove(tmpPath, ignored);
                    throw std::runtime_error("Failed writing temporary user library file.");
                }
            }
            std::error_code renameEc;
            std::filesystem::rename(tmpPath, targetPath, renameEc);
            if (renameEc)
            {
                std::error_code ignored;
                std::filesystem::remove(tmpPath, ignored);
                throw std::system_error(renameEc, "Cannot commit user library file");
            }
#endif
        }

        void BackupCorruptFile(const std::filesystem::path& filePath) noexcept
        {
            std::error_code ec;
            std::filesystem::path backup = filePath;
            backup += L".corrupt.bak";
            std::filesystem::remove(backup, ec);
            ec.clear();
            std::filesystem::rename(filePath, backup, ec);
        }

        std::string IndentMultilineJson(std::string_view json, std::string_view indent)
        {
            std::string out;
            out.reserve(json.size() + 64);
            for (size_t i = 0; i < json.size(); ++i)
            {
                const char c = json[i];
                out.push_back(c);
                if (c == '\n' && i + 1 < json.size())
                {
                    out.append(indent);
                }
            }
            return out;
        }

        std::vector<GradientStop> ParseStopArray(const detail::JsonValue::Array& arr)
        {
            std::vector<GradientStop> stops;
            stops.reserve(arr.size());
            for (const auto& entry : arr)
            {
                const auto* stopObj = std::get_if<detail::JsonValue::Object>(&entry.data);
                if (!stopObj)
                {
                    throw std::invalid_argument("Each gradient stop must be a JSON object.");
                }
                auto getNum = [&](const char* key) -> double
                {
                    const auto f = stopObj->find(key);
                    if (f == stopObj->end())
                    {
                        throw std::invalid_argument(std::string("Missing '") + key + "' in gradient stop.");
                    }
                    const auto* n = std::get_if<detail::JsonValue::Number>(&f->second.data);
                    if (!n || !std::isfinite(n->numeric))
                    {
                        throw std::invalid_argument(std::string("Invalid '") + key + "' in gradient stop.");
                    }
                    return n->numeric;
                };
                const double pos = getNum("position");
                const double r = getNum("r");
                const double g = getNum("g");
                const double b = getNum("b");
                if (pos < 0.0 || pos > 1.0 || r < 0.0 || r > 255.0 || g < 0.0 || g > 255.0 || b < 0.0 || b > 255.0)
                {
                    throw std::invalid_argument("Gradient stop values out of range.");
                }
                stops.push_back(GradientStop{
                    static_cast<float>(pos),
                    static_cast<uint8_t>(std::lround(r)),
                    static_cast<uint8_t>(std::lround(g)),
                    static_cast<uint8_t>(std::lround(b))
                });
            }
            if (stops.size() < 2)
            {
                throw std::invalid_argument("Custom palette must contain at least 2 gradient stops.");
            }
            if (stops.size() > kMaxGradientStops)
            {
                std::vector<GradientStop> capped;
                capped.reserve(kMaxGradientStops);
                for (size_t i = 0; i < kMaxGradientStops; ++i)
                {
                    const size_t idx = (i * (stops.size() - 1)) / (kMaxGradientStops - 1);
                    capped.push_back(stops[idx]);
                }
                stops = std::move(capped);
            }
            return stops;
        }
    }

    std::filesystem::path UserLibraryStore::DefaultDirectory()
    {
#ifdef _WIN32
        PWSTR rawPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &rawPath)) && rawPath)
        {
            std::filesystem::path base(rawPath);
            CoTaskMemFree(rawPath);
            return base / L"MandelbrotViewer";
        }
        if (rawPath) CoTaskMemFree(rawPath);
#endif
        std::error_code ec;
        const auto tempDir = std::filesystem::temp_directory_path(ec);
        return (ec ? std::filesystem::path(L".") : tempDir) / L"MandelbrotViewer";
    }

    std::wstring UserLibraryStore::TrimWide(std::wstring_view raw)
    {
        size_t first = 0;
        while (first < raw.size() && std::iswspace(static_cast<wint_t>(raw[first]))) ++first;
        size_t last = raw.size();
        while (last > first && std::iswspace(static_cast<wint_t>(raw[last - 1]))) --last;
        return std::wstring(raw.substr(first, last - first));
    }

    std::string UserLibraryStore::GenerateUniqueId(std::string_view prefix)
    {
        static std::atomic<uint64_t> counter{ 0 };
        const auto nowUs = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count());
        const uint64_t seq = ++counter;
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << prefix << "-" << std::hex << nowUs << "-" << seq;
        return oss.str();
    }

    UserLibraryStore::UserLibraryStore(std::filesystem::path directory)
        : m_directory(directory.empty() ? DefaultDirectory() : std::move(directory))
    {
    }

    LibraryLoadResult UserLibraryStore::LoadAll()
    {
        const auto bmRes = LoadBookmarks();
        const auto palRes = LoadPalettes();
        LibraryLoadResult combined{};
        combined.loaded = bmRes.loaded || palRes.loaded;
        combined.recoveredFromCorruption = bmRes.recoveredFromCorruption || palRes.recoveredFromCorruption;
        if (!bmRes.warningMessage.empty() && !palRes.warningMessage.empty())
        {
            combined.warningMessage = bmRes.warningMessage + L" " + palRes.warningMessage;
        }
        else if (!bmRes.warningMessage.empty())
        {
            combined.warningMessage = bmRes.warningMessage;
        }
        else
        {
            combined.warningMessage = palRes.warningMessage;
        }
        return combined;
    }

    LibraryLoadResult UserLibraryStore::LoadBookmarks()
    {
        LibraryLoadResult result{};
        m_bookmarks.clear();

        const auto path = BookmarksFilePath();
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec)
        {
            return result;
        }

        try
        {
            const std::string json = ReadUtf8FileBounded(path, kMaxUserLibraryFileBytes);
            if (!detail::TrimAscii(detail::StripUtf8Bom(json)).empty())
            {
                m_bookmarks = ParseBookmarksJson(json);
                result.loaded = true;
            }
        }
        catch (const std::exception&)
        {
            BackupCorruptFile(path);
            m_bookmarks.clear();
            result.recoveredFromCorruption = true;
            result.warningMessage = L"Saved bookmarks file was corrupt and backed up to bookmarks.json.corrupt.bak.";
        }
        return result;
    }

    LibraryLoadResult UserLibraryStore::LoadPalettes()
    {
        LibraryLoadResult result{};
        m_palettes.clear();

        const auto path = PalettesFilePath();
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec)
        {
            return result;
        }

        try
        {
            const std::string json = ReadUtf8FileBounded(path, kMaxUserLibraryFileBytes);
            if (!detail::TrimAscii(detail::StripUtf8Bom(json)).empty())
            {
                m_palettes = ParsePalettesJson(json);
                result.loaded = true;
            }
        }
        catch (const std::exception&)
        {
            BackupCorruptFile(path);
            m_palettes.clear();
            result.recoveredFromCorruption = true;
            result.warningMessage = L"Saved palettes file was corrupt and backed up to palettes.json.corrupt.bak.";
        }
        return result;
    }

    void UserLibraryStore::SaveBookmarks() const
    {
        WriteUtf8FileAtomically(BookmarksFilePath(), SerializeBookmarksJson(m_bookmarks));
    }

    void UserLibraryStore::SavePalettes() const
    {
        WriteUtf8FileAtomically(PalettesFilePath(), SerializePalettesJson(m_palettes));
    }

    std::vector<size_t> UserLibraryStore::BookmarkIndicesForFractal(FractalType type) const
    {
        std::vector<size_t> indices;
        for (size_t i = 0; i < m_bookmarks.size(); ++i)
        {
            if (m_bookmarks[i].state.config.fractalType == type)
            {
                indices.push_back(i);
            }
        }
        return indices;
    }

    const UserBookmark* UserLibraryStore::FindBookmark(std::string_view id) const noexcept
    {
        for (const auto& bm : m_bookmarks)
        {
            if (bm.id == id) return &bm;
        }
        return nullptr;
    }

    UserBookmark& UserLibraryStore::AddBookmark(UserBookmark bookmark)
    {
        bookmark.name = TrimWide(bookmark.name);
        if (bookmark.name.empty())
        {
            throw std::invalid_argument("Bookmark name cannot be empty.");
        }
        bookmark.notes = TrimWide(bookmark.notes);
        if (bookmark.id.empty() || FindBookmark(bookmark.id) != nullptr)
        {
            bookmark.id = GenerateUniqueId("bm");
        }
        m_bookmarks.push_back(std::move(bookmark));
        return m_bookmarks.back();
    }

    bool UserLibraryStore::RenameBookmark(
        std::string_view id,
        std::wstring newName,
        std::optional<std::wstring> newNotes)
    {
        newName = TrimWide(newName);
        if (newName.empty()) return false;
        for (auto& bm : m_bookmarks)
        {
            if (bm.id == id)
            {
                bm.name = std::move(newName);
                if (newNotes)
                {
                    bm.notes = TrimWide(*newNotes);
                }
                return true;
            }
        }
        return false;
    }

    bool UserLibraryStore::MoveBookmark(size_t fromIndex, size_t toIndex)
    {
        if (fromIndex >= m_bookmarks.size() || toIndex >= m_bookmarks.size() || fromIndex == toIndex)
        {
            return false;
        }
        UserBookmark item = std::move(m_bookmarks[fromIndex]);
        m_bookmarks.erase(m_bookmarks.begin() + static_cast<std::ptrdiff_t>(fromIndex));
        m_bookmarks.insert(m_bookmarks.begin() + static_cast<std::ptrdiff_t>(toIndex), std::move(item));
        return true;
    }

    bool UserLibraryStore::RemoveBookmark(std::string_view id)
    {
        const auto it = std::find_if(m_bookmarks.begin(), m_bookmarks.end(), [&](const UserBookmark& bm)
        {
            return bm.id == id;
        });
        if (it == m_bookmarks.end()) return false;
        m_bookmarks.erase(it);
        return true;
    }

    const UserPalette* UserLibraryStore::FindPalette(std::string_view id) const noexcept
    {
        for (const auto& pal : m_palettes)
        {
            if (pal.id == id) return &pal;
        }
        return nullptr;
    }

    UserPalette& UserLibraryStore::AddPalette(UserPalette palette)
    {
        palette.name = TrimWide(palette.name);
        if (palette.name.empty())
        {
            throw std::invalid_argument("Palette name cannot be empty.");
        }
        if (palette.stops.size() < 2)
        {
            throw std::invalid_argument("Palette must contain at least 2 gradient stops.");
        }
        if (palette.stops.size() > kMaxGradientStops)
        {
            std::vector<GradientStop> capped;
            capped.reserve(kMaxGradientStops);
            for (size_t i = 0; i < kMaxGradientStops; ++i)
            {
                const size_t idx = (i * (palette.stops.size() - 1)) / (kMaxGradientStops - 1);
                capped.push_back(palette.stops[idx]);
            }
            palette.stops = std::move(capped);
        }
        for (auto& s : palette.stops)
        {
            s.position = std::isfinite(s.position) ? std::clamp(s.position, 0.0f, 1.0f) : 0.0f;
        }
        if (palette.id.empty() || FindPalette(palette.id) != nullptr)
        {
            palette.id = GenerateUniqueId("pal");
        }
        m_palettes.push_back(std::move(palette));
        return m_palettes.back();
    }

    bool UserLibraryStore::RenamePalette(std::string_view id, std::wstring newName)
    {
        newName = TrimWide(newName);
        if (newName.empty()) return false;
        for (auto& pal : m_palettes)
        {
            if (pal.id == id)
            {
                pal.name = std::move(newName);
                return true;
            }
        }
        return false;
    }

    bool UserLibraryStore::MovePalette(size_t fromIndex, size_t toIndex)
    {
        if (fromIndex >= m_palettes.size() || toIndex >= m_palettes.size() || fromIndex == toIndex)
        {
            return false;
        }
        UserPalette item = std::move(m_palettes[fromIndex]);
        m_palettes.erase(m_palettes.begin() + static_cast<std::ptrdiff_t>(fromIndex));
        m_palettes.insert(m_palettes.begin() + static_cast<std::ptrdiff_t>(toIndex), std::move(item));
        return true;
    }

    bool UserLibraryStore::RemovePalette(std::string_view id)
    {
        const auto it = std::find_if(m_palettes.begin(), m_palettes.end(), [&](const UserPalette& pal)
        {
            return pal.id == id;
        });
        if (it == m_palettes.end()) return false;
        m_palettes.erase(it);
        return true;
    }

    std::string UserLibraryStore::SerializeBookmarksJson(std::span<const UserBookmark> bookmarks)
    {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "{\n"
            << "  \"schemaVersion\": " << kUserLibrarySchemaVersion << ",\n"
            << "  \"bookmarks\": [";
        for (size_t i = 0; i < bookmarks.size(); ++i)
        {
            const auto& bm = bookmarks[i];
            if (i > 0) out << ",";
            const std::string vsJson = IndentMultilineJson(SerializeViewStateUtf8(bm.state), "      ");
            out << "\n    {\n"
                << "      \"id\": \"" << detail::EscapeJsonUtf8(bm.id) << "\",\n"
                << "      \"name\": \"" << detail::EscapeJsonUtf8(detail::WideToUtf8(bm.name)) << "\",\n"
                << "      \"notes\": \"" << detail::EscapeJsonUtf8(detail::WideToUtf8(bm.notes)) << "\",\n"
                << "      \"includePalette\": " << (bm.includePalette ? "true" : "false") << ",\n"
                << "      \"hasExplicitIterations\": " << (bm.hasExplicitIterations ? "true" : "false") << ",\n"
                << "      \"viewState\": " << vsJson << "\n"
                << "    }";
        }
        if (!bookmarks.empty()) out << "\n  ";
        out << "]\n}\n";
        return out.str();
    }

    std::vector<UserBookmark> UserLibraryStore::ParseBookmarksJson(std::string_view jsonUtf8)
    {
        detail::JsonParser parser(jsonUtf8);
        const detail::JsonValue root = parser.Parse();
        const auto* rootObj = std::get_if<detail::JsonValue::Object>(&root.data);
        if (!rootObj)
        {
            throw std::invalid_argument("Bookmarks JSON root must be an object.");
        }

        std::vector<UserBookmark> result;
        if (const auto bmIt = rootObj->find("bookmarks"); bmIt != rootObj->end())
        {
            const auto* arr = std::get_if<detail::JsonValue::Array>(&bmIt->second.data);
            if (!arr)
            {
                throw std::invalid_argument("'bookmarks' field must be an array.");
            }
            result.reserve(arr->size());
            for (const auto& entry : *arr)
            {
                const auto* obj = std::get_if<detail::JsonValue::Object>(&entry.data);
                if (!obj)
                {
                    throw std::invalid_argument("Each bookmark entry must be an object.");
                }
                UserBookmark bm{};
                if (const auto it = obj->find("id"); it != obj->end())
                {
                    if (const auto* s = std::get_if<std::string>(&it->second.data)) bm.id = *s;
                }
                if (const auto it = obj->find("name"); it != obj->end())
                {
                    const auto* s = std::get_if<std::string>(&it->second.data);
                    if (!s) throw std::invalid_argument("Bookmark 'name' must be a string.");
                    bm.name = TrimWide(detail::Utf8ToWide(*s));
                }
                if (bm.name.empty())
                {
                    throw std::invalid_argument("Bookmark entry is missing a non-empty 'name'.");
                }
                if (const auto it = obj->find("notes"); it != obj->end())
                {
                    if (const auto* s = std::get_if<std::string>(&it->second.data))
                    {
                        bm.notes = TrimWide(detail::Utf8ToWide(*s));
                    }
                }
                if (const auto it = obj->find("includePalette"); it != obj->end())
                {
                    const auto* b = std::get_if<bool>(&it->second.data);
                    if (!b) throw std::invalid_argument("Bookmark 'includePalette' must be a boolean.");
                    bm.includePalette = *b;
                }

                const auto vsIt = obj->find("viewState");
                if (vsIt == obj->end())
                {
                    throw std::invalid_argument("Bookmark entry is missing 'viewState'.");
                }
                const auto* vsObj = std::get_if<detail::JsonValue::Object>(&vsIt->second.data);
                if (!vsObj)
                {
                    throw std::invalid_argument("Bookmark 'viewState' must be an object.");
                }
                bool loadedIters = false;
                detail::ApplyViewStateJsonObject(*vsObj, bm.state, loadedIters);
                bm.hasExplicitIterations = loadedIters;
                if (const auto it = obj->find("hasExplicitIterations"); it != obj->end())
                {
                    if (const auto* b = std::get_if<bool>(&it->second.data))
                    {
                        bm.hasExplicitIterations = *b;
                    }
                }
                if (bm.id.empty()) bm.id = GenerateUniqueId("bm");
                result.push_back(std::move(bm));
            }
            return result;
        }

        // Fallback: accept a single SerializeViewState JSON document as a 1-bookmark import.
        if (rootObj->find("centerX") != rootObj->end() ||
            rootObj->find("fractalType") != rootObj->end() ||
            rootObj->find("zoom") != rootObj->end())
        {
            UserBookmark bm{};
            bm.id = GenerateUniqueId("bm");
            bool loadedIters = false;
            detail::ApplyViewStateJsonObject(*rootObj, bm.state, loadedIters);
            bm.hasExplicitIterations = loadedIters;
            bm.includePalette = true;
            bm.name = GetFractalTypeName(bm.state.config.fractalType) + L" Bookmark";
            result.push_back(std::move(bm));
            return result;
        }

        throw std::invalid_argument("JSON file is not a valid bookmarks library or view config.");
    }

    std::string UserLibraryStore::SerializePalettesJson(std::span<const UserPalette> palettes)
    {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::setprecision(std::numeric_limits<float>::max_digits10);
        out << "{\n"
            << "  \"schemaVersion\": " << kUserLibrarySchemaVersion << ",\n"
            << "  \"palettes\": [";
        for (size_t i = 0; i < palettes.size(); ++i)
        {
            const auto& pal = palettes[i];
            if (i > 0) out << ",";
            out << "\n    {\n"
                << "      \"id\": \"" << detail::EscapeJsonUtf8(pal.id) << "\",\n"
                << "      \"name\": \"" << detail::EscapeJsonUtf8(detail::WideToUtf8(pal.name)) << "\",\n"
                << "      \"interpolation\": \"" << GetGradientInterpolationToken(pal.interpolation) << "\",\n"
                << "      \"stops\": [";
            for (size_t s = 0; s < pal.stops.size(); ++s)
            {
                const auto& st = pal.stops[s];
                const float safePos = std::isfinite(st.position) ? std::clamp(st.position, 0.0f, 1.0f) : 0.0f;
                if (s > 0) out << ",";
                out << "\n        {\"position\": " << safePos
                    << ", \"r\": " << static_cast<unsigned>(st.r)
                    << ", \"g\": " << static_cast<unsigned>(st.g)
                    << ", \"b\": " << static_cast<unsigned>(st.b) << "}";
            }
            if (!pal.stops.empty()) out << "\n      ";
            out << "]\n    }";
        }
        if (!palettes.empty()) out << "\n  ";
        out << "]\n}\n";
        return out.str();
    }

    std::vector<UserPalette> UserLibraryStore::ParsePalettesJson(std::string_view jsonUtf8)
    {
        detail::JsonParser parser(jsonUtf8);
        const detail::JsonValue root = parser.Parse();
        const auto* rootObj = std::get_if<detail::JsonValue::Object>(&root.data);
        if (!rootObj)
        {
            throw std::invalid_argument("Palettes JSON root must be an object.");
        }

        std::vector<UserPalette> result;
        if (const auto palIt = rootObj->find("palettes"); palIt != rootObj->end())
        {
            const auto* arr = std::get_if<detail::JsonValue::Array>(&palIt->second.data);
            if (!arr)
            {
                throw std::invalid_argument("'palettes' field must be an array.");
            }
            result.reserve(arr->size());
            for (const auto& entry : *arr)
            {
                const auto* obj = std::get_if<detail::JsonValue::Object>(&entry.data);
                if (!obj)
                {
                    throw std::invalid_argument("Each palette entry must be an object.");
                }
                UserPalette pal{};
                if (const auto it = obj->find("id"); it != obj->end())
                {
                    if (const auto* s = std::get_if<std::string>(&it->second.data)) pal.id = *s;
                }
                if (const auto it = obj->find("name"); it != obj->end())
                {
                    const auto* s = std::get_if<std::string>(&it->second.data);
                    if (!s) throw std::invalid_argument("Palette 'name' must be a string.");
                    pal.name = TrimWide(detail::Utf8ToWide(*s));
                }
                if (pal.name.empty())
                {
                    throw std::invalid_argument("Palette entry is missing a non-empty 'name'.");
                }
                if (const auto it = obj->find("interpolation"); it != obj->end())
                {
                    const auto* s = std::get_if<std::string>(&it->second.data);
                    if (!s || !detail::TryParseGradientInterpolation(*s, pal.interpolation))
                    {
                        throw std::invalid_argument("Invalid 'interpolation' in palette entry.");
                    }
                }
                const auto stopsIt = obj->find("stops");
                if (stopsIt == obj->end())
                {
                    throw std::invalid_argument("Palette entry is missing 'stops'.");
                }
                const auto* stopsArr = std::get_if<detail::JsonValue::Array>(&stopsIt->second.data);
                if (!stopsArr)
                {
                    throw std::invalid_argument("Palette 'stops' must be an array.");
                }
                pal.stops = ParseStopArray(*stopsArr);
                if (pal.id.empty()) pal.id = GenerateUniqueId("pal");
                result.push_back(std::move(pal));
            }
            return result;
        }

        // Fallback: accept a single SerializeViewState JSON document containing gradientStops.
        if (const auto stopsIt = rootObj->find("gradientStops"); stopsIt != rootObj->end())
        {
            const auto* stopsArr = std::get_if<detail::JsonValue::Array>(&stopsIt->second.data);
            if (!stopsArr)
            {
                throw std::invalid_argument("'gradientStops' must be an array.");
            }
            UserPalette pal{};
            pal.id = GenerateUniqueId("pal");
            pal.name = L"Imported Palette";
            if (const auto it = rootObj->find("theme"); it != rootObj->end())
            {
                if (const auto* s = std::get_if<std::string>(&it->second.data); s && !s->empty())
                {
                    pal.name = TrimWide(detail::Utf8ToWide(*s));
                }
            }
            if (const auto it = rootObj->find("interpolation"); it != rootObj->end())
            {
                const auto* s = std::get_if<std::string>(&it->second.data);
                if (!s || !detail::TryParseGradientInterpolation(*s, pal.interpolation))
                {
                    throw std::invalid_argument("Invalid 'interpolation' in palette JSON.");
                }
            }
            pal.stops = ParseStopArray(*stopsArr);
            result.push_back(std::move(pal));
            return result;
        }

        throw std::invalid_argument("JSON file is not a valid palettes library or view config.");
    }

    size_t UserLibraryStore::ImportBookmarksFromFile(const std::filesystem::path& path)
    {
        const std::string json = ReadUtf8FileBounded(path, kMaxUserLibraryFileBytes);
        auto parsed = ParseBookmarksJson(json);
        size_t added = 0;
        for (auto& bm : parsed)
        {
            AddBookmark(std::move(bm));
            ++added;
        }
        return added;
    }

    void UserLibraryStore::ExportBookmarksToFile(const std::filesystem::path& path) const
    {
        WriteUtf8FileAtomically(path, SerializeBookmarksJson(m_bookmarks));
    }

    size_t UserLibraryStore::ImportPalettesFromFile(const std::filesystem::path& path)
    {
        const std::string json = ReadUtf8FileBounded(path, kMaxUserLibraryFileBytes);
        auto parsed = ParsePalettesJson(json);
        size_t added = 0;
        for (auto& pal : parsed)
        {
            AddPalette(std::move(pal));
            ++added;
        }
        return added;
    }

    void UserLibraryStore::ExportPalettesToFile(const std::filesystem::path& path) const
    {
        WriteUtf8FileAtomically(path, SerializePalettesJson(m_palettes));
    }
}
