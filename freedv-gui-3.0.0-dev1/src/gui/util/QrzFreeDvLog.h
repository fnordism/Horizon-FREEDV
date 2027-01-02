#pragma once
#include <array>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace QrzFreeDvLog
{
inline constexpr std::array<std::string_view, 15> Bands{
    "160M", "80M", "60M", "40M", "30M", "20M", "17M", "15M",
    "12M", "10M", "6M", "4M", "2M", "70CM", "3CM"
};
struct Count { unsigned worked = 0, confirmed = 0; };
using Counts = std::array<Count, Bands.size()>;
struct Page { size_t records = 0; uint64_t maxId = 0; Counts counts; };

inline std::string Upper(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    std::string result(s);
    for (char& c : result) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return result;
}

inline std::string Decode(std::string_view s)
{
    std::string result;
    while (!s.empty())
    {
        if (s[0] == '%' && s.size() >= 3)
        {
            unsigned value = 0;
            auto hex = std::from_chars(s.data() + 1, s.data() + 3, value, 16);
            if (hex.ec == std::errc() && hex.ptr == s.data() + 3)
            {
                result += static_cast<char>(value);
                s.remove_prefix(3);
                continue;
            }
        }
        result += s[0] == '+' ? ' ' : s[0];
        s.remove_prefix(1);
    }
    return result;
}

inline std::string DecodeHtmlAdif(std::string_view text)
{
    std::string decoded;
    while (!text.empty())
    {
        const auto end = text[0] == '&' ? text.find(';') : text.npos;
        if (end != text.npos && end <= 12)
        {
            const auto entity = text.substr(1, end - 1);
            uint32_t code = 0;
            if (entity == "lt") code = '<';
            else if (entity == "gt") code = '>';
            else if (entity == "amp") code = '&';
            else if (entity == "quot") code = '"';
            else if (entity == "apos" || entity == "#39") code = '\'';
            else if (entity.starts_with("#"))
            {
                auto digits = entity.substr(1);
                const bool hex = digits.starts_with("x") || digits.starts_with("X");
                if (hex) digits.remove_prefix(1);
                const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), code, hex ? 16 : 10);
                if (parsed.ec != std::errc() || parsed.ptr != digits.data() + digits.size()) code = 0;
            }
            if (code && code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff))
            {
                if (code < 0x80) decoded += static_cast<char>(code);
                else
                {
                    const int tails = code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
                    decoded += static_cast<char>((tails == 1 ? 0xc0 : tails == 2 ? 0xe0 : 0xf0) | (code >> (6 * tails)));
                    for (int n = tails - 1; n >= 0; --n)
                        decoded += static_cast<char>(0x80 | ((code >> (6 * n)) & 0x3f));
                }
                text.remove_prefix(end + 1);
                continue;
            }
        }
        decoded += text.front();
        text.remove_prefix(1);
    }
    return decoded;
}

inline std::map<std::string, std::string> Response(std::string_view text)
{
    std::map<std::string, std::string> fields;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    while (!text.empty())
    {
        const auto next = text.find('&');
        const auto pair = text.substr(0, next);
        if (const auto eq = pair.find('='); eq != pair.npos)
        {
            const auto name = Upper(Decode(pair.substr(0, eq)));
            const auto value = pair.substr(eq + 1);
            if (name == "ADIF")
            {
                const auto tail = text.substr(eq + 1);
                if (value.find('<') != value.npos)
                {
                    fields.try_emplace(name, tail);
                    break;
                }
                if (tail.find("&lt;") != tail.npos && value.find('%') == value.npos)
                {
                    fields.try_emplace(name, DecodeHtmlAdif(tail));
                    break;
                }
            }
            fields.try_emplace(name, Decode(value));
        }
        if (next == text.npos) break;
        text.remove_prefix(next + 1);
    }
    return fields;
}

enum class KeyStatus { Accepted, Rejected, Unreadable };

inline KeyStatus ReadKeyStatus(std::string_view reply)
{
    const auto fields = Response(reply);
    const auto result = fields.find("RESULT");
    const auto status = fields.find("STATUS");
    if (status != fields.end() && Upper(status->second) == "AUTH") return KeyStatus::Rejected;
    if (result == fields.end()) return KeyStatus::Unreadable;
    const auto value = Upper(result->second);
    if (value == "OK") return KeyStatus::Accepted;
    if (value == "FAIL" || value == "AUTH") return KeyStatus::Rejected;
    return KeyStatus::Unreadable;
}

inline bool IsFreeDv(const std::string& value)
{
    return value == "FREEDV" || value == "RADEV1" || value == "RADEV2" || value == "RADE V1" ||
           value == "RADE V2" || value == "NBEE TV" || value == "NBEETV";
}

inline Page ReadAdif(std::string_view text, const std::string& call)
{
    Page page{};
    std::map<std::string, std::string> fields;
    for (size_t pos = 0; (pos = text.find('<', pos)) != text.npos;)
    {
        const auto end = text.find('>', pos + 1);
        if (end == text.npos) throw std::runtime_error("ADIF tag");
        const auto tag = text.substr(pos + 1, end - pos - 1);
        pos = end + 1;
        const auto colon = tag.find(':');
        const auto name = Upper(tag.substr(0, colon));
        if (name == "EOH") { fields.clear(); continue; }
        if (name == "EOR")
        {
            ++page.records;
            const auto id = fields["APP_QRZLOG_LOGID"];
            uint64_t number = 0;
            const auto scan = std::from_chars(id.data(), id.data() + id.size(), number);
            if (scan.ec == std::errc() && scan.ptr == id.data() + id.size() && number > page.maxId)
                page.maxId = number;
            if (fields["CALL"] == call && (IsFreeDv(fields["MODE"]) || IsFreeDv(fields["SUBMODE"])))
                for (size_t i = 0; i < Bands.size(); ++i)
                    if (fields["BAND"] == Bands[i])
                    {
                        ++page.counts[i].worked;
                        if (fields["APP_QRZLOG_STATUS"] == "C") ++page.counts[i].confirmed;
                        break;
                    }
            fields.clear();
            continue;
        }
        if (colon == tag.npos) continue;
        auto length = tag.substr(colon + 1);
        length = length.substr(0, length.find(':'));
        size_t size = 0;
        const auto read = std::from_chars(length.data(), length.data() + length.size(), size);
        if (read.ec != std::errc() || read.ptr != length.data() + length.size() || size > text.size() - pos)
            throw std::runtime_error("ADIF length");
        if (name == "CALL" || name == "BAND" || name == "MODE" || name == "SUBMODE" ||
            name == "APP_QRZLOG_STATUS" || name == "APP_QRZLOG_LOGID")
            fields[name] = Upper(text.substr(pos, size));
        pos += size;
    }
    if (!fields.empty()) throw std::runtime_error("ADIF record");
    return page;
}

enum class Error { None, Access, Rejected, InvalidResponse };

template<class FetchPage>
std::optional<Counts> ReadContact(const std::string& call, FetchPage&& fetch, Error* error = nullptr)
{
    constexpr unsigned pageSize = 250;
    if (error) *error = Error::InvalidResponse;
    Counts counts{};
    uint64_t cursor = 0;
    for (unsigned i = 0; i < 64; ++i)
    {
        auto fields = Response(fetch(cursor, pageSize));
        const auto status = Upper(fields["STATUS"]);
        const auto state = status == "AUTH" || fields["RESULT"].empty() ? status : Upper(fields["RESULT"]);
        auto reason = Upper(fields["REASON"]);
        if (!reason.empty() && reason.back() == '.') reason.pop_back();
        const bool noMatch = state == "FAIL" && (fields["COUNT"].empty() || fields["COUNT"] == "0") &&
            (reason == "NO MATCHING RECORDS" || reason == "NO RECORDS FOUND" ||
                reason == "NO MATCHING QSOS" || reason == "NO QSOS FOUND");
        if ((noMatch || (state == "OK" && Upper(fields["COUNT"]) == "0")) && fields["ADIF"].empty())
        {
            if (error) *error = Error::None;
            return counts;
        }
        if (state != "OK")
        {
            if (error && (state == "AUTH" || state == "FAIL"))
                *error = state == "AUTH" || reason.find("API KEY") != reason.npos ||
                    reason.find("ACCESS KEY") != reason.npos || reason.find("SUBSCRI") != reason.npos ||
                    reason.find("UNAUTHOR") != reason.npos ? Error::Access : Error::Rejected;
            return std::nullopt;
        }
        Page page{};
        try { page = ReadAdif(fields["ADIF"], call); }
        catch (const std::runtime_error&) { return std::nullopt; }
        if (page.records == 0 && Upper(fields["COUNT"]) == "0")
        {
            if (error) *error = Error::None;
            return counts;
        }
        if (!page.records || page.records > pageSize || (cursor != 0 && page.maxId < cursor))
            return std::nullopt;
        for (size_t band = 0; band < counts.size(); ++band)
        {
            counts[band].worked += page.counts[band].worked;
            counts[band].confirmed += page.counts[band].confirmed;
        }
        if (page.records < pageSize)
        {
            if (error) *error = Error::None;
            return counts;
        }
        if (!page.maxId || page.maxId == std::numeric_limits<uint64_t>::max()) return std::nullopt;
        cursor = page.maxId + 1;
    }
    return std::nullopt;
}
}
