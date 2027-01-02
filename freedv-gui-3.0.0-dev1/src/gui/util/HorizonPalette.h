#pragma once
#include <wx/colour.h>

namespace HorizonPalette
{
inline const wxColour Banner{12, 23, 40};
inline wxColour Card{16, 27, 43};
inline wxColour Well{26, 43, 62};
inline wxColour Border{49, 70, 92};
inline const wxColour Text{240, 246, 252};
inline wxColour Muted{167, 189, 209};
inline const wxColour Selected{105, 226, 209};
inline const wxColour SelectionInk{15, 52, 64};
inline const wxColour LiveTx{255, 159, 110};
inline const wxColour HamDvRx{178, 159, 255};
inline const wxColour HamDvTx{233, 145, 255};
inline const wxColour ActiveControl{255, 133, 133};
inline const wxColour TxInk{64, 33, 27};
inline const wxColour PttAmber{255, 189, 75};
inline const wxColour Waiting = PttAmber;
inline void ApplyContrast(bool enabled)
{
    Card = enabled ? wxColour(9, 14, 22) : wxColour(16, 27, 43);
    Well = enabled ? wxColour(32, 48, 66) : wxColour(26, 43, 62);
    Border = enabled ? wxColour(106, 133, 160) : wxColour(49, 70, 92);
    Muted = enabled ? wxColour(231, 240, 250) : wxColour(167, 189, 209);
}
}
