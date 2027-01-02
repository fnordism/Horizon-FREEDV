#pragma once
#include <wx/config.h>

namespace HorizonPreferences
{
inline bool Enabled(const wxString& key)
{
    if (auto* config = wxConfigBase::Get(false))
        return config->ReadBool("/Horizon/" + key, false);
    return false;
}

inline void Set(const wxString& key, bool value)
{
    if (auto* config = wxConfigBase::Get(false))
    {
        config->Write("/Horizon/" + key, value);
        config->Flush();
    }
}

struct CallingFrequency
{
    const char* band;
    const char* frequency;
    const char* mode;
    const char* radeV2Frequency = nullptr;

    const char* Frequency(bool radeV2) const
    {
        return radeV2 && radeV2Frequency ? radeV2Frequency : frequency;
    }

    const char* Sideband(bool radeV2) const { return radeV2 ? "USB" : mode; }
};

// FreeDV 3.0 moves the former LSB calling channels down by 3 kHz for RADEV2 USB.
inline constexpr CallingFrequency Frequencies[] = {
    {"160 m", "1.870", "LSB", "1.867"},
    {"80 m", "3.625", "LSB", "3.622"}, {"80 m", "3.643", "LSB", "3.640"},
    {"80 m", "3.693", "LSB", "3.690"}, {"80 m", "3.697", "LSB", "3.694"}, {"80 m", "3.803", "LSB", "3.800"},
    {"60 m", "5.4035", "USB"}, {"60 m", "5.3685", "USB"},
    {"40 m", "7.177", "LSB", "7.174"}, {"40 m", "7.197", "LSB", "7.194"},
    {"20 m", "14.236", "USB"}, {"20 m", "14.240", "USB"},
    {"17 m", "18.118", "USB"}, {"15 m", "21.313", "USB"}, {"12 m", "24.933", "USB"},
    {"10 m", "28.330", "USB"}, {"10 m", "28.720", "USB"},
    {"10 GHz (QO-100)", "10489.640", "USB"}
};

inline void SetFavorite(const char* frequency, bool value)
{
    Set("Favorites/" + wxString::FromAscii(frequency), value);
}

inline bool Favorite(const char* frequency)
{
    return Enabled("Favorites/" + wxString::FromAscii(frequency));
}
}
