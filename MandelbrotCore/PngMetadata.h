#pragma once

#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

namespace Mandelbrot
{
    inline constexpr std::string_view kPngViewStateMetadataKeyword = "MandelbrotViewerConfig";
    inline constexpr size_t kMaxPngConfigMetadataBytes = 1024ULL * 1024ULL;
    inline constexpr size_t kMaxConfigJsonFileBytes = 4ULL * 1024ULL * 1024ULL;

    // Returns true if `bytes` begins with the standard 8-byte PNG signature.
    bool HasPngSignature(std::string_view bytes) noexcept;

    // Appends a W3C PNG 1.2 compliant uncompressed UTF-8 iTXt chunk immediately before
    // the trailing IEND chunk of `pngPath` in O(1) time and bounded memory.
    void EmbedPngMetadataChunk(
        const std::filesystem::path& pngPath,
        std::string_view textUtf8,
        std::string_view keyword = kPngViewStateMetadataKeyword);

    // Scans PNG chunks in `in` (seeking past IDAT/unrelated payloads) and returns the first
    // matching uncompressed iTXt (UTF-8) or tEXt (ISO-8859-1) payload whose CRC-32 validates.
    std::optional<std::string> ReadPngMetadataFromStream(
        std::istream& in,
        std::string_view keyword = kPngViewStateMetadataKeyword);

    std::optional<std::string> ReadPngMetadataFromFile(
        const std::filesystem::path& pngPath,
        std::string_view keyword = kPngViewStateMetadataKeyword);

    // Unified view-state config loader for GUI and CLI (`--config`):
    // - If `path` starts with the PNG signature, extracts embedded MandelbrotViewerConfig metadata
    //   and sets `*outWasPng = true` (when non-null).
    // - Otherwise reads `path` as UTF-8 JSON (up to kMaxConfigJsonFileBytes) and sets `*outWasPng = false`.
    // Throws std::runtime_error on I/O failures or std::invalid_argument on missing/oversized config.
    std::string LoadViewStateJsonFromFile(const std::filesystem::path& path, bool* outWasPng = nullptr);
}
