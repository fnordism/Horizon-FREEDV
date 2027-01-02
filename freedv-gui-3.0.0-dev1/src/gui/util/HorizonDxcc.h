#pragma once

#include "HorizonAssets.h"
#include <deque>
#include <map>
#include <unordered_map>
#include <wx/bmpbndl.h>
#include <wx/image.h>
#include <wx/tokenzr.h>

namespace HorizonDxcc
{
struct Entity
{
    wxString number, name, flag;
};

inline wxString Asset(const wxString& file, const wxString& folder = {})
{
    wxFileName path(wxStandardPaths::Get().GetExecutablePath());
    path.AppendDir("horizon-dxcc");
    if (!folder.empty()) path.AppendDir(folder);
    path.SetFullName(file);
    return path.GetFullPath();
}

inline const Entity* Lookup(wxString call)
{
    struct Database
    {
        std::deque<Entity> entities;
        std::unordered_map<std::string, const Entity*> exact, prefixes;

        Database()
        {
            const auto path = Asset("prefixes.tsv");
            if (!wxFileExists(path)) return;
            wxFile file(path);
            wxString text;
            if (!file.IsOpened() || !file.ReadAll(&text, wxConvUTF8)) return;
            wxStringTokenizer lines(text, "\r\n");
            while (lines.HasMoreTokens())
            {
                wxStringTokenizer fields(lines.GetNextToken(), "\t");
                const auto number = fields.GetNextToken();
                const auto name = fields.GetNextToken();
                const auto flag = fields.GetNextToken();
                if (number.empty() || name.empty() || !fields.HasMoreTokens()) continue;
                entities.push_back({number, name, flag});
                wxStringTokenizer aliases(fields.GetNextToken(), " ");
                while (aliases.HasMoreTokens())
                {
                    const auto token = aliases.GetNextToken().ToStdString();
                    if (token.front() == '=') exact.try_emplace(token.substr(1), &entities.back());
                    else prefixes.try_emplace(token, &entities.back());
                }
            }
        }
    };
    static const Database data;
    const auto full = call.Trim().Trim(false).Upper().ToStdString();
    if (full.empty() || full.size() > 32 || full.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/") != full.npos ||
        full.ends_with("/MM") || full.ends_with("/AM")) return nullptr;
    if (const auto match = data.exact.find(full); match != data.exact.end()) return match->second;

    auto candidate = full;
    while (!candidate.empty())
    {
        if (const auto match = data.prefixes.find(candidate); match != data.prefixes.end() && candidate.find('/') != candidate.npos)
            return match->second;
        candidate.pop_back();
        if (candidate.find('/') == candidate.npos) break;
    }
    candidate = full.substr(0, full.find('/'));
    if (const auto slash = full.rfind('/'); slash != full.npos && slash + 1 < full.size())
    {
        const auto suffix = full.substr(slash + 1);
        if (suffix != "P" && suffix != "M" && suffix != "QRP" && suffix != "A")
            if (const auto match = data.prefixes.find(suffix); match != data.prefixes.end()) return match->second;
        if (const auto match = data.prefixes.find(candidate); match != data.prefixes.end()) return match->second;
    }
    if (candidate.find_first_of("0123456789") == candidate.npos) return nullptr;
    if (const auto match = data.exact.find(candidate); match != data.exact.end()) return match->second;
    for (; !candidate.empty(); candidate.pop_back())
        if (const auto match = data.prefixes.find(candidate); match != data.prefixes.end()) return match->second;
    return nullptr;
}

inline wxBitmapBundle Bitmap(const wxString& file, const wxString& folder)
{
    static std::map<wxString, wxBitmapBundle> cache;
    const auto path = Asset(file + ".png", folder);
    auto [entry, inserted] = cache.try_emplace(path);
    if (inserted && wxFileExists(path))
    {
        const wxImage image(path, wxBITMAP_TYPE_PNG);
        if (image.IsOk())
        {
            const auto small = image.Scale(image.GetWidth() / 2, image.GetHeight() / 2, wxIMAGE_QUALITY_HIGH);
            entry->second = wxBitmapBundle::FromBitmaps(wxBitmap(small), wxBitmap(image));
        }
    }
    return entry->second;
}

inline wxBitmap Flag(const Entity& entity, wxWindow* forWindow)
{
    const auto bundle = entity.flag == "-" ? wxBitmapBundle() : Bitmap(entity.flag, "flags");
    return bundle.IsOk() ? bundle.GetBitmapFor(forWindow) : wxBitmap();
}

inline wxString Description(const wxString& call)
{
    const auto* entity = Lookup(call);
    return entity ? entity->name + "  |  DXCC " + entity->number : wxString();
}
}
