#include "PngMetadata.h"

#include <array>
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace Mandelbrot
{
    namespace
    {
        inline constexpr std::array<uint8_t, 8> kPngSignature{
            0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au
        };

        inline constexpr std::array<uint8_t, 12> kPngIendChunk{
            0x00u, 0x00u, 0x00u, 0x00u,
            0x49u, 0x45u, 0x4Eu, 0x44u,
            0xAEu, 0x42u, 0x60u, 0x82u
        };

        const std::array<uint32_t, 256>& PngCrc32Table() noexcept
        {
            static const std::array<uint32_t, 256> table = []() noexcept
            {
                std::array<uint32_t, 256> t{};
                for (uint32_t n = 0; n < 256u; ++n)
                {
                    uint32_t c = n;
                    for (int k = 0; k < 8; ++k)
                    {
                        c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
                    }
                    t[n] = c;
                }
                return t;
            }();
            return table;
        }

        uint32_t UpdateCrc32(uint32_t crc, const uint8_t* data, size_t len) noexcept
        {
            const auto& table = PngCrc32Table();
            uint32_t c = crc;
            for (size_t i = 0; i < len; ++i)
            {
                c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
            }
            return c;
        }

        uint32_t ComputeChunkCrc32(const uint8_t type[4], const uint8_t* payload, size_t len) noexcept
        {
            uint32_t c = 0xFFFFFFFFu;
            c = UpdateCrc32(c, type, 4);
            if (payload && len > 0)
            {
                c = UpdateCrc32(c, payload, len);
            }
            return c ^ 0xFFFFFFFFu;
        }

        uint32_t ReadBe32(const uint8_t b[4]) noexcept
        {
            return (static_cast<uint32_t>(b[0]) << 24) |
                   (static_cast<uint32_t>(b[1]) << 16) |
                   (static_cast<uint32_t>(b[2]) << 8) |
                   static_cast<uint32_t>(b[3]);
        }

        void WriteBe32(uint8_t b[4], uint32_t value) noexcept
        {
            b[0] = static_cast<uint8_t>((value >> 24) & 0xFFu);
            b[1] = static_cast<uint8_t>((value >> 16) & 0xFFu);
            b[2] = static_cast<uint8_t>((value >> 8) & 0xFFu);
            b[3] = static_cast<uint8_t>(value & 0xFFu);
        }

        bool IsValidPngKeyword(std::string_view keyword) noexcept
        {
            // PNG spec: 1..79 bytes, printable Latin-1 (0x20..0x7E or 0xA1..0xFF),
            // no leading/trailing spaces and no consecutive spaces.
            if (keyword.empty() || keyword.size() > 79) return false;
            if (keyword.front() == ' ' || keyword.back() == ' ') return false;
            bool prevSpace = false;
            for (char ch : keyword)
            {
                const uint8_t b = static_cast<uint8_t>(ch);
                if (!((b >= 0x20u && b <= 0x7Eu) || b >= 0xA1u)) return false;
                if (b == ' ')
                {
                    if (prevSpace) return false;
                    prevSpace = true;
                }
                else
                {
                    prevSpace = false;
                }
            }
            return true;
        }

        std::string Latin1ToUtf8(std::string_view latin1)
        {
            std::string out;
            out.reserve(latin1.size());
            for (char ch : latin1)
            {
                const uint8_t b = static_cast<uint8_t>(ch);
                if (b < 0x80u)
                {
                    out.push_back(static_cast<char>(b));
                }
                else
                {
                    out.push_back(static_cast<char>(0xC0u | (b >> 6)));
                    out.push_back(static_cast<char>(0x80u | (b & 0x3Fu)));
                }
            }
            return out;
        }

        bool ParseITXtChunk(
            const std::vector<uint8_t>& payload,
            std::string_view expectedKeyword,
            std::string& outText)
        {
            // Format: keyword \0 compression_flag (1B) compression_method (1B)
            //         language_tag \0 translated_keyword \0 text
            size_t pos = 0;
            while (pos < payload.size() && payload[pos] != 0u) ++pos;
            if (pos >= payload.size()) return false;

            const std::string_view kw(reinterpret_cast<const char*>(payload.data()), pos);
            if (kw != expectedKeyword) return false;

            ++pos; // NUL after keyword
            if (pos + 2 > payload.size()) return false;
            const uint8_t compressionFlag = payload[pos++];
            const uint8_t compressionMethod = payload[pos++];
            if (compressionFlag != 0u || compressionMethod != 0u) return false;

            // Skip language tag
            while (pos < payload.size() && payload[pos] != 0u) ++pos;
            if (pos >= payload.size()) return false;
            ++pos;

            // Skip translated keyword
            while (pos < payload.size() && payload[pos] != 0u) ++pos;
            if (pos >= payload.size()) return false;
            ++pos;

            outText.assign(
                reinterpret_cast<const char*>(payload.data() + pos),
                payload.size() - pos);
            return true;
        }

        bool ParseTExtChunk(
            const std::vector<uint8_t>& payload,
            std::string_view expectedKeyword,
            std::string& outText)
        {
            // Format: keyword \0 text (ISO-8859-1)
            size_t pos = 0;
            while (pos < payload.size() && payload[pos] != 0u) ++pos;
            if (pos >= payload.size()) return false;

            const std::string_view kw(reinterpret_cast<const char*>(payload.data()), pos);
            if (kw != expectedKeyword) return false;

            ++pos;
            const std::string_view rawText(
                reinterpret_cast<const char*>(payload.data() + pos),
                payload.size() - pos);
            outText = Latin1ToUtf8(rawText);
            return true;
        }
    }

    bool HasPngSignature(std::string_view bytes) noexcept
    {
        if (bytes.size() < kPngSignature.size()) return false;
        for (size_t i = 0; i < kPngSignature.size(); ++i)
        {
            if (static_cast<uint8_t>(bytes[i]) != kPngSignature[i]) return false;
        }
        return true;
    }

    void EmbedPngMetadataChunk(
        const std::filesystem::path& pngPath,
        std::string_view textUtf8,
        std::string_view keyword)
    {
        if (!IsValidPngKeyword(keyword))
        {
            throw std::invalid_argument("Invalid PNG metadata keyword.");
        }
        if (textUtf8.size() > kMaxPngConfigMetadataBytes)
        {
            throw std::invalid_argument("PNG metadata payload exceeds size limit.");
        }

        std::fstream file(pngPath, std::ios::in | std::ios::out | std::ios::binary);
        if (!file)
        {
            throw std::runtime_error("Failed to open PNG file to embed metadata.");
        }

        file.seekg(0, std::ios::end);
        const std::streamoff fileSize = file.tellg();
        if (fileSize < static_cast<std::streamoff>(kPngSignature.size() + kPngIendChunk.size()))
        {
            throw std::runtime_error("PNG file is too small to embed metadata.");
        }

        // Verify PNG signature at offset 0.
        std::array<uint8_t, 8> sig{};
        file.seekg(0, std::ios::beg);
        if (!file.read(reinterpret_cast<char*>(sig.data()), static_cast<std::streamsize>(sig.size())) ||
            sig != kPngSignature)
        {
            throw std::runtime_error("Target file does not have a valid PNG signature.");
        }

        // Verify trailing 12-byte IEND chunk at EOF.
        const std::streamoff iendOffset = fileSize - static_cast<std::streamoff>(kPngIendChunk.size());
        std::array<uint8_t, 12> tail{};
        file.seekg(iendOffset, std::ios::beg);
        if (!file.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tail.size())) ||
            tail != kPngIendChunk)
        {
            throw std::runtime_error("PNG file does not end with a valid IEND chunk.");
        }

        // Build uncompressed UTF-8 iTXt payload:
        // keyword \0 compFlag(0) compMethod(0) langTag(\0) translatedKeyword(\0) textUtf8
        const size_t payloadSize = keyword.size() + 5 + textUtf8.size();
        if (payloadSize > static_cast<size_t>(std::numeric_limits<uint32_t>::max()))
        {
            throw std::overflow_error("PNG iTXt chunk exceeds 32-bit length limit.");
        }

        std::vector<uint8_t> payload;
        payload.reserve(payloadSize);
        payload.insert(payload.end(), keyword.begin(), keyword.end());
        payload.push_back(0u); // NUL after keyword
        payload.push_back(0u); // compression flag = uncompressed
        payload.push_back(0u); // compression method = 0
        payload.push_back(0u); // empty language tag NUL
        payload.push_back(0u); // empty translated keyword NUL
        payload.insert(payload.end(), textUtf8.begin(), textUtf8.end());

        static constexpr uint8_t kITXtType[4]{ 'i', 'T', 'X', 't' };
        uint8_t lenBe[4]{};
        WriteBe32(lenBe, static_cast<uint32_t>(payload.size()));
        uint8_t crcBe[4]{};
        WriteBe32(crcBe, ComputeChunkCrc32(kITXtType, payload.data(), payload.size()));

        file.clear();
        file.seekp(iendOffset, std::ios::beg);
        file.write(reinterpret_cast<const char*>(lenBe), 4);
        file.write(reinterpret_cast<const char*>(kITXtType), 4);
        file.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
        file.write(reinterpret_cast<const char*>(crcBe), 4);
        file.write(reinterpret_cast<const char*>(kPngIendChunk.data()), static_cast<std::streamsize>(kPngIendChunk.size()));
        file.flush();
        if (!file)
        {
            throw std::runtime_error("Failed writing embedded PNG metadata chunk.");
        }
    }

    std::optional<std::string> ReadPngMetadataFromStream(
        std::istream& in,
        std::string_view keyword)
    {
        if (!IsValidPngKeyword(keyword)) return std::nullopt;

        in.clear();
        in.seekg(0, std::ios::end);
        const std::streamoff totalSize = in.tellg();
        if (totalSize < static_cast<std::streamoff>(kPngSignature.size()))
        {
            return std::nullopt;
        }

        in.seekg(0, std::ios::beg);
        std::array<uint8_t, 8> sig{};
        if (!in.read(reinterpret_cast<char*>(sig.data()), static_cast<std::streamsize>(sig.size())) ||
            sig != kPngSignature)
        {
            return std::nullopt;
        }

        std::streamoff offset = static_cast<std::streamoff>(kPngSignature.size());
        while (offset + 12 <= totalSize)
        {
            uint8_t header[8]{};
            in.seekg(offset, std::ios::beg);
            if (!in.read(reinterpret_cast<char*>(header), 8))
            {
                return std::nullopt;
            }

            const uint32_t chunkLen = ReadBe32(header);
            // PNG spec restricts chunk lengths to <= 2^31 - 1.
            if (chunkLen > 0x7FFFFFFFu)
            {
                return std::nullopt;
            }

            const uint64_t nextOffset64 = static_cast<uint64_t>(offset) + 8ULL + static_cast<uint64_t>(chunkLen) + 4ULL;
            if (nextOffset64 > static_cast<uint64_t>(totalSize))
            {
                return std::nullopt;
            }

            const uint8_t* type = header + 4;
            const bool isITXt = (type[0] == 'i' && type[1] == 'T' && type[2] == 'X' && type[3] == 't');
            const bool isTExt = (type[0] == 't' && type[1] == 'E' && type[2] == 'X' && type[3] == 't');
            const bool isIEnd = (type[0] == 'I' && type[1] == 'E' && type[2] == 'N' && type[3] == 'D');

            if ((isITXt || isTExt) && chunkLen <= kMaxPngConfigMetadataBytes + 256u)
            {
                std::vector<uint8_t> payload(chunkLen);
                if (chunkLen > 0 &&
                    !in.read(reinterpret_cast<char*>(payload.data()), static_cast<std::streamsize>(chunkLen)))
                {
                    return std::nullopt;
                }
                uint8_t crcBytes[4]{};
                if (!in.read(reinterpret_cast<char*>(crcBytes), 4))
                {
                    return std::nullopt;
                }

                const uint32_t storedCrc = ReadBe32(crcBytes);
                const uint32_t computedCrc = ComputeChunkCrc32(type, payload.data(), payload.size());
                if (storedCrc == computedCrc)
                {
                    std::string extracted;
                    const bool matched = isITXt
                        ? ParseITXtChunk(payload, keyword, extracted)
                        : ParseTExtChunk(payload, keyword, extracted);
                    if (matched)
                    {
                        if (extracted.size() > kMaxPngConfigMetadataBytes)
                        {
                            return std::nullopt;
                        }
                        return extracted;
                    }
                }
            }

            if (isIEnd)
            {
                break;
            }

            offset = static_cast<std::streamoff>(nextOffset64);
        }

        return std::nullopt;
    }

    std::optional<std::string> ReadPngMetadataFromFile(
        const std::filesystem::path& pngPath,
        std::string_view keyword)
    {
        std::ifstream file(pngPath, std::ios::binary);
        if (!file)
        {
            return std::nullopt;
        }
        return ReadPngMetadataFromStream(file, keyword);
    }

    std::string LoadViewStateJsonFromFile(const std::filesystem::path& path, bool* outWasPng)
    {
        if (outWasPng) *outWasPng = false;

        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            throw std::runtime_error("Cannot open config file.");
        }

        file.seekg(0, std::ios::end);
        const std::streamoff size = file.tellg();
        if (size <= 0)
        {
            throw std::invalid_argument("Config file is empty.");
        }

        file.seekg(0, std::ios::beg);
        char magic[8]{};
        const size_t probeLen = static_cast<size_t>(std::min<std::streamoff>(size, 8));
        if (!file.read(magic, static_cast<std::streamsize>(probeLen)))
        {
            throw std::runtime_error("Failed reading config file.");
        }

        if (HasPngSignature(std::string_view(magic, probeLen)))
        {
            auto embedded = ReadPngMetadataFromStream(file, kPngViewStateMetadataKeyword);
            if (!embedded || embedded->empty())
            {
                throw std::invalid_argument(
                    "PNG file does not contain embedded Mandelbrot Viewer config metadata.");
            }
            if (outWasPng) *outWasPng = true;
            return *embedded;
        }

        if (static_cast<uint64_t>(size) > static_cast<uint64_t>(kMaxConfigJsonFileBytes))
        {
            throw std::invalid_argument("Config JSON file exceeds maximum supported size (4 MB).");
        }

        std::string contents(static_cast<size_t>(size), '\0');
        file.clear();
        file.seekg(0, std::ios::beg);
        if (!file.read(contents.data(), static_cast<std::streamsize>(size)))
        {
            throw std::runtime_error("Failed reading config JSON file.");
        }
        return contents;
    }
}
