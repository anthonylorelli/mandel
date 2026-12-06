#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Mandelbrot::detail
{
    inline std::string_view StripUtf8Bom(std::string_view input) noexcept
    {
        if (input.size() >= 3 &&
            static_cast<uint8_t>(input[0]) == 0xEFu &&
            static_cast<uint8_t>(input[1]) == 0xBBu &&
            static_cast<uint8_t>(input[2]) == 0xBFu)
        {
            input.remove_prefix(3);
        }
        return input;
    }

    inline std::string EscapeJsonUtf8(std::string_view raw)
    {
        std::string escaped;
        escaped.reserve(raw.size());
        for (char ch : raw)
        {
            const uint8_t b = static_cast<uint8_t>(ch);
            switch (ch)
            {
            case '"':  escaped += "\\\""; break;
            case '\\': escaped += "\\\\"; break;
            case '\b': escaped += "\\b"; break;
            case '\f': escaped += "\\f"; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default:
                if (b < 0x20u)
                {
                    constexpr char kHex[] = "0123456789abcdef";
                    escaped += "\\u00";
                    escaped.push_back(kHex[(b >> 4) & 0xFu]);
                    escaped.push_back(kHex[b & 0xFu]);
                }
                else
                {
                    escaped.push_back(ch);
                }
                break;
            }
        }
        return escaped;
    }

    // Minimal, strict JSON value representation shared by ViewStateJson and UserLibrary.
    struct JsonValue
    {
        struct Number { std::string raw; double numeric{}; };
        using Array = std::vector<JsonValue>;
        using Object = std::map<std::string, JsonValue>;
        using Storage = std::variant<std::nullptr_t, bool, Number, std::string, Array, Object>;

        Storage data{ nullptr };
    };

    class JsonParser
    {
    public:
        explicit JsonParser(std::string_view input) : m_text(StripUtf8Bom(input)) {}

        JsonValue Parse()
        {
            SkipWhitespace();
            JsonValue root = ParseValue();
            SkipWhitespace();
            if (m_pos != m_text.size())
            {
                throw std::invalid_argument("Unexpected trailing characters in JSON document.");
            }
            return root;
        }

    private:
        static constexpr int kMaxNestingDepth = 64;

        void SkipWhitespace() noexcept
        {
            while (m_pos < m_text.size())
            {
                const char c = m_text[m_pos];
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++m_pos;
                else break;
            }
        }

        JsonValue ParseValue()
        {
            SkipWhitespace();
            if (m_pos >= m_text.size())
            {
                throw std::invalid_argument("Unexpected end of JSON document.");
            }
            const char c = m_text[m_pos];
            if (c == '{') return ParseObject();
            if (c == '[') return ParseArray();
            if (c == '"') return JsonValue{ ParseString() };
            if (c == 't') { ConsumeLiteral("true"); return JsonValue{ true }; }
            if (c == 'f') { ConsumeLiteral("false"); return JsonValue{ false }; }
            if (c == 'n') { ConsumeLiteral("null"); return JsonValue{ nullptr }; }
            if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber();
            throw std::invalid_argument("Invalid token in JSON document.");
        }

        void ConsumeLiteral(std::string_view lit)
        {
            if (m_text.substr(m_pos, lit.size()) != lit)
            {
                throw std::invalid_argument("Invalid literal in JSON document.");
            }
            m_pos += lit.size();
        }

        std::string ParseString()
        {
            if (m_pos >= m_text.size() || m_text[m_pos] != '"')
            {
                throw std::invalid_argument("Expected string in JSON document.");
            }
            ++m_pos;
            std::string result;
            while (m_pos < m_text.size())
            {
                const char c = m_text[m_pos++];
                if (c == '"') return result;
                if (c == '\\')
                {
                    if (m_pos >= m_text.size()) throw std::invalid_argument("Unterminated escape in JSON string.");
                    const char esc = m_text[m_pos++];
                    switch (esc)
                    {
                    case '"': result.push_back('"'); break;
                    case '\\': result.push_back('\\'); break;
                    case '/': result.push_back('/'); break;
                    case 'b': result.push_back('\b'); break;
                    case 'f': result.push_back('\f'); break;
                    case 'n': result.push_back('\n'); break;
                    case 'r': result.push_back('\r'); break;
                    case 't': result.push_back('\t'); break;
                    case 'u':
                    {
                        auto parseHex4 = [&]() -> uint32_t
                        {
                            if (m_pos + 4 > m_text.size()) throw std::invalid_argument("Invalid \\u escape in JSON string.");
                            uint32_t v = 0;
                            const auto [ptr, ec] = std::from_chars(m_text.data() + m_pos, m_text.data() + m_pos + 4, v, 16);
                            if (ec != std::errc{} || ptr != m_text.data() + m_pos + 4)
                                throw std::invalid_argument("Invalid hex digits in \\u escape in JSON string.");
                            m_pos += 4;
                            return v;
                        };
                        uint32_t cp = parseHex4();
                        if (cp >= 0xD800u && cp <= 0xDBFFu)
                        {
                            if (m_pos + 2 > m_text.size() || m_text[m_pos] != '\\' || m_text[m_pos + 1] != 'u')
                                throw std::invalid_argument("Unpaired high surrogate in JSON string.");
                            m_pos += 2;
                            const uint32_t lo = parseHex4();
                            if (lo < 0xDC00u || lo > 0xDFFFu)
                                throw std::invalid_argument("Invalid low surrogate in JSON string.");
                            cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                        }
                        else if (cp >= 0xDC00u && cp <= 0xDFFFu)
                        {
                            throw std::invalid_argument("Unpaired low surrogate in JSON string.");
                        }
                        if (cp < 0x80u) result.push_back(static_cast<char>(cp));
                        else if (cp < 0x800u)
                        {
                            result.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                            result.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                        }
                        else if (cp < 0x10000u)
                        {
                            result.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                            result.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                            result.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                        }
                        else
                        {
                            result.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                            result.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                            result.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                            result.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                        }
                        break;
                    }
                    default:
                        throw std::invalid_argument("Unsupported escape sequence in JSON string.");
                    }
                }
                else if (static_cast<unsigned char>(c) < 0x20u)
                {
                    throw std::invalid_argument("Unescaped control character in JSON string.");
                }
                else
                {
                    result.push_back(c);
                }
            }
            throw std::invalid_argument("Unterminated string in JSON document.");
        }

        JsonValue ParseNumber()
        {
            const size_t start = m_pos;
            if (m_pos < m_text.size() && m_text[m_pos] == '-') ++m_pos;
            if (m_pos >= m_text.size()) throw std::invalid_argument("Invalid number in JSON document.");
            if (m_text[m_pos] == '0')
            {
                ++m_pos;
            }
            else if (m_text[m_pos] >= '1' && m_text[m_pos] <= '9')
            {
                while (m_pos < m_text.size() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') ++m_pos;
            }
            else
            {
                throw std::invalid_argument("Invalid number in JSON document.");
            }
            if (m_pos < m_text.size() && m_text[m_pos] == '.')
            {
                ++m_pos;
                if (m_pos >= m_text.size() || m_text[m_pos] < '0' || m_text[m_pos] > '9')
                    throw std::invalid_argument("Invalid fraction in JSON number.");
                while (m_pos < m_text.size() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') ++m_pos;
            }
            if (m_pos < m_text.size() && (m_text[m_pos] == 'e' || m_text[m_pos] == 'E'))
            {
                ++m_pos;
                if (m_pos < m_text.size() && (m_text[m_pos] == '+' || m_text[m_pos] == '-')) ++m_pos;
                if (m_pos >= m_text.size() || m_text[m_pos] < '0' || m_text[m_pos] > '9')
                    throw std::invalid_argument("Invalid exponent in JSON number.");
                while (m_pos < m_text.size() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') ++m_pos;
            }
            const std::string raw(m_text.substr(start, m_pos - start));
            double value = 0.0;
            const auto [ptr, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), value);
            if (ec == std::errc::result_out_of_range && ptr == raw.data() + raw.size())
            {
                // std::from_chars leaves `value` unmodified on both overflow and underflow;
                // determine base-10 magnitude directly from the validated JSON token.
                size_t i = (!raw.empty() && raw[0] == '-') ? 1u : 0u;
                const size_t expPos = raw.find_first_of("eE", i);
                const size_t mantEnd = (expPos == std::string::npos) ? raw.size() : expPos;
                const size_t dotPos = raw.find('.', i);
                const size_t intEnd = (dotPos == std::string::npos || dotPos > mantEnd) ? mantEnd : dotPos;

                int64_t mantExp10 = 0;
                bool hasNonZeroDigit = false;
                for (size_t j = i; j < mantEnd; ++j)
                {
                    if (raw[j] >= '1' && raw[j] <= '9')
                    {
                        mantExp10 = (j < intEnd)
                            ? static_cast<int64_t>(intEnd - j - 1)
                            : -static_cast<int64_t>(j - dotPos);
                        hasNonZeroDigit = true;
                        break;
                    }
                }

                int64_t explicitExp10 = 0;
                if (expPos != std::string::npos)
                {
                    size_t k = expPos + 1;
                    bool expNeg = false;
                    if (k < raw.size() && (raw[k] == '+' || raw[k] == '-'))
                    {
                        expNeg = (raw[k] == '-');
                        ++k;
                    }
                    const int64_t expClamp = std::max<int64_t>(
                        1'000'000,
                        static_cast<int64_t>(raw.size()) + 1000);
                    while (k < raw.size() && raw[k] >= '0' && raw[k] <= '9')
                    {
                        if (explicitExp10 < expClamp)
                        {
                            explicitExp10 = explicitExp10 * 10 + static_cast<int64_t>(raw[k] - '0');
                        }
                        ++k;
                    }
                    if (expNeg) explicitExp10 = -explicitExp10;
                }

                if (!hasNonZeroDigit || (mantExp10 + explicitExp10) < 0)
                {
                    // Sub-double underflow (e.g., 1e-350): retain exact raw text for BigFloat fields.
                    return JsonValue{ JsonValue::Number{ raw, 0.0 } };
                }
                throw std::invalid_argument("Out-of-range number in JSON document.");
            }
            if (ec != std::errc{} || ptr != raw.data() + raw.size() || !std::isfinite(value))
            {
                throw std::invalid_argument("Out-of-range number in JSON document.");
            }
            return JsonValue{ JsonValue::Number{ raw, value } };
        }

        JsonValue ParseArray()
        {
            if (++m_depth > kMaxNestingDepth) throw std::invalid_argument("JSON document exceeds maximum nesting depth.");
            struct DepthGuard { int& d; ~DepthGuard() { --d; } } guard{ m_depth };
            ++m_pos; // '['
            JsonValue::Array arr;
            SkipWhitespace();
            if (m_pos < m_text.size() && m_text[m_pos] == ']')
            {
                ++m_pos;
                return JsonValue{ std::move(arr) };
            }
            for (;;)
            {
                arr.push_back(ParseValue());
                SkipWhitespace();
                if (m_pos >= m_text.size()) throw std::invalid_argument("Unterminated array in JSON document.");
                if (m_text[m_pos] == ']') { ++m_pos; break; }
                if (m_text[m_pos] != ',') throw std::invalid_argument("Expected ',' or ']' in JSON array.");
                ++m_pos;
            }
            return JsonValue{ std::move(arr) };
        }

        JsonValue ParseObject()
        {
            if (++m_depth > kMaxNestingDepth) throw std::invalid_argument("JSON document exceeds maximum nesting depth.");
            struct DepthGuard { int& d; ~DepthGuard() { --d; } } guard{ m_depth };
            ++m_pos; // '{'
            JsonValue::Object obj;
            SkipWhitespace();
            if (m_pos < m_text.size() && m_text[m_pos] == '}')
            {
                ++m_pos;
                return JsonValue{ std::move(obj) };
            }
            for (;;)
            {
                SkipWhitespace();
                std::string key = ParseString();
                SkipWhitespace();
                if (m_pos >= m_text.size() || m_text[m_pos] != ':')
                    throw std::invalid_argument("Expected ':' after key in JSON object.");
                ++m_pos;
                obj[std::move(key)] = ParseValue();
                SkipWhitespace();
                if (m_pos >= m_text.size()) throw std::invalid_argument("Unterminated object in JSON document.");
                if (m_text[m_pos] == '}') { ++m_pos; break; }
                if (m_text[m_pos] != ',') throw std::invalid_argument("Expected ',' or '}' in JSON object.");
                ++m_pos;
            }
            return JsonValue{ std::move(obj) };
        }

        std::string_view m_text;
        size_t m_pos{ 0 };
        int m_depth{ 0 };
    };
}
