#pragma once

#include <wx/file.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>

namespace HorizonAssets
{
inline wxString InstalledFile(const wxString& name)
{
    wxFileName path(wxStandardPaths::Get().GetExecutablePath());
    path.SetFullName(name);
    return path.GetFullPath();
}

#ifdef __WXMSW__
inline wxString Language()
{
    wxFile file;
    wxString contents;
    const auto path = InstalledFile("horizon-language.txt");
    if (wxFileExists(path) && file.Open(path) && file.Length() <= 16 && file.ReadAll(&contents))
        return contents.Trim().Trim(false) == "ja" ? "ja" : "en";
    return "en";
}

inline bool SetLanguage(const wxString& language)
{
    wxFile file;
    return file.Create(InstalledFile("horizon-language.txt"), true) &&
        file.Write(language, wxConvUTF8) && file.Close();
}
#endif
}
