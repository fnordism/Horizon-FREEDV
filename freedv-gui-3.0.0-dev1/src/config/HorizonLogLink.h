#pragma once

#include <charconv>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace HorizonLogLink
{
// Reads the small JSON records emitted by Horizon LOG's System.Text.Json writer.
class Json
{
    std::string_view value_;
    static void Space(std::string_view text, size_t& i)
    {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    }

    static bool Scan(std::string_view text, size_t& i, unsigned depth)
    {
        Space(text, i);
        if (i >= text.size() || depth >= 32) return false;
        if (text[i] == '"')
        {
            for (++i; i < text.size(); ++i)
            {
                if (text[i] == '"') { ++i; return true; }
                if (text[i] == '\\' && ++i >= text.size()) return false;
            }
            return false;
        }
        if (text[i] == '{' || text[i] == '[')
        {
            const bool object = text[i++] == '{';
            const char close = object ? '}' : ']';
            Space(text, i);
            if (i < text.size() && text[i] == close) { ++i; return true; }
            while (i < text.size())
            {
                if (object)
                {
                    Space(text, i);
                    if (i >= text.size() || text[i] != '"' || !Scan(text, i, depth + 1)) return false;
                    Space(text, i);
                    if (i >= text.size() || text[i++] != ':') return false;
                }
                if (!Scan(text, i, depth + 1)) return false;
                Space(text, i);
                if (i >= text.size()) return false;
                if (text[i] == close) { ++i; return true; }
                if (text[i++] != ',') return false;
            }
            return false;
        }
        const auto start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i])) &&
            text[i] != ',' && text[i] != '}' && text[i] != ']')
            ++i;
        return i != start;
    }

public:
    explicit Json(std::string_view value = {}) : value_(value) {}
    static Json Parse(std::string_view text)
    {
        if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
        size_t start = 0;
        Space(text, start);
        size_t end = start;
        if (!Scan(text, end, 0)) return Json();
        auto value = text.substr(start, end - start);
        Space(text, end);
        return end == text.size() ? Json(value) : Json();
    }
    Json Get(std::string_view key) const
    {
        if (value_.empty() || value_.front() != '{') return Json();
        size_t i = 1;
        while (i < value_.size())
        {
            Space(value_, i);
            if (i >= value_.size() || value_[i] == '}') return Json();
            const auto nameStart = i;
            if (!Scan(value_, i, 0)) break;
            const auto name = value_.substr(nameStart + 1, i - nameStart - 2);
            Space(value_, i);
            if (i >= value_.size() || value_[i++] != ':') break;
            Space(value_, i);
            const auto start = i;
            if (!Scan(value_, i, 0)) break;
            if (name == key) return Json(value_.substr(start, i - start));
            Space(value_, i);
            if (i >= value_.size() || value_[i++] != ',') break;
        }
        return Json();
    }
    std::vector<Json> Array() const
    {
        std::vector<Json> result;
        if (value_.empty() || value_[0] != '[') return result;
        size_t i = 1;
        while (i < value_.size())
        {
            Space(value_, i);
            if (i >= value_.size() || value_[i] == ']') break;
            const auto start = i;
            if (!Scan(value_, i, 0)) break;
            result.emplace_back(value_.substr(start, i - start));
            Space(value_, i);
            if (i >= value_.size() || value_[i++] != ',') break;
        }
        return result;
    }
    int Integer(int fallback = 0) const
    {
        if (value_.empty()) return fallback;
        int number = 0;
        const auto parsed = std::from_chars(value_.data(), value_.data() + value_.size(), number);
        return parsed.ec == std::errc() && parsed.ptr == value_.data() + value_.size() ? number : fallback;
    }
    double Number(double fallback = 0) const
    {
        if (value_.empty()) return fallback;
        double number = 0;
        const auto parsed = std::from_chars(value_.data(), value_.data() + value_.size(), number);
        return parsed.ec == std::errc() && parsed.ptr == value_.data() + value_.size() ? number : fallback;
    }
    bool Boolean() const { return value_ == "true"; }
    std::string String() const
    {
        std::string result;
        if (value_.size() < 2 || value_[0] != '"' || value_.back() != '"') return result;
        for (size_t i = 1; i + 1 < value_.size(); ++i)
        {
            auto c = value_[i];
            if (c == '\\')
            {
                if (++i + 1 >= value_.size()) return {};
                c = value_[i];
                if (c == 'u')
                {
                    if (i + 4 >= value_.size()) return {};
                    unsigned ascii = 0;
                    const auto scan = std::from_chars(value_.data() + i + 1, value_.data() + i + 5, ascii, 16);
                    if (scan.ec != std::errc() || scan.ptr != value_.data() + i + 5) return {};
                    result += ascii >= 32 && ascii <= 126 ? static_cast<char>(ascii) : '?';
                    i += 4;
                    continue;
                }
                if (c != '\\' && c != '"' && c != '/') return {};
            }
            result += c;
        }
        return result;
    }
};

inline bool ValidPort(int port) { return port > 0 && port <= 65535; }

template<typename IsListening>
inline int UdpPort(const Json& inputs, int current, IsListening isListening, bool& hasCompatibleInput)
{
    std::vector<int> candidates, named;
    for (const auto& entry : inputs.Get("Inbound").Array())
    {
        const int port = entry.Get("Port").Integer();
        if (!entry.Get("Enabled").Boolean() || entry.Get("RawAdif").Boolean() ||
            !entry.Get("MulticastGroup").String().empty() || !ValidPort(port)) continue;
        hasCompatibleInput = true;
        if (!isListening(port)) continue;
        candidates.push_back(port);
        auto name = entry.Get("Name").String();
        for (char& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (name.find("FREEDV") != name.npos) named.push_back(port);
    }
    const auto& preferred = named.empty() ? candidates : named;
    for (const int port : preferred) if (port == current) return current;
    return preferred.empty() ? 0 : preferred.front();
}
}
