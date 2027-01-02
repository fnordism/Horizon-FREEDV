#pragma once

#include "HorizonLogLink.h"
#include <array>
#include <optional>

namespace HorizonRelease
{
inline constexpr auto Repository = "https://github.com/hb9tih/Horizon-FREEDV/releases";
inline constexpr auto Feed = "https://api.github.com/repos/hb9tih/Horizon-FREEDV/releases/latest";
using Version = std::array<unsigned, 3>;

inline std::optional<Version> ParseVersion(std::string_view name)
{
    if (name.starts_with('v') || name.starts_with('V')) name.remove_prefix(1);
    Version result{};
    for (size_t index = 0; index < result.size(); ++index)
    {
        if (name.empty()) return std::nullopt;
        const auto end = name.data() + name.size();
        const auto [next, error] = std::from_chars(name.data(), end, result[index]);
        if (error != std::errc()) return std::nullopt;
        if (next == end) return index > 0 ? std::optional{result} : std::nullopt;
        if (*next != '.') return std::nullopt;
        name.remove_prefix(next - name.data() + 1);
    }
    return std::nullopt;
}

struct Release
{
    std::string tag;
    std::string page;
    std::string windowsInstaller;
    Version version;
    std::string notes;
};

inline std::optional<Release> Read(std::string_view data)
{
    if (data.size() > 1024 * 1024) return std::nullopt;
    const auto payload = HorizonLogLink::Json::Parse(data);
    const auto tag = payload.Get("tag_name").String();
    const auto version = ParseVersion(tag);
    if (!version || payload.Get("draft").Boolean() || payload.Get("prerelease").Boolean())
        return std::nullopt;

    Release result{tag, std::string(Repository) + "/tag/" + tag, {}, *version, payload.Get("body").String()};
    for (const auto& asset : payload.Get("assets").Array())
    {
        const auto name = asset.Get("name").String();
        constexpr std::string_view prefix = "Horizon-FREEDV-";
        constexpr std::string_view suffix = "-Windows-x64.exe";
        if (name.size() <= prefix.size() + suffix.size() ||
            !name.starts_with(prefix) || !name.ends_with(suffix)) continue;
        const auto assetVersion = ParseVersion(std::string_view(name).substr(
            prefix.size(), name.size() - prefix.size() - suffix.size()));
        if (assetVersion == version && asset.Get("state").String() == "uploaded")
        {
            result.windowsInstaller = std::string(Repository) + "/download/" + tag + "/" + name;
            break;
        }
    }
    return result;
}
}
