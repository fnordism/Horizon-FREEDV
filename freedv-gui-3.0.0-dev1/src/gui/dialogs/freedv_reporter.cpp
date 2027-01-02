#include <wx/wfstream.h>
#include <wx/dirdlg.h>
#include <wx/filename.h>
//==========================================================================
// Name:            freedv_reporter.cpp
// Purpose:         Dialog that displays current FreeDV Reporter spots
// Created:         Jun 12, 2023
// Authors:         Mooneer Salem
// 
// License:
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 3,
//  as published by the Free Software Foundation.  This program is
//  distributed in the hope that it will be useful, but WITHOUT ANY
//  WARRANTY; without even the implied warranty of MERCHANTABILITY or
//  FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public
//  License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; if not, see <http://www.gnu.org/licenses/>.
//
//==========================================================================

#include "logging/WSJTXNetworkLogger.h"
#include "RadioText.h"
#include "../util/HorizonPreferences.h"
#include <wx/dcbuffer.h>
#include <sstream>
#include <string>
#include <set>
#include <memory>
#include <algorithm>
#include <deque>
#include <math.h>
#include <wx/datetime.h>
#include <wx/gauge.h>
#include <wx/statbmp.h>
#include <wx/utils.h>
#include <wx/dc.h>
#include <wx/control.h>
#include <wx/display.h>
#include <wx/frame.h>
#if defined(__WXMSW__) && defined(HORIZON_WEB_MAP)
#include <wx/webview.h>
#include <wx/stdpaths.h>
#endif
#include "../util/HorizonPalette.h"
#include <wx/popupwin.h>
#include "../util/HorizonDxcc.h"
#include <wx/clipbrd.h>
#include <wx/wrapsizer.h>
#include <wx/menuitem.h>
#include <wx/numdlg.h>
#include <wx/notifmsg.h>
#include <wx/textdlg.h>
#include "../controls/MsgListPopup.h"
#include "../util/FrequencyOps.h"
#include "../util/GridSquare.h"

#if wxCHECK_VERSION(3,2,0)
#include <wx/uilocale.h>
#endif // wxCHECK_VERSION(3,2,0)

#if defined(WIN32)
#include <wx/headerctrl.h>
#endif // defined(WIN32)

#include "freedv_reporter.h"
#include "freedv_interface.h"
#include "HamDv.h"
#ifdef HORIZON_NBTV
#include "nbtv/VoiceImage.h"
#include <wx/dcbuffer.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#endif

extern FreeDVInterface freedvInterface;
extern wxConfigBase* pConfig;
extern std::atomic<int> g_analog;

#if wxUSE_WEBREQUEST
static const int HamDvRequestId = wxWindow::NewControlId();
#endif

static void StyleReporterToggle(wxToggleButton* button)
{
    const bool active = button->GetValue();
    button->SetBackgroundColour(active ? HorizonPalette::PttAmber : HorizonPalette::Well);
    button->SetForegroundColour(active ? HorizonPalette::Banner : HorizonPalette::Text);
    button->Refresh();
}

#define CALLSIGN_COL (0)
#define GRID_SQUARE_COL (1)
#define DISTANCE_COL (2)
#define HEADING_COL (3)
#define VERSION_COL (4)
#define FREQUENCY_COL (5)
#define TX_MODE_COL (6)
#define STATUS_COL (7)
#define USER_MESSAGE_COL (8)
#define LAST_TX_DATE_COL (9)
#define LAST_RX_CALLSIGN_COL (10)
#define SNR_COL (11)
#define LAST_UPDATE_DATE_COL (12)
#define DXCC_COL (LAST_UPDATE_DATE_COL + 1)
#define RIGHTMOST_COL (DXCC_COL + 1)

#define UNKNOWN_SNR_VAL (-99)

#define NUM_COLS RIGHTMOST_COL
#define RX_ONLY_STATUS "RX Only"
#define RX_COLORING_LONG_TIMEOUT_SEC (20)
#define RX_COLORING_SHORT_TIMEOUT_SEC (5)
#define MSG_COLORING_TIMEOUT_SEC (5)
#define STATUS_MESSAGE_MRU_MAX_SIZE (15)
#define MESSAGE_COLUMN_ID (6)

using namespace std::placeholders;

namespace
{
#ifdef HORIZON_NBTV
constexpr struct { hnbtv_picture_quality quality; int width; int height; } NbtvPhotoProfiles[] = {
    {HNBTV_HIGH, HNBTV_HQ_WIDTH, HNBTV_HQ_HEIGHT},
    {HNBTV_FAST, HNBTV_WIDTH, HNBTV_HEIGHT},
    {HNBTV_MAX_DETAIL, HNBTV_MAX_WIDTH, HNBTV_MAX_HEIGHT}
};

struct NbtvReceivedPhoto
{
    wxImage image;
    wxString callsign;
    wxString details;
    wxString filename;
};

NbtvReceivedPhoto DescribeNbtvPhoto(const hnbtv_image& photo, uint64_t frequency)
{
    const auto now = wxDateTime::UNow().ToUTC();
    NbtvReceivedPhoto result;
    result.image = wxImage(photo.width, photo.height);
    std::copy_n(photo.rgb, photo.width * photo.height * 3, result.image.GetData());
    result.callsign = wxString::FromAscii(photo.callsign).Upper();
    auto safeCall = result.callsign;
    for (size_t index = 0; index < safeCall.length(); ++index)
    {
        const auto letter = safeCall[index];
        if (!((letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9')))
            safeCall[index] = '-';
    }
    result.filename = "NBeeTV-" + (safeCall.empty() ? wxString("RX") : safeCall);
    result.details = "NBeeTV";
    if (frequency)
    {
        static constexpr const char* hfBand[] = {
            "", "160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m"
        };
        const auto filter = GetFilterForFrequency(frequency);
        wxString band;
        if (filter >= BAND_160M && filter <= BAND_10M) band = hfBand[filter];
        else if (frequency >= 50000000 && frequency <= 54000000) band = "6m";
        else if (frequency >= 70000000 && frequency <= 71000000) band = "4m";
        else if (frequency >= 144000000 && frequency <= 148000000) band = "2m";
        else if (frequency >= 420000000 && frequency <= 450000000) band = "70cm";
        if (!band.empty())
        {
            result.details += "  |  " + band;
            result.filename += "-" + band;
        }
        result.details += wxString::Format("  |  %llu.%06llu MHz", frequency / 1000000, frequency % 1000000);
        result.filename += wxString::Format("-%lluHz", frequency);
    }
    result.details += "  |  " + now.Format("%Y-%m-%d %H:%M:%S") + " UTC";
    result.filename += "-" + now.Format("%Y%m%d-%H%M%S-%l") + "Z";
    return result;
}

wxImage PrepareNbtvPhoto(const wxImage& source, int index)
{
    if (!source.IsOk() || index < 0 || static_cast<size_t>(index) >= std::size(NbtvPhotoProfiles)) return {};
    const auto& profile = NbtvPhotoProfiles[index];
    const double scale = std::min(double(profile.width) / source.GetWidth(), double(profile.height) / source.GetHeight());
    const int width = std::max(1, int(source.GetWidth() * scale));
    const int height = std::max(1, int(source.GetHeight() * scale));
    return source.Scale(width, height, wxIMAGE_QUALITY_HIGH).Size(wxSize(profile.width, profile.height),
        wxPoint((profile.width - width) / 2, (profile.height - height) / 2), 10, 20, 28);
}

std::pair<wxImage, double> DecodeNbtvPreview(const wxImage& source, int index)
{
    auto input = PrepareNbtvPhoto(source, index);
    if (!input.IsOk()) return {};
    const auto directory = VoiceImage::modelDirectory();
    std::unique_ptr<hnbtv_tx, decltype(&hnbtv_tx_destroy)> tx(
        hnbtv_tx_create_for_picture(directory.c_str(), NbtvPhotoProfiles[index].quality), hnbtv_tx_destroy);
    std::unique_ptr<hnbtv_rx, decltype(&hnbtv_rx_destroy)> rx(hnbtv_rx_create(directory.c_str(), 1), hnbtv_rx_destroy);
    if (!tx || !rx) return {};
    std::vector<float> signal(hnbtv_picture_capacity(tx.get()));
    const int samples = hnbtv_encode_picture(tx.get(), input.GetData(), "N0CALL", signal.data(), signal.size());
    if (samples <= 0) return {};
    auto result = std::make_unique<hnbtv_image>();
    auto latest = std::make_unique<hnbtv_image>();
    bool received = false;
    for (int offset = 0; offset < samples; offset += HNBTV_BLOCK)
    {
        hnbtv_decode_signal(rx.get(), signal.data() + offset, std::min(static_cast<int>(HNBTV_BLOCK), samples - offset));
        while (hnbtv_read_picture(rx.get(), result.get()))
        {
            std::swap(result, latest);
            received = true;
        }
    }
    hnbtv_end_picture_rx(rx.get());
    while (hnbtv_read_picture(rx.get(), result.get()))
    {
        std::swap(result, latest);
        received = true;
    }
    if (!received) return {};
    wxImage image(latest->width, latest->height);
    std::copy_n(latest->rgb, latest->width * latest->height * 3, image.GetData());
    return {std::move(image), double(samples) / static_cast<int>(HNBTV_RATE)};
}

class ReporterPhoto final : public wxPanel
{
public:
    ReporterPhoto(wxWindow* parent, const wxString& placeholder)
        : wxPanel(parent), placeholder_(placeholder)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &ReporterPhoto::paint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& event) { Refresh(); event.Skip(); });
    }
    void setImage(const wxImage& image)
    {
        image_ = image;
        preview_ = wxBitmap();
        Refresh();
    }
    const wxImage& image() const { return image_; }
private:
    void paint(wxPaintEvent&)
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(wxColour("#101B2C")));
        dc.Clear();
        const auto box = GetClientSize();
        if (box.x < 2 || box.y < 2) return;
        if (!image_.IsOk())
        {
            dc.SetTextForeground(wxColour("#B1C7DD"));
            dc.SetFont(GetFont());
            const auto extent = dc.GetTextExtent(placeholder_);
            dc.DrawText(placeholder_, (box.x - extent.x) / 2, (box.y - extent.y) / 2);
            return;
        }
        const double scale = std::min(double(box.x) / image_.GetWidth(), double(box.y) / image_.GetHeight());
        const int width = std::max(1, int(image_.GetWidth() * scale));
        const int height = std::max(1, int(image_.GetHeight() * scale));
        if (!preview_.IsOk() || preview_.GetWidth() != width || preview_.GetHeight() != height)
            preview_ = wxBitmap(image_.Scale(width, height, wxIMAGE_QUALITY_HIGH));
        dc.DrawBitmap(preview_, (box.x - width) / 2, (box.y - height) / 2);
    }
    wxString placeholder_;
    wxImage image_;
    wxBitmap preview_;
};
#endif

bool sameDisplayedFrequency(uint64_t left, uint64_t right)
{
    // Reporter frequencies have four decimal places in MHz.
    const auto to100Hz = [](uint64_t value) { return value / 100 + (value % 100 >= 50); };
    return left != 0 && right != 0 && to100Hz(left) == to100Hz(right);
}

wxString FavoriteConfigKey(wxString call)
{
    call.MakeUpper();
    call.Replace("%", "%25");
    call.Replace("/", "%2F");
    call.Replace(".", "%2E");
    call.Replace("\\", "%5C");
    return "/Horizon/ReporterFavorites/" + call + "/";
}

bool showInCompactReporter(int column)
{
    return column == CALLSIGN_COL || column == DXCC_COL || column == FREQUENCY_COL ||
        column == TX_MODE_COL || column == STATUS_COL;
}

wxColour toneRow(const wxColour& background, const wxColour& marker, int strength = 12)
{
    auto blend = [strength](int base, int accent) { return (base * (100 - strength) + accent * strength) / 100; };
    return wxColour(blend(background.Red(), marker.Red()),
        blend(background.Green(), marker.Green()), blend(background.Blue(), marker.Blue()));
}

wxString ReporterColumnName(unsigned column)
{
    auto& settings = wxGetApp().appConfiguration.reportingConfiguration;
    switch (column)
    {
        case CALLSIGN_COL: return _("Callsign");
        case GRID_SQUARE_COL: return _("Locator");
        case DISTANCE_COL: return _("Distance") + (settings.useMetricDistances.get() ? " (km)" : " (mi)");
        case HEADING_COL: return _("Heading");
        case VERSION_COL: return _("Version");
        case FREQUENCY_COL: return _("Frequency") + (settings.reportingFrequencyAsKhz.get() ? " (kHz)" : " (MHz)");
        case TX_MODE_COL: return _("Mode");
        case STATUS_COL: return _("Status");
        case USER_MESSAGE_COL: return _("Message");
        case LAST_TX_DATE_COL: return _("Last TX");
        case LAST_RX_CALLSIGN_COL: return _("Last RX Callsign");
        case SNR_COL: return _("SNR") + " (dB)";
        case LAST_UPDATE_DATE_COL: return _("Last Update");
        case DXCC_COL: return _("DXCC flag");
        default: return {};
    }
}

wxBitmapBundle ReporterColumnIcon(unsigned column, bool filtered = false)
{
    const auto name = wxString::Format("%u", column) + (filtered ? "-filter" : "");
    return HorizonDxcc::Bitmap(name, "headers");
}

wxString ReporterSortGlyph(unsigned column)
{
    // The native Windows header replaces its bitmap with the sort arrow.
    // Retain a symbol alongside that arrow using the header's text slot.
    static const wxChar glyphs[] = wxS("\u2301\u2316\u2194\u2197\u25a3\u223f\u2637\u25cf\u25a4\u25f7\u21e9\u2581\u21bb\u2691");
    return column < std::size(glyphs) - 1 ? wxString(glyphs[column]) : wxString();
}

class DxccFlagRenderer final : public wxDataViewCustomRenderer
{
public:
    DxccFlagRenderer() : wxDataViewCustomRenderer("string", wxDATAVIEW_CELL_INERT, wxALIGN_CENTER) {}
    bool SetValue(const wxVariant& value) override { call_ = value.GetString(); return true; }
    bool GetValue(wxVariant& value) const override { value = call_; return true; }
    wxSize GetSize() const override { return {22, 14}; }
    bool Render(wxRect cell, wxDC* dc, int state) override
    {
        const auto* entity = HorizonDxcc::Lookup(call_);
        if (!entity) return true;
        const auto flag = HorizonDxcc::Flag(*entity, GetOwner()->GetOwner());
        if (flag.IsOk())
            dc->DrawBitmap(flag, cell.x + (cell.width - flag.GetLogicalWidth()) / 2,
                cell.y + (cell.height - flag.GetLogicalHeight()) / 2, true);
        else RenderText(entity->number, 0, cell, dc, state);
        return true;
    }
private:
    wxString call_;
};

class HorizonReporterRenderer final : public wxDataViewCustomRenderer
{
public:
    explicit HorizonReporterRenderer(bool activity)
        : wxDataViewCustomRenderer("string", wxDATAVIEW_CELL_INERT, wxALIGN_CENTER), activity_(activity)
    {
    }

    bool SetValue(const wxVariant& value) override
    {
        value_ = value.GetString();
        if (!activity_ && !value_.empty() && pConfig->ReadBool(FavoriteConfigKey(value_) + "Enabled", false))
            value_.Prepend(wxS("\u2605 "));
        return true;
    }

    bool GetValue(wxVariant& value) const override
    {
        value = value_;
        return true;
    }

    wxSize GetSize() const override
    {
        return GetTextExtent(value_) + wxSize(16, 4);
    }

    bool Render(wxRect cell, wxDC* dc, int state) override
    {
        using namespace HorizonPalette;
        const bool selected = (state & wxDATAVIEW_CELL_SELECTED) != 0;
        const bool transmitting = activity_ && value_ == "TX";
        const bool onDial = GetAttr().GetBackgroundColour() == PttAmber;
        if ((!activity_ && selected) || transmitting)
        {
            const auto textColour = transmitting ? (onDial ? PttAmber : LiveTx) : Selected;
            const auto fill = transmitting ? TxInk : SelectionInk;
            const auto text = transmitting ? value_ : wxControl::Ellipsize(value_, *dc,
                wxELLIPSIZE_END, std::max(1, cell.width - 10), wxELLIPSIZE_FLAGS_NONE);
            const wxSize textSize = dc->GetTextExtent(text);
            const int h = std::min(cell.height - 2, textSize.y + 4);
            if (h <= 0 || cell.width <= 0) return true;
            const int y = cell.y + (cell.height - h) / 2;
            const int textX = cell.x + std::max(0, (cell.width - textSize.x) / 2);
            const int markerX = std::max(cell.x, textX - 9);
            const int badgeX = std::max(cell.x, textX - 5);
            wxDCPenChanger pen(*dc, !activity_ && selected ? wxPen(Selected, 1) : *wxTRANSPARENT_PEN);
            wxDCBrushChanger brush(*dc, wxBrush(textColour));
            if (textX - cell.x >= 7)
                dc->DrawRectangle(markerX, y, 2, h);
            dc->SetBrush(wxBrush(fill));
            dc->DrawRoundedRectangle(badgeX, y,
                std::min(cell.GetRight() - badgeX + 1, textSize.x + 10), h, 4);
            wxDCTextColourChanger colour(*dc, textColour);
            dc->DrawText(text, textX, cell.y + (cell.height - textSize.y) / 2);
        }
        else
        {
            RenderText(value_, 0, cell, dc, onDial ? (state & ~wxDATAVIEW_CELL_SELECTED) : state);
        }
        return true;
    }

private:
    bool activity_;
    wxString value_;
};
}

// Whether the list is sorted by the given model column.
static bool isSortingColumn_(const wxDataViewColumn* sortingColumn, unsigned int modelCol)
{
    return sortingColumn != nullptr && sortingColumn->GetModelColumn() == modelCol;
}

void FreeDVReporterDialog::createColumn_(int col, bool visible)
{
    wxDataViewColumn* colObj = nullptr;
    int minWidth = 0;
    wxString colName = "";
    bool ellipsize = false;

    switch (col)
    {
        case CALLSIGN_COL:
            colName = _("Callsign");
            minWidth = 94;
            break;
        case GRID_SQUARE_COL:
            colName = _("Locator");
            minWidth = 65;
            break;
        case DISTANCE_COL:
            colName = _("km");
            minWidth = 60;
            break;
        case HEADING_COL:
            // TRANSLATORS: Abbreviation of "Heading".
            colName = _("Hdg");
            minWidth = 60;
            break;
        case VERSION_COL:
            colName = _("Version");
            minWidth = 70;
            break;
        case FREQUENCY_COL:
            colName = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz ? wxT("kHz") : wxT("MHz");
            minWidth = 94;
            break;
        case TX_MODE_COL:
            colName = _("Mode");
            minWidth = 84;
            break;
        case STATUS_COL:
            colName = _("Status");
            minWidth = 78;
            break;
        case USER_MESSAGE_COL:
            // Note: there's Windows specific logic here, so we create the column
            // here rather than farther down.
#if defined(WIN32)
            // Use ReportMessageRenderer only on Windows so that we can render emojis in color.
            colObj = new wxDataViewColumn(_("Msg"), new ReportMessageRenderer(), col, wxCOL_WIDTH_DEFAULT, wxALIGN_CENTER, wxDATAVIEW_COL_RESIZABLE | wxDATAVIEW_COL_SORTABLE | wxDATAVIEW_COL_REORDERABLE);
            m_listSpots->AppendColumn(colObj);
#else
            colObj = m_listSpots->AppendTextColumn(_("Msg"), col, wxDATAVIEW_CELL_INERT, wxCOL_WIDTH_DEFAULT, wxALIGN_CENTER, wxDATAVIEW_COL_RESIZABLE | wxDATAVIEW_COL_SORTABLE | wxDATAVIEW_COL_REORDERABLE);
#endif // defined(WIN32)
            colObj->SetWidth(wxGetApp().appConfiguration.reportingUserMsgColWidth);
            minWidth = 130;
            ellipsize = true;
            break;
        case LAST_TX_DATE_COL:
            colName = _("Last TX");
            // Same minWidth as Last Update -- both show the same date/time
            // format, but Last TX is frequently still empty for every row
            // when the dialog first opens (many spotted stations haven't
            // transmitted yet this session), so autosizing against its own
            // content alone leaves it too narrow until real data arrives.
            minWidth = 100;
            break;
        case LAST_RX_CALLSIGN_COL:
            colName = _("RX Call");
            minWidth = 65;
            break;
        case SNR_COL:
            colName = _("SNR");
            minWidth = 60;
            break;
        case DXCC_COL:
            colName = _("DXCC flag");
            minWidth = 36;
            colObj = new wxDataViewColumn(colName, new DxccFlagRenderer(), col, FromDIP(36), wxALIGN_CENTER,
                wxDATAVIEW_COL_RESIZABLE | wxDATAVIEW_COL_SORTABLE | wxDATAVIEW_COL_REORDERABLE);
            m_listSpots->AppendColumn(colObj);
            break;
        case LAST_UPDATE_DATE_COL:
            colName = _("Last Update");
            minWidth = 100;
            break;
        default:
            return;
    }

    if (col == CALLSIGN_COL || col == STATUS_COL)
    {
        colObj = new wxDataViewColumn(colName, new HorizonReporterRenderer(col == STATUS_COL), col,
            wxCOL_WIDTH_AUTOSIZE, wxALIGN_CENTER,
            wxDATAVIEW_COL_RESIZABLE | wxDATAVIEW_COL_SORTABLE | wxDATAVIEW_COL_REORDERABLE);
        m_listSpots->AppendColumn(colObj);
    }
    if (colObj == nullptr)
    {
        colObj = m_listSpots->AppendTextColumn(colName, col, wxDATAVIEW_CELL_INERT, wxCOL_WIDTH_AUTOSIZE, wxALIGN_CENTER, wxDATAVIEW_COL_RESIZABLE | wxDATAVIEW_COL_SORTABLE | wxDATAVIEW_COL_REORDERABLE);
    }
    const auto icon = ReporterColumnIcon(col);
    if (icon.IsOk())
    {
        colObj->SetTitle(wxEmptyString);
        colObj->SetBitmap(icon);
#if defined(WIN32)
        constexpr int compactWidths[] = {44, 38, 28, 26, 44, 46, 36, 38, 54, 32, 38, 27, 54, 26};
        static_assert(std::size(compactWidths) == NUM_COLS);
        minWidth = compactWidths[col];
        colObj->SetWidth(FromDIP(minWidth));
#endif
    }
    auto renderer = colObj->GetRenderer();
    renderer->SetAlignment(wxALIGN_CENTER);
    if (ellipsize || col == VERSION_COL)
    {
        renderer->EnableEllipsize(wxELLIPSIZE_END);
    }
    else
    {
        renderer->DisableEllipsize();
    }
    colObj->SetMinWidth(FromDIP(minWidth));
#if defined(WIN32)
    const auto& widths = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnWidths.get();
    if (static_cast<size_t>(col) < widths.size() && widths[col] > 0)
        colObj->SetWidth(std::max(colObj->GetMinWidth(), FromDIP(widths[col])));
#endif
    if (col == wxGetApp().appConfiguration.reporterWindowCurrentSort)
    {
        colObj->SetSortOrder(wxGetApp().appConfiguration.reporterWindowCurrentSortDirection);
    }

    if (!visible)
    {
        colObj->SetHidden(true);
    }
}

FreeDVReporterDialog::FreeDVReporterDialog(wxWindow* parent)
    : wxPanel(parent)
#if !wxCHECK_VERSION(3,3,2)
    , tipWindow_(nullptr)
#endif // !wxCHECK_VERSION(3,3,2)
    , UNKNOWN_STR("")
    , MS_REMOVAL_RGX("\\.[^+-]+")
    , TIMEZONE_RGX("([+-])([0-9]+):([0-9]+)$")
    , TZ_OFFSET_STR("-")
    , EMPTY_STR("")
    , TIME_FORMAT_STR("%x %X")
{
    WXWIDGETS_SET_LAYOUT_DIRECTION;
    
    Hide();
    SetLabel(_("Reporter"));

    auto* panelSizer = new wxBoxSizer(wxVERTICAL);
    auto* header = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
    auto* title = new wxStaticText(this, wxID_ANY, _("Reporter"));
    title->SetFont(title->GetFont().Bold());
    header->Add(title, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, 8);
    if (auto frame = dynamic_cast<TopFrame*>(wxGetTopLevelParent(this)))
    {
        if (auto menus = frame->CreateHeaderMenus(this, true))
            header->Add(menus, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(10));
    }
#if wxUSE_WEBREQUEST
    freeDvTraffic_ = new wxToggleButton(this, wxID_ANY, "FreeDV", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    noraTraffic_ = new wxToggleButton(this, wxID_ANY, "NORA", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    mondrianTraffic_ = new wxToggleButton(this, wxID_ANY, "Mondrian", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    freeDvTraffic_->SetName("reporter.freeDvTraffic");
    noraTraffic_->SetName("reporter.noraTraffic");
    mondrianTraffic_->SetName("reporter.mondrianTraffic");
    paceEscherTraffic_ = new wxToggleButton(this, wxID_ANY, "PACE / Escher", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    paceEscherTraffic_->SetName("reporter.paceEscherTraffic");
    paceEscherTraffic_->SetToolTip(_("Show PACE V1 and Escher traffic from HamDV."));
    freeDvTraffic_->SetToolTip(_("Show FreeDV Reporter traffic in the table."));
    noraTraffic_->SetToolTip(_("Show NORA V1 and NORA V2 traffic from HamDV."));
    mondrianTraffic_->SetToolTip(_("Show Mondrian traffic from HamDV."));
    freeDvTraffic_->SetValue(true);
    StyleReporterToggle(freeDvTraffic_);
    StyleReporterToggle(noraTraffic_);
    StyleReporterToggle(mondrianTraffic_);
    const auto refreshTraffic = [this](wxCommandEvent&) {
        setTrafficSources_(freeDvTraffic_->GetValue(), noraTraffic_->GetValue(), mondrianTraffic_->GetValue(),
            paceEscherTraffic_->GetValue());
    };
    freeDvTraffic_->Bind(wxEVT_TOGGLEBUTTON, refreshTraffic);
    noraTraffic_->Bind(wxEVT_TOGGLEBUTTON, refreshTraffic);
    mondrianTraffic_->Bind(wxEVT_TOGGLEBUTTON, refreshTraffic);
    paceEscherTraffic_->Bind(wxEVT_TOGGLEBUTTON, refreshTraffic);
    StyleReporterToggle(paceEscherTraffic_);
    header->Add(freeDvTraffic_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    header->Add(noraTraffic_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    header->Add(mondrianTraffic_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    header->Add(paceEscherTraffic_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
#endif
    auto* openHamDv = new wxButton(this, wxID_ANY, _("Open HamDV"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    openHamDv->SetName("reporter.openHamdV");
    openHamDv->SetToolTip(_("Open the HamDV website in your browser."));
    header->Add(openHamDv, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
#if defined(__WXMSW__) && defined(HORIZON_WEB_MAP)
    hamDvGlobeButton_ = new wxToggleButton(this, wxID_ANY, _("HamDV globe"),
        wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    hamDvGlobeButton_->SetName("reporter.hamDvGlobe");
    hamDvGlobeButton_->SetToolTip(_("Open Pieter N4IP's live HamDV globe."));
    header->Add(hamDvGlobeButton_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    hamDvGlobeButton_->Bind(wxEVT_TOGGLEBUTTON, [this](wxCommandEvent& event) {
        showHamDvGlobe_(event.IsChecked());
    });
#endif
    header->AddStretchSpacer();
    auto* showColumns = new wxButton(this, wxID_ANY, _("Columns"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    showColumns->SetName("reporter.btnColumns");
    auto* filter = new wxButton(this, wxID_ANY, _("Filter"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    auto modeLabel = [](const char* mode) {
#ifdef HORIZON_NBTV
        if (strcmp(mode, VoiceImage::Mode) == 0)
            return _("MODEM") + "  " + _("Voice + image") + wxS("  \u25BE");
#endif
        return _("MODEM") + "  " + wxString::FromAscii(NeuralModem::label(mode)) + wxS("  \u25BE");
    };
    auto* modem = new wxButton(this, wxID_ANY, modeLabel(FreeDVInterface::Modes[0]));
    modem->SetName("reporter.btnModem");
    modem->SetBackgroundColour(HorizonPalette::PttAmber);
    modem->SetForegroundColour(wxColour("#231A09"));
    auto modemFont = modem->GetFont();
    modemFont.MakeBold();
    modem->SetFont(modemFont);
    modem->SetMinSize(FromDIP(wxSize(132, -1)));
    modem->SetToolTip(_("Select a FreeDV mode. In receive, the modem restarts in the selected mode."));
    auto updateModemText = [this, modem, modeLabel]() {
        if (auto* frame = dynamic_cast<MainFrame*>(wxGetTopLevelParent(this)))
        {
            const auto label = modeLabel(frame->SelectedModemMode());
            if (modem->GetLabel() != label)
                modem->SetLabel(label);
        }
    };
    modem->Bind(wxEVT_UPDATE_UI, [updateModemText](wxUpdateUIEvent&) { updateModemText(); });
    modem->Bind(wxEVT_BUTTON, [this, modem, updateModemText](wxCommandEvent&) {
        auto* frame = dynamic_cast<MainFrame*>(wxGetTopLevelParent(this));
        if (!frame)
            return;

        wxMenu modes;
        const bool canChange = frame->CanChangeModemMode();
        if (!canChange)
        {
            modes.Append(wxID_ANY, _("Mode changes are available in receive"))->Enable(false);
            modes.AppendSeparator();
        }
        const auto selectedMode = wxString::FromAscii(frame->SelectedModemMode());
        wxMenuItem* selectedItem = nullptr;
        for (const auto* mode : FreeDVInterface::Modes)
        {
            const auto name = wxString::FromAscii(NeuralModem::label(mode));
            auto* item = modes.AppendRadioItem(wxID_ANY, name);
            item->Enable(canChange);
            if (wxString::FromAscii(mode) == selectedMode)
                selectedItem = item;
        }
#ifdef HORIZON_NBTV
        auto* imageMode = modes.AppendRadioItem(wxID_ANY, _("Voice + image (NBeeTV)"));
        imageMode->Enable(canChange && VoiceImage::available());
        if (selectedMode == VoiceImage::Mode) selectedItem = imageMode;
#endif
        if (selectedItem)
            selectedItem->Check();

        const int chosen = modem->GetPopupMenuSelectionFromUser(modes, wxPoint(0, modem->GetSize().y));
        if (chosen == wxID_NONE)
            return;

#ifdef HORIZON_NBTV
        if (chosen == imageMode->GetId())
        {
            frame->SelectModemMode(VoiceImage::Mode);
            updateModemText();
            return;
        }
#endif
        const auto name = modes.GetLabelText(chosen);
        for (const auto* mode : FreeDVInterface::Modes)
        {
            if (name == wxString::FromAscii(NeuralModem::label(mode)))
            {
                frame->SelectModemMode(mode);
                updateModemText();
                break;
            }
        }
    });
    auto* modeControls = new wxBoxSizer(wxHORIZONTAL);
    modeControls->Add(modem, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(4));
    auto* hamDvReport = new wxCheckBox(this, wxID_ANY, _("Report to HamDV"));
    hamDvReport->SetName("reporter.hamdvReporting");
    hamDvReport->SetToolTip(_("Publish your callsign, locator, frequency, TX status and received stations on the public HamDV map. Requires Enable Reporting."));
    modeControls->Add(hamDvReport, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(6));
    modeControls->Show(hamDvReport, false);
    header->Add(modeControls, 0, wxALIGN_CENTER_VERTICAL);

    auto* showMap = new wxToggleButton(this, wxID_ANY, _("Map"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    showMap->SetName("reporter.btnMap");
    showMap->SetToolTip(_("Show or hide the station map."));
    showMap->SetValue(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMapVisible);
    header->Add(showMap, 0, wxRIGHT, 4);
    header->Add(showColumns, 0, wxRIGHT, 4);
    header->Add(filter, 0);
    panelSizer->Add(header, 0, wxEXPAND | wxALL, 6);

    auto* sectionSizer = new wxFlexGridSizer(2, 1, 0, 0);
    sectionSizer->AddGrowableRow(0);
    sectionSizer->AddGrowableCol(0);

    // Main list box
    // =============================
    m_listSpots = new wxDataViewCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxDV_SINGLE);
    m_listSpots->SetRowHeight(FromDIP(HorizonPreferences::Enabled("Compact") ? 21 : 26));

    // Associate data model.
    spotsDataModel_ = new FreeDVReporterDataModel(this);
    m_listSpots->AssociateModel(spotsDataModel_.get());

    {
        // Validate and repair the persisted column ordering unconditionally
        // (not just when its length looks wrong) -- checking size() alone
        // isn't reliable, since a config value saved by a build with a
        // different NUM_COLS (e.g. master vs. v3.0-dev, which has one fewer
        // column) can happen to still have the right *length* for this
        // build's NUM_COLS while containing an out-of-range entry from the
        // old scheme and missing a valid index that entry crowded out --
        // size() == NUM_COLS looks fine, but the content is still wrong, so
        // that column can never be created and any lookup for it later
        // asserts/crashes.
        auto& order = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnOrder;
        std::set<int> presentIndices;
        auto iter = order->begin();
        while (iter != order->end())
        {
            // Strip anything out of range for this build's NUM_COLS, and any
            // duplicate of an index already kept.
            if (*iter < 0 || *iter >= RIGHTMOST_COL || !presentIndices.insert(*iter).second)
            {
                iter = order->erase(iter);
            }
            else
            {
                iter++;
            }
        }

        if ((int)order->size() != NUM_COLS)
        {
            log_info("Generating missing column ordering");
            for (auto index = 0; index < NUM_COLS; index++)
            {
                if (presentIndices.find(index) == presentIndices.end())
                {
                    if (index == DXCC_COL)
                    {
                        const auto call = std::find(order->begin(), order->end(), CALLSIGN_COL);
                        order->insert(call == order->end() ? call : std::next(call), index);
                    }
                    else order->push_back(index);
                }
            }
        }
    }

    auto& visibility = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnVisibility;
    while (visibility->size() < NUM_COLS)
        visibility->push_back(showInCompactReporter(static_cast<int>(visibility->size())));

    // Windows seems to have the model column ID equal to the actual column ID regardless of the 
    // actual ordering, so we just use wxHeaderCtrl to save/restore the column ordering.
#if defined(WIN32)
    for (auto col = 0; col < NUM_COLS; col++)
#else    
    for (auto& col : wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnOrder.get())
#endif // defined(WIN32)
    {
        if (col < NUM_COLS)
        {
            log_info("Creating col %d", col);
            auto visible = (bool)wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnVisibility->at(col);
            createColumn_(col, visible);
        }
    }
    m_listSpots->AppendTextColumn(wxT(" "), RIGHTMOST_COL, wxDATAVIEW_CELL_INERT, 1, wxALIGN_CENTER, wxDATAVIEW_COL_RESIZABLE);

    // Apply column filter indicators if filters were loaded from config
    // (called after all columns are created so getColumnForModelColId_ works)
    updateColumnFilterIndicators_();

#if defined(WIN32)
    auto headerCtrl = m_listSpots->GenericGetHeader();
    wxArrayInt wxColumnOrder;
    for (auto& col : wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnOrder.get())
    {
        if (col < NUM_COLS)
        {
            wxColumnOrder.Add(col);
        }
    }
    wxColumnOrder.Add(RIGHTMOST_COL); // All columns need to be in the list to actually take effect.
    headerCtrl->SetColumnsOrder(wxColumnOrder);
    headerCtrl->Bind(wxEVT_HEADER_END_RESIZE, [this](wxHeaderCtrlEvent& event) {
        const int index = event.GetColumn();
        if (index >= 0 && static_cast<unsigned>(index) < m_listSpots->GetColumnCount())
        {
            const auto* column = m_listSpots->GetColumn(index);
            const unsigned modelColumn = column->GetModelColumn();
            if (modelColumn < NUM_COLS && event.GetWidth() > 0)
            {
                auto& savedWidths = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnWidths;
                auto widths = savedWidths.get();
                widths.resize(NUM_COLS, 0);
                widths[modelColumn] = ToDIP(std::max(column->GetMinWidth(), event.GetWidth()));
                savedWidths = std::move(widths);
            }
        }
        event.Skip();
    });
    headerCtrl->Bind(wxEVT_MOTION, [this, headerCtrl](wxMouseEvent& event) {
        int x = event.GetX();
        wxString name;
        for (const int index : headerCtrl->GetColumnsOrder())
        {
            const auto* column = m_listSpots->GetColumn(index);
            if (!column || column->IsHidden()) continue;
            if (x < column->GetWidth())
            {
                name = ReporterColumnName(column->GetModelColumn());
                break;
            }
            x -= column->GetWidth();
        }
        if (headerCtrl->GetToolTipText() != name) headerCtrl->SetToolTip(name);
        event.Skip();
    });
#endif // defined(WIN32)
    

    sectionSizer->Add(m_listSpots, 0, static_cast<int>(wxALL) | static_cast<int>(wxEXPAND), 2);
    
    // Bottom buttons
    // =============================
    auto reportingSettingsSizer = new wxWrapSizer(wxHORIZONTAL);
    const auto toolbarGap = FromDIP(3);

    wxBoxSizer* leftButtonSizer = new wxBoxSizer(wxHORIZONTAL);


    m_buttonSendQSY = new wxButton(this, wxID_ANY, _("Request QSY"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_buttonSendQSY->SetToolTip(_("Asks selected user to switch to your frequency."));
    m_buttonSendQSY->Enable(false); // disable by default unless we get a valid selection
    leftButtonSizer->Add(m_buttonSendQSY, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, toolbarGap);

    reportingSettingsSizer->Add(leftButtonSizer, 0, static_cast<int>(wxALL) | static_cast<int>(wxEXPAND), 0);

    auto* bandFilterSizer = new wxBoxSizer(wxHORIZONTAL);

    m_trackFrequency = new wxCheckBox(this, wxID_ANY, _("Track:"), wxDefaultPosition, wxDefaultSize, wxCHK_2STATE);
    m_trackFrequency->SetToolTip(_("Filters FreeDV Reporter list based on radio's current frequency or band."));
    bandFilterSizer->Add(m_trackFrequency, 0, static_cast<int>(wxALL) | wxALIGN_LEFT | static_cast<int>(wxALIGN_CENTER_VERTICAL), toolbarGap);
    
    m_trackFreqBand = new wxRadioButton(this, wxID_ANY, _("band"), wxDefaultPosition, wxDefaultSize, wxRB_GROUP);
    bandFilterSizer->Add(m_trackFreqBand, 0, static_cast<int>(wxALL) | wxALIGN_LEFT | static_cast<int>(wxALIGN_CENTER_VERTICAL), toolbarGap);
    m_trackFreqBand->Enable(false);
    
    m_trackExactFreq = new wxRadioButton(this, wxID_ANY, _("freq."), wxDefaultPosition, wxDefaultSize, 0);
    bandFilterSizer->Add(m_trackExactFreq, 0, static_cast<int>(wxALL) | wxALIGN_LEFT | static_cast<int>(wxALIGN_CENTER_VERTICAL), toolbarGap);
    m_trackExactFreq->Enable(false);
    
    m_filterStatus = new wxStaticText(this, wxID_ANY, _("Idle Off"));
    bandFilterSizer->Add(m_filterStatus, 0, static_cast<int>(wxALL) | wxALIGN_LEFT | static_cast<int>(wxALIGN_CENTER_VERTICAL), toolbarGap);
    
    m_trackFrequency->SetValue(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFrequency);
    reportingSettingsSizer->Add(bandFilterSizer, 0, static_cast<int>(wxALL) | static_cast<int>(wxEXPAND), 0);
    

    wxBoxSizer* statusMessageSizer = new wxBoxSizer(wxHORIZONTAL);

    auto statusMessageLabel = new wxStaticText(this, wxID_ANY, _("Message:"), wxDefaultPosition, wxDefaultSize);
    statusMessageSizer->Add(statusMessageLabel, 0, static_cast<int>(wxALL) | wxALIGN_LEFT | static_cast<int>(wxALIGN_CENTER_VERTICAL), toolbarGap);

    m_statusMessage = new wxComboCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
    m_statusMessage->SetPopupControl(new MsgListPopup([this](int idx){ ShowMsgItemContextMenu(idx); }));
    statusMessageSizer->Add(m_statusMessage, 1, wxALL | wxALIGN_CENTER_VERTICAL, toolbarGap);

    m_buttonSend = new wxButton(this, wxID_ANY, _("Send"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_buttonSend->SetToolTip(_("Sends message to FreeDV Reporter. Right-click for additional options."));
    statusMessageSizer->Add(m_buttonSend, 0, static_cast<int>(wxALL) | static_cast<int>(wxALIGN_CENTER_VERTICAL), toolbarGap);

    m_buttonClear = new wxButton(this, wxID_ANY, _("Clear"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_buttonClear->SetToolTip(_("Clears message from FreeDV Reporter. Right-click for additional options."));
    statusMessageSizer->Add(m_buttonClear, 0, static_cast<int>(wxALL) | static_cast<int>(wxALIGN_CENTER_VERTICAL), toolbarGap);

    auto* reporterControlsSizer = new wxBoxSizer(wxVERTICAL);
    reporterControlsSizer->Add(statusMessageSizer, 0, wxEXPAND);
    reporterControlsSizer->Add(reportingSettingsSizer, 0, wxEXPAND);
    sectionSizer->Add(reporterControlsSizer, 0, wxALL | wxEXPAND, 2);
    
    showMenu_ = new wxMenu();
    auto* compact = showMenu_->Append(wxID_ANY, _("Compact columns"));
    showMenu_->Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        for (int col = 0; col < NUM_COLS; ++col)
            SetReporterColumnVisible(col, showInCompactReporter(col));
    }, compact->GetId());
    showMenu_->AppendSeparator();
    showColumns->Bind(wxEVT_BUTTON, [showColumns, this](wxCommandEvent&) {
        showColumns->PopupMenu(showMenu_, 0, showColumns->GetSize().GetHeight());
    });

    std::vector<std::pair<int, wxString> > menus {
        {CALLSIGN_COL, _("Callsign")},
        {DXCC_COL, _("DXCC flag")},
        {GRID_SQUARE_COL, _("Locator")},
        {DISTANCE_COL, _("Distance")},
        {VERSION_COL, _("Version")},
        {HEADING_COL, _("Heading")},
        {FREQUENCY_COL, _("Frequency")},
        {TX_MODE_COL, _("TX Mode")},
        {STATUS_COL, _("Status")},
        {USER_MESSAGE_COL, _("User Message")},
        {LAST_TX_DATE_COL, _("Last TX Date")},
        {LAST_RX_CALLSIGN_COL, _("Last RX Callsign")},
        {SNR_COL, _("SNR")},
        {LAST_UPDATE_DATE_COL, _("Last Update")},
    };

    for (auto& item : menus)
    {
        auto menuItem = showMenu_->Append(wxID_HIGHEST + 100 + item.first, item.second, wxEmptyString, wxITEM_CHECK);
        menuItem->Check(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnVisibility->at(item.first));
        showMenu_->Bind(wxEVT_MENU, &FreeDVReporterDialog::OnShowColumn, this, menuItem->GetId());
    }

    std::vector<int> idleLongerThanMinutes { 30, 60, 90, 120 };
    filterMenu_ = new wxMenu();
    idleLongerThanMenu_ = new wxMenu();
    filter->Bind(wxEVT_BUTTON, [filter, this](wxCommandEvent&) {
        filter->PopupMenu(filterMenu_, 0, filter->GetSize().GetHeight());
    });
    filterMenu_->Append(wxID_ANY, _("Idle more than (minutes)..."), idleLongerThanMenu_);

    auto menuItem = idleLongerThanMenu_->Append(wxID_ANY, _("Disabled"), wxEmptyString, wxITEM_CHECK);
    menuItem->Check(!wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnableMaxIdleFilter);
    bool foundChecked = menuItem->IsChecked();
    idleLongerThanMenu_->Bind(wxEVT_MENU, &FreeDVReporterDialog::OnIdleFilter, this, menuItem->GetId());

    for (auto& item : idleLongerThanMinutes)
    {
        auto menuItem = idleLongerThanMenu_->Append(wxID_HIGHEST + 200 + item, wxString::Format("%d", item), wxEmptyString, wxITEM_CHECK);
        menuItem->Check(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnableMaxIdleFilter && wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMaxIdleMinutes == item);
        foundChecked |= menuItem->IsChecked();
        this->Connect(wxID_HIGHEST + 200 + item, wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(FreeDVReporterDialog::OnIdleFilter));
    }

    menuItem = idleLongerThanMenu_->Append(wxID_HIGHEST + 200, _("Custom..."), wxEmptyString, wxITEM_CHECK);
    menuItem->Check(!foundChecked);
    idleLongerThanMenu_->Bind(wxEVT_MENU, &FreeDVReporterDialog::OnIdleFilter, this, menuItem->GetId());

    auto* filterChips = new wxPanel(this);
    auto* chipLayout = new wxWrapSizer(wxHORIZONTAL);
    filterChips->SetSizer(chipLayout);
    auto* bandChip = new wxButton(filterChips, wxID_ANY, wxEmptyString, wxDefaultPosition,
        wxDefaultSize, wxBU_EXACTFIT);
    bandChip->SetToolTip(_("Remove the band and tracking filter."));
    bandChip->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { SelectManualBand(BAND_ALL); });
    chipLayout->Add(bandChip, 0, wxRIGHT, FromDIP(4));
    auto* txChip = new wxToggleButton(filterChips, wxID_ANY, _("TX only"),
        wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    txChip->SetToolTip(_("Show transmitting stations only. Click again to clear."));
    txChip->SetBackgroundColour(HorizonPalette::Well);
    txChip->SetForegroundColour(HorizonPalette::Text);
    txChip->Bind(wxEVT_TOGGLEBUTTON, [this, txChip](wxCommandEvent& event) {
        const bool active = event.IsChecked();
        txChip->SetBackgroundColour(active ? HorizonPalette::PttAmber : HorizonPalette::Well);
        txChip->SetForegroundColour(active ? HorizonPalette::Banner : HorizonPalette::Text);
        txChip->Refresh();
        static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get())->SetTransmittingOnly(active);
    });
    chipLayout->Add(txChip, 0, wxRIGHT, FromDIP(4));
    const wxString bands[] = {
        _("All"), "160m", "80m", "60m", "40m", "30m", "20m",
        "17m", "15m", "12m", "10m", wxS("≥ 6m"), _("Other")
    };
    static_assert(std::size(bands) == BAND_OTHER + 1);
    for (int i = BAND_ALL; i <= BAND_OTHER; ++i)
    {
        auto* button = new wxToggleButton(filterChips, wxID_ANY, bands[i], wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        button->SetName(wxString::Format("reporter.band.%d", i));
        button->SetToolTip(i == BAND_ALL ? _("Show all bands in Reporter.") :
            wxString::Format(_("Filter Reporter to %s."), bands[i]));
        button->Bind(wxEVT_TOGGLEBUTTON, [this, i](wxCommandEvent&) { SelectManualBand(static_cast<FilterFrequency>(i)); });
        chipLayout->Add(button, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(2));
        bandButtons_.push_back(button);
    }
    setBandFilter(static_cast<FilterFrequency>(
        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilter.get()));

    const std::pair<int, wxString> chipColumns[] = {
        {CALLSIGN_COL, _("Call")}, {TX_MODE_COL, _("Mode")}, {STATUS_COL, _("Status")},
        {GRID_SQUARE_COL, _("Locator")}, {FREQUENCY_COL, _("Frequency")}, {USER_MESSAGE_COL, _("Message")},
        {DISTANCE_COL, _("Distance")}, {HEADING_COL, _("Heading")}, {SNR_COL, _("SNR")},
        {LAST_RX_CALLSIGN_COL, _("RX call")}, {VERSION_COL, _("Version")}
    };
    for (const auto& [column, title] : chipColumns)
    {
        auto* chip = new wxButton(filterChips, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        chip->Hide();
        chip->SetToolTip(_("Click to remove this filter."));
        chipLayout->Add(chip, 0, wxRIGHT, FromDIP(3));
        chip->Bind(wxEVT_BUTTON, [this, column](wxCommandEvent&) {
            static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get())->clearColumnFilter(column);
            updateColumnFilterIndicators_();
        });
        // Hidden controls may skip idle updates; use the visible header as the filter watcher.
        modem->Bind(wxEVT_UPDATE_UI, [this, chip, filterChips, column = column, title = title](wxUpdateUIEvent& event) {
            event.Skip();
            auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
            int comparison;
            wxString value;
            const bool active = model->getColumnFilter(column, comparison, value);
            if (active)
            {
                const auto label = title + " " + value.Left(12) + wxS("  \u00D7");
                if (chip->GetLabel() != label)
                    chip->SetLabel(label);
            }
            if (chip->Show(active))
            {
                filterChips->Layout();
                Layout();
            }
        });
    }
    panelSizer->Add(filterChips, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(4));
    auto* activity = new wxPanel(filterChips);
    activity->SetName("reporter.txActivity");
    activity->SetMinSize(FromDIP(wxSize(80, 21)));
    activity->SetBackgroundStyle(wxBG_STYLE_PAINT);
    callsignSearch_ = new wxTextCtrl(filterChips, wxID_ANY, {}, wxDefaultPosition,
        FromDIP(wxSize(120, -1)));
    callsignSearch_->SetName("reporter.callsignSearch");
    callsignSearch_->SetHint(_("Find callsign"));
    callsignSearch_->SetToolTip(_("Filter by callsign. Press Esc to restore the station list."));
    chipLayout->Add(callsignSearch_, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(4));
    callsignSearch_->Hide();
    callsignSearch_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
        callsignQuery_ = callsignSearch_->GetValue().Trim().Trim(false).Upper();
        static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get())->refreshAllRows();
    });
    callsignSearch_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& event) {
        if (event.GetKeyCode() != WXK_ESCAPE || !CloseCallsignSearch())
            event.Skip();
    });
    chipLayout->Add(activity, 1, wxEXPAND);
    auto activitySpots = std::make_shared<std::vector<ReporterMapStation>>();
    const auto position = [activity, activitySpots](uint64_t frequency) {
        const int width = activity->GetClientSize().x;
        if (activitySpots->size() < 2) return width / 2;
        const auto lo = activitySpots->front().frequency, hi = activitySpots->back().frequency;
        return hi == lo ? width / 2 : FromDIP(6, activity) +
            static_cast<int>(double(frequency - lo) / (hi - lo) * std::max(1, width - FromDIP(12, activity)));
    };
    activity->Bind(wxEVT_PAINT, [activity, activitySpots, position](wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(activity);
        dc.SetBackground(wxBrush(HorizonPalette::Card));
        dc.Clear();
        const auto size = activity->GetClientSize();
        const int y = size.y / 2;
        dc.SetPen(wxPen(HorizonPalette::Border));
        dc.DrawLine(5, y, size.x - 5, y);
        dc.SetPen(wxPen(HorizonPalette::LiveTx, 2));
        for (const auto& spot : *activitySpots)
        {
            const int x = position(spot.frequency);
            dc.DrawLine(x, y - 5, x, y + 5);
        }
    });
    activity->Bind(wxEVT_MOTION, [activity, activitySpots, position](wxMouseEvent& event) {
        wxString details;
        for (const auto& spot : *activitySpots)
            if (std::abs(event.GetX() - position(spot.frequency)) <= activity->FromDIP(7))
                details += wxString::Format("%s  %.4f MHz  %s\n", spot.call, spot.frequency / 1e6, spot.mode);
        details.Trim();
        if (details.empty()) details = _("Transmitting stations in the current filter.");
        if (activity->GetToolTipText() != details) activity->SetToolTip(details);
    });
    modem->Bind(wxEVT_UPDATE_UI, [this, bandChip, filterChips, activity, activitySpots,
        next = std::chrono::steady_clock::time_point{}](wxUpdateUIEvent& event) mutable {
        event.Skip();
        const auto now = std::chrono::steady_clock::now();
        if (now < next) return;
        next = now + std::chrono::seconds(1);
        auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
        const auto activeBand = model->getCurrentBandFilter();
        const auto band = bandButtons_[activeBand]->GetLabel();
        const auto label = band + wxS("  \u00D7");
        const bool bandActive = activeBand != BAND_ALL || m_trackFrequency->GetValue();
        if (bandActive && bandChip->GetLabel() != label) bandChip->SetLabel(label);
        if (bandChip->Show(bandActive))
        {
            filterChips->Layout();
            Layout();
        }
        auto spots = model->GetMapStations();
        std::erase_if(spots, [](const auto& spot) { return !spot.transmitting || !spot.frequency; });
        std::stable_sort(spots.begin(), spots.end(), [](const auto& x, const auto& y) { return x.frequency < y.frequency; });
        if (spots != *activitySpots)
        {
            *activitySpots = std::move(spots);
            activity->Refresh(false);
        }
    });
    panelSizer->Add(sectionSizer, 1, wxEXPAND);
    auto* textPanel = new wxPanel(this);
    auto* textLayout = new wxBoxSizer(wxVERTICAL);
    auto* textRow = new wxBoxSizer(wxHORIZONTAL);
    auto* radioText = new wxTextCtrl(textPanel, wxID_ANY, wxEmptyString, wxDefaultPosition,
        wxDefaultSize, wxTE_PROCESS_ENTER);
    radioText->SetName("reporter.radioText");
    radioText->SetHint(_("Text over radio"));
    radioText->SetMaxLength(RadioText::MaxLength);
    auto* count = new wxStaticText(textPanel, wxID_ANY, "0/32");
    auto* sendText = new wxButton(textPanel, wxID_ANY, _("Send text"));
    sendText->SetName("reporter.sendRadioText");
    sendText->SetToolTip(_("Send during this over, or hold for your next PTT transmission."));
    auto* textStatus = new wxStaticText(textPanel, wxID_ANY, wxEmptyString);
    textStatus->SetName("reporter.radioTextStatus");
    auto* incoming = new wxStaticText(textPanel, wxID_ANY, _("Received text will appear here"),
        wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    incoming->SetName("reporter.receivedRadioText");
    incoming->SetMinSize(FromDIP(wxSize(120, -1)));
    for (auto* control : {static_cast<wxWindow*>(radioText), static_cast<wxWindow*>(count),
                          static_cast<wxWindow*>(sendText), static_cast<wxWindow*>(textStatus)})
        textRow->Add(control, control == radioText ? 1 : 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    textLayout->Add(textRow, 0, wxEXPAND);
    textLayout->Add(incoming, 0, wxEXPAND | wxTOP, FromDIP(3));
    auto* historyButton = new wxButton(textPanel, wxID_ANY, _("Text history"), wxDefaultPosition,
        wxDefaultSize, wxBU_EXACTFIT);
    textRow->Add(historyButton, 0, wxALIGN_CENTER_VERTICAL);
    auto* quickText = new wxButton(textPanel, wxID_ANY, _("Quick text"), wxDefaultPosition,
        wxDefaultSize, wxBU_EXACTFIT);
    textRow->Add(quickText, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    quickText->Bind(wxEVT_BUTTON, [this, quickText, radioText](wxCommandEvent&) {
        wxMenu menu;
        for (int preset = 0; preset < 3; ++preset)
        {
            const wxString defaults[] = {"QRV FOR IMAGE", "PLEASE REPEAT", "THANKS 73"};
            const auto key = wxString::Format("/Horizon/RadioText/Preset%d", preset + 1);
            const auto message = pConfig->Read(key, defaults[preset]);
            auto* item = menu.Append(wxID_ANY, message);
            menu.Bind(wxEVT_MENU, [radioText, message](wxCommandEvent&) {
                radioText->SetValue(message);
                radioText->SetInsertionPointEnd();
                radioText->SetFocus();
            }, item->GetId());
            auto* edit = menu.Append(wxID_ANY, wxString::Format(_("Edit preset %d..."), preset + 1));
            menu.Bind(wxEVT_MENU, [this, key, message](wxCommandEvent&) {
                wxTextEntryDialog editor(this, _("Enter up to 32 printable ASCII characters."), _("Quick text"), message);
                if (editor.ShowModal() != wxID_OK) return;
                const auto contents = editor.GetValue().Trim(true).Trim(false);
                if (contents.empty() || contents.length() > RadioText::MaxLength ||
                    !std::all_of(contents.begin(), contents.end(), [](wxUniChar ch) { return ch >= 32 && ch <= 126; }))
                {
                    wxMessageBox(_("Use up to 32 characters without accents."), _("Quick text"), wxOK | wxICON_INFORMATION, this);
                    return;
                }
                pConfig->Write(key, contents);
                pConfig->Flush();
            }, edit->GetId());
        }
        quickText->PopupMenu(&menu);
    });
    auto history = std::make_shared<wxArrayString>();
    auto queuedText = std::make_shared<wxString>();
    historyButton->Bind(wxEVT_BUTTON, [this, history](wxCommandEvent&) {
        wxDialog dialog(this, wxID_ANY, _("Text history"), wxDefaultPosition,
            FromDIP(wxSize(520, 340)), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
        auto* layout = new wxBoxSizer(wxVERTICAL);
        wxString lines;
        for (const auto& line : *history) lines += line + "\n";
        auto* messages = new wxTextCtrl(&dialog, wxID_ANY, lines, wxDefaultPosition, wxDefaultSize,
            wxTE_MULTILINE | wxTE_READONLY);
        messages->SetInsertionPointEnd();
        layout->Add(messages, 1, wxEXPAND | wxALL, FromDIP(8));
        layout->Add(dialog.CreateStdDialogButtonSizer(wxOK), 0, wxEXPAND | wxALL, FromDIP(8));
        dialog.SetSizer(layout);
        dialog.CentreOnParent();
        dialog.ShowModal();
    });
    textPanel->SetSizer(textLayout);
    panelSizer->Add(textPanel, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(6));
    textPanel->Hide();
    radioText->Bind(wxEVT_TEXT, [radioText, count](wxCommandEvent&) {
        count->SetLabel(wxString::Format("%zu/%d", radioText->GetValue().length(), RadioText::MaxLength));
        count->GetParent()->Layout();
    });
    auto queueText = [this, radioText, queuedText](wxCommandEvent&) {
        auto* frame = wxGetApp().frame;
        if (!frame->CanQueueRadioText() || RadioText::modem.pending())
            return;
        auto message = radioText->GetValue();
        message.Trim().Trim(false);
        if (message.empty())
            return;
        const auto call = wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign.get().Upper().ToStdString();
        const auto utf8 = message.ToUTF8();
        if (!RadioText::modem.queue(call, std::string_view(utf8.data(), utf8.length())))
        {
            wxMessageBox(_("Use up to 32 characters without accents."), _("Send text"), wxOK | wxICON_INFORMATION, this);
            return;
        }
        *queuedText = message;
        radioText->Clear();
    };
    sendText->Bind(wxEVT_BUTTON, queueText);
    radioText->Bind(wxEVT_TEXT_ENTER, queueText);
    modem->Bind(wxEVT_UPDATE_UI, [this, textPanel, radioText, sendText, textStatus, incoming, history, historyButton, queuedText](wxUpdateUIEvent& event) {
        event.Skip();
        auto* frame = wxGetApp().frame;
        if (!frame) return;
        const auto* mode = frame->SelectedModemMode();
        const bool selected = strcmp(mode, "RADEV2") == 0
#ifdef HORIZON_NBTV
            || strcmp(mode, VoiceImage::Mode) == 0
#endif
            ;
        if (selected != textPanel->IsShown())
        {
            textPanel->Show(selected);
            Layout();
        }
        if (!selected)
            return;
        const bool canSend = frame->CanQueueRadioText() && !radioText->IsEmpty() && !RadioText::modem.pending();
        sendText->Enable(canSend);
        const auto tip = RadioText::modem.pending() ? _("A message is already queued.") :
            !frame->CanQueueRadioText() ? _("Start the modem in a transmit-capable configuration.") :
            _("Type up to 32 characters and press Enter or Send text.");
        if (radioText->GetToolTipText() != tip) radioText->SetToolTip(tip);
        historyButton->Enable(!history->empty());
        wxString status;
        const auto state = RadioText::modem.state();
        switch (state)
        {
            case RadioText::State::Idle: break;
            case RadioText::State::Queued: status = _("Waiting to transmit"); break;
            case RadioText::State::Sending: status = _("Sending text..."); break;
            case RadioText::State::Sent: status = _("Text sent"); break;
            case RadioText::State::Interrupted: status = _("Text interrupted"); break;
        }
        const auto stamp = wxDateTime::Now().ToUTC().Format("%Y-%m-%d %H:%M:%S") + " UTC  " + wxString::FromAscii(mode);
        if (!queuedText->empty() && (state == RadioText::State::Sent || state == RadioText::State::Interrupted))
        {
            history->Add(stamp + "  TX  " + status + "  " + *queuedText);
            if (history->size() > 100) history->RemoveAt(0);
            queuedText->clear();
            historyButton->Enable();
        }
        if (textStatus->GetLabel() != status)
        {
            textStatus->SetLabel(status);
            textPanel->Layout();
        }
        RadioText::Message message;
        while (RadioText::modem.take(message))
        {
            auto from = wxString::FromAscii(message.callsign.data());
            if (from.empty()) from = _("On air");
            const auto line = from + ": " + wxString::FromAscii(message.text.data());
            incoming->SetLabelText(line);
            history->Add(stamp + "  RX  " + line);
            if (history->size() > 100) history->RemoveAt(0);
            historyButton->Enable();
        }
    });
    auto mapPanel = new wxPanel(this);
    auto mapSection = new wxBoxSizer(wxVERTICAL);
    auto mapHeader = new wxWrapSizer(wxHORIZONTAL, wxREMOVE_LEADING_SPACES);
    auto hamDvHeader = new wxBoxSizer(wxHORIZONTAL);
    auto* hamDvLegend = new wxStaticText(this, wxID_ANY, "HamDV");
    auto* hamDvOwnCall = new wxStaticText(this, wxID_ANY, wxEmptyString);
    hamDvOwnCall->SetName("reporter.hamdvOwnCall");
    hamDvOwnCall->SetForegroundColour(HorizonPalette::PttAmber);
    hamDvOwnCall->SetToolTip(_("Your callsign for HamDV reporting."));
    hamDvHeader->Add(hamDvLegend, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(6));
    hamDvHeader->Add(hamDvOwnCall, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    reportingSettingsSizer->Add(hamDvHeader, 0, wxALIGN_CENTER_VERTICAL);
    auto options = new wxButton(mapPanel, wxID_ANY, _("Map Options"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    options->SetName("reporter.btnMapOptions");
    auto reset = new wxButton(mapPanel, wxID_ANY, _("World View"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    reset->SetName("reporter.btnMapReset");
    auto muf = new wxToggleButton(mapPanel, wxID_ANY, "MUF", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    muf->SetName("reporter.btnMuf");
    muf->SetToolTip(_("Show observed digital propagation zones for the tuned band. Right-click to show the opacity slider again."));
    StyleReporterToggle(muf);
    auto* psk = new wxToggleButton(mapPanel, wxID_ANY, "PSK", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    psk->SetName("reporter.btnPsk");
    psk->SetToolTip(_("Show FreeDV spots from PSK Reporter. Right-click to choose 15, 30 or 60 minutes."));
    StyleReporterToggle(psk);
    auto* stationsView = new wxToggleButton(mapPanel, wxID_ANY, _("Stations"),
        wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    auto* routeView = new wxToggleButton(mapPanel, wxID_ANY, _("Route + Region"),
        wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    stationsView->SetName("reporter.mapStations");
    routeView->SetName("reporter.mapRouteRegion");
    stationsView->SetToolTip(_("Turquoise: receiving. Orange: transmitting. Gold outline: selected station."));
    routeView->SetToolTip(_("The route uses your locator and the selected station's locator."));
    stationsView->SetValue(true);
    StyleReporterToggle(stationsView);
    StyleReporterToggle(routeView);
    mapHeader->Add(stationsView, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    mapHeader->Add(routeView, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
    mapHeader->Add(options, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    mapHeader->Add(reset, 0, wxALIGN_CENTER_VERTICAL);
    mapHeader->Add(muf, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    mapHeader->Add(psk, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
#if wxUSE_WEBREQUEST
    hamDvLayer_ = new wxToggleButton(mapPanel, wxID_ANY, "HamDV", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    hamDvLayer_->SetName("reporter.hamdvLayer");
    hamDvLayer_->SetToolTip(_("Show HamDV stations in violet. Pink-violet indicates TX."));
    hamDvOnly_ = new wxToggleButton(mapPanel, wxID_ANY, _("Only"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    hamDvOnly_->SetName("reporter.hamdvOnly");
    hamDvOnly_->SetToolTip(_("Show only HamDV stations on the map."));
    StyleReporterToggle(hamDvLayer_);
    StyleReporterToggle(hamDvOnly_);
    Bind(wxEVT_WEBREQUEST_STATE, &FreeDVReporterDialog::onHamDvResponse_, this, HamDvRequestId);
    mapHeader->Add(hamDvLayer_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    mapHeader->Add(hamDvOnly_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    mapHeader->Show(hamDvLayer_, false);
    mapHeader->Show(hamDvOnly_, false);
#endif
    auto* detachMap = new wxButton(mapPanel, wxID_ANY, _("Detach map"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    detachMap->SetName("reporter.detachMap");
    mapHeader->Add(detachMap, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    mapSection->Add(mapHeader, 0, wxEXPAND | wxBOTTOM, FromDIP(4));
    auto mapViews = new wxBoxSizer(wxHORIZONTAL);
    auto addMapHeading = [](wxPanel* pane, const wxString& title, ReporterMap* map, const wxString& buttonName) {
        auto row = new wxBoxSizer(wxHORIZONTAL);
        auto name = new wxStaticText(pane, wxID_ANY, title);
        name->SetFont(name->GetFont().Bold());
        row->Add(name, 1, wxALIGN_CENTER_VERTICAL);
        auto recenter = new wxButton(pane, wxID_ANY, _("Recenter"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        recenter->SetName(buttonName);
        recenter->Bind(wxEVT_BUTTON, [map](wxCommandEvent&) { map->ResetView(); });
        row->Add(recenter, 0, wxALIGN_CENTER_VERTICAL);
        pane->GetSizer()->Add(row, 0, wxEXPAND | wxBOTTOM, pane->FromDIP(4));
        return row;
    };
    auto routePane = new wxPanel(mapPanel);
    routePane->SetName("reporter.routePane");
    routePane->SetSizer(new wxBoxSizer(wxVERTICAL));
    reporterMap_ = new ReporterMap(routePane, [this](const ReporterMapStation& station) { SelectMapStation(station); });
    auto routeHeading = addMapHeading(routePane, _("Route map"), reporterMap_, "reporter.btnRouteRecenter");
    routePane->GetSizer()->Show(routeHeading, false);
    routePane->GetSizer()->Add(reporterMap_, 1, wxEXPAND);
    mapViews->Add(routePane, 1, wxEXPAND);

    auto regionPane = new wxPanel(mapPanel);
    regionPane->SetName("reporter.regionPane");
    regionPane->SetSizer(new wxBoxSizer(wxVERTICAL));
    regionMap_ = new ReporterMap(regionPane, [](const ReporterMapStation&) {}, ReporterMap::View::Region);
    regionMap_->SetMinSize(FromDIP(wxSize(-1, 115)));
    addMapHeading(regionPane, _("Station region"), regionMap_, "reporter.btnRegionRecenter");
    regionPane->GetSizer()->Add(regionMap_, 1, wxEXPAND);
    mapViews->Add(regionPane, 1, wxEXPAND | wxLEFT, FromDIP(8));
    mapViews->Show(regionPane, false);
    mapSection->Add(mapViews, 1, wxEXPAND);
    mapPanel->SetSizer(mapSection);
    const auto dockMapIndex = panelSizer->GetItemCount();
    panelSizer->Add(mapPanel, 1, wxEXPAND | wxALL, 6);
    auto opacity = std::make_shared<int>(std::clamp<int>(pConfig->ReadLong("/Horizon/MapMufOpacity", 60), 0, 100));
    const auto refreshMuf = [this, muf, mapPanel, opacity] {
        const auto frame = wxGetApp().frame;
        const auto radio = frame ? frame->ConfirmedRadioFrequency() : 0;
        auto& reporting = wxGetApp().appConfiguration.reportingConfiguration;
        const auto frequency = radio ? radio : reporting.reportingFrequency.get();
        const auto radioBand = ReporterMap::MufBandForFrequency(frequency);
        if ((mufRadioBand_ != BAND_ALL && radioBand != mufRadioBand_) || m_trackFrequency->GetValue())
            mufManualBand_ = BAND_ALL;
        mufRadioBand_ = radioBand;
        const auto band = mufManualBand_ == BAND_ALL ? radioBand : mufManualBand_;
        reporterMap_->SetMuf(muf->GetValue() && mapPanel->IsShownOnScreen(), *opacity,
            band == radioBand ? frequency : 0, band,
            reporting.reportingGridSquare.get());
    };
    auto* transparency = new wxPopupTransientWindow(muf, wxBORDER_SIMPLE);
    transparency->SetName("reporter.mufOpacityPopup");
    transparency->SetBackgroundColour(HorizonPalette::Banner);
    auto* opacityLayout = new wxBoxSizer(wxVERTICAL);
    auto* opacityTitle = new wxStaticText(transparency, wxID_ANY, _("MUF opacity"));
    opacityTitle->SetForegroundColour(HorizonPalette::PttAmber);
    opacityLayout->Add(opacityTitle, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(8));
    auto* slider = new wxSlider(transparency, wxID_ANY, *opacity, 0, 100,
        wxDefaultPosition, FromDIP(wxSize(174, -1)), wxSL_HORIZONTAL);
    slider->SetName("reporter.mufOpacity");
    opacityLayout->Add(slider, 0, wxEXPAND | wxALL, FromDIP(6));
    transparency->SetSizerAndFit(opacityLayout);
    slider->Bind(wxEVT_SLIDER, [opacity, opacityTitle, refreshMuf](wxCommandEvent& event) {
        *opacity = event.GetInt();
        opacityTitle->SetLabel(wxString::Format("%s   %d%%", _("MUF opacity"), *opacity));
        pConfig->Write("/Horizon/MapMufOpacity", long(*opacity));
        refreshMuf();
    });
    const auto configureMuf = [muf, transparency, slider, opacity, opacityTitle] {
        opacityTitle->SetLabel(wxString::Format("%s   %d%%", _("MUF opacity"), *opacity));
        slider->SetValue(*opacity);
        transparency->Position(muf->ClientToScreen(wxPoint(0, muf->GetClientSize().y)), wxSize(0, 0));
        transparency->Popup(slider);
    };
    muf->Bind(wxEVT_UPDATE_UI, [refreshMuf](wxUpdateUIEvent&) { refreshMuf(); });
    muf->Bind(wxEVT_TOGGLEBUTTON, [muf, transparency, refreshMuf, configureMuf](wxCommandEvent&) {
        StyleReporterToggle(muf);
        refreshMuf();
        if (muf->GetValue()) configureMuf();
        else transparency->Dismiss();
    });
    muf->Bind(wxEVT_CONTEXT_MENU, [configureMuf](wxContextMenuEvent&) { configureMuf(); });
    const int savedMinutes = pConfig->ReadLong("/Horizon/MapPskMinutes", 30);
    auto pskMinutes = std::make_shared<int>(savedMinutes == 15 || savedMinutes == 60 ? savedMinutes : 30);
    const auto refreshPsk = [this, psk, mapPanel, pskMinutes] {
        const auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
        const bool hamDvOnly = hamDvOnly_ && hamDvOnly_->GetValue();
        reporterMap_->SetPskSpots(!hamDvOnly && psk->GetValue() && mapPanel->IsShownOnScreen(), *pskMinutes,
            model->getCurrentBandFilter());
    };
    if (hamDvOnly_)
    {
        const auto refreshHamDv = [this, refreshPsk] {
            StyleReporterToggle(hamDvLayer_);
            StyleReporterToggle(hamDvOnly_);
            refreshPsk();
            RefreshMap();
        };
        hamDvOnly_->Bind(wxEVT_TOGGLEBUTTON, [this, refreshHamDv](wxCommandEvent&) {
            if (hamDvOnly_->GetValue())
                hamDvLayer_->SetValue(true);
            refreshHamDv();
        });
        hamDvLayer_->Bind(wxEVT_TOGGLEBUTTON, [this, refreshHamDv](wxCommandEvent&) {
            if (!hamDvLayer_->GetValue())
                hamDvOnly_->SetValue(false);
            refreshHamDv();
        });
    }
    const auto choosePskMinutes = [psk, pskMinutes, refreshPsk] {
        wxMenu menu;
        for (const int minutes : {15, 30, 60})
        {
            auto* item = menu.AppendRadioItem(wxID_ANY, wxString::Format(_("%d min"), minutes));
            item->Check(*pskMinutes == minutes);
            menu.Bind(wxEVT_MENU, [pskMinutes, refreshPsk, minutes](wxCommandEvent&) {
                *pskMinutes = minutes;
                pConfig->Write("/Horizon/MapPskMinutes", static_cast<long>(minutes));
                refreshPsk();
            }, item->GetId());
        }
        psk->PopupMenu(&menu, 0, psk->GetClientSize().y);
    };
    psk->Bind(wxEVT_UPDATE_UI, [refreshPsk](wxUpdateUIEvent&) { refreshPsk(); });
    psk->Bind(wxEVT_TOGGLEBUTTON, [psk, refreshPsk, choosePskMinutes](wxCommandEvent& event) {
        const bool active = event.IsChecked();
        StyleReporterToggle(psk);
        refreshPsk();
        if (active) choosePskMinutes();
    });
    psk->Bind(wxEVT_CONTEXT_MENU, [choosePskMinutes](wxContextMenuEvent&) { choosePskMinutes(); });
    auto showMapArea = [this, panelSizer, mapPanel, reset, refreshMuf](bool visible) {
        if (detachedMap_)
            detachedMap_->Show(visible);
        else
            panelSizer->Show(mapPanel, visible);
        reset->Show(visible && !routeAndRegion_);
        refreshMuf();
    };
    const auto dockMap = [this, panelSizer, mapPanel, dockMapIndex, detachMap, showMap, showMapArea] {
        auto* window = detachedMap_;
        window->GetSizer()->Detach(mapPanel);
        mapPanel->Reparent(this);
        panelSizer->Insert(dockMapIndex, mapPanel, 1, wxEXPAND | wxALL, 6);
        detachedMap_ = nullptr;
        detachMap->SetLabel(_("Detach map"));
        window->Destroy();
        showMapArea(showMap->GetValue() && showMap->IsEnabled());
        Layout();
        ApplyMapOptions();
        RefreshMap();
    };
    detachMap->Bind(wxEVT_BUTTON, [this, panelSizer, mapPanel, detachMap, dockMap](wxCommandEvent&) {
        if (detachedMap_)
        {
            dockMap();
            return;
        }
        auto* window = new wxFrame(this, wxID_ANY, _("Horizon station map"));
        detachedMap_ = window;
        window->Bind(wxEVT_CLOSE_WINDOW, [dockMap](wxCloseEvent&) { dockMap(); });
        panelSizer->Detach(mapPanel);
        mapPanel->Reparent(window);
        detachMap->SetLabel(_("Dock map"));
        auto* layout = new wxBoxSizer(wxVERTICAL);
        layout->Add(mapPanel, 1, wxEXPAND | wxALL, window->FromDIP(6));
        window->SetSizer(layout);
        const int current = wxDisplay::GetFromWindow(this);
        unsigned int target = current == wxNOT_FOUND ? 0 : static_cast<unsigned int>(current);
        for (unsigned int index = 0; index < wxDisplay::GetCount(); ++index)
        {
            if (static_cast<int>(index) == current) continue;
            target = index;
            break;
        }
        const auto area = wxDisplay(target).GetClientArea();
        const auto preferred = window->FromDIP(wxSize(1050, 730));
        const wxSize size(std::min(area.width, preferred.x), std::min(area.height, preferred.y));
        window->SetSize(area.x + (area.width - size.x) / 2, area.y + (area.height - size.y) / 2,
            size.x, size.y);
        window->SetMinClientSize(layout->GetMinSize());
        Layout();
        window->Show();
        ApplyMapOptions();
        RefreshMap();
    });
    showMapArea(showMap->GetValue());
    reportingSettingsSizer->Show(hamDvHeader, false);
    showMap->Bind(wxEVT_TOGGLEBUTTON, [this, showMapArea](wxCommandEvent& event) {
        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMapVisible = event.IsChecked();
        showMapArea(event.IsChecked());
        Layout();
        ApplyMapOptions();
        RefreshMap();
    });
    modem->Bind(wxEVT_UPDATE_UI, [this, reportingSettingsSizer, mapPanel, mapHeader, hamDvHeader, hamDvLegend, hamDvOwnCall,
        modeControls, hamDvReport, wasActive = false, lastTrafficMode = std::string{}](wxUpdateUIEvent& event) mutable {
        event.Skip();
        const auto* frame = wxGetApp().frame;
        const auto* mode = frame ? frame->SelectedModemMode() : "";
        const bool active = !HamDv::modeFilter(mode).empty();
#if wxUSE_WEBREQUEST
        if (frame && lastTrafficMode != mode)
        {
            lastTrafficMode = mode;
            // A combined view overrides automatic selection of a single filter.
            const int selected = freeDvTraffic_->GetValue() + noraTraffic_->GetValue() +
                mondrianTraffic_->GetValue() + paceEscherTraffic_->GetValue();
            if (selected < 2)
            {
                const auto source = HamDv::modeFilter(mode);
                setTrafficSources_(!active, source == "nora", source == "mondrian",
                    source == "pace" || source == "escher");
            }
        }
#endif
        if (hamDvLayer_ && wasActive != active)
        {
            if (!active) hamDvOnly_->SetValue(false);
            hamDvLayer_->SetValue(active);
            StyleReporterToggle(hamDvLayer_);
            StyleReporterToggle(hamDvOnly_);
            mapHeader->Show(hamDvLayer_, active);
            mapHeader->Show(hamDvOnly_, active);
            if (detachedMap_) detachedMap_->Layout();
            else Layout();
            mapPanel->Layout();
        }
        wasActive = active;
        auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
        if (!active)
            model->setLocalStation({}, {}, {}, 0, false, false);
        bool changed = reportingSettingsSizer->IsShown(hamDvHeader) != active;
        if (changed)
        {
            reportingSettingsSizer->Show(hamDvHeader, active);
            modeControls->Show(hamDvReport, active);
        }
        if (active)
        {
            if (hamDvReport->GetValue() != frame->HamDvReportingEnabled())
                hamDvReport->SetValue(frame->HamDvReportingEnabled());
            const auto label = wxString("HamDV  |  ") + wxString::FromAscii(NeuralModem::label(mode));
            auto& config = wxGetApp().appConfiguration.reportingConfiguration;
            const auto ownCall = config.reportingCallsign->Upper();
            const auto dial = frame->ConfirmedRadioFrequency();
            model->setLocalStation(ownCall, config.reportingGridSquare.get(),
                wxString::FromAscii(NeuralModem::label(mode)), dial ? dial : config.reportingFrequency.get(),
                frame->IsModemRunning(), frame->IsRadioTransmitting());
            if (hamDvLegend->GetLabel() != label || hamDvOwnCall->GetLabel() != ownCall)
            {
                hamDvLegend->SetLabel(label);
                hamDvOwnCall->SetLabel(ownCall);
                changed = true;
            }
        }
        if (changed)
        {
            reportingSettingsSizer->Layout();
            Layout();
        }
    });
    hamDvReport->Bind(wxEVT_CHECKBOX, [](wxCommandEvent& event) {
        if (auto* frame = wxGetApp().frame) frame->SetHamDvReporting(event.IsChecked());
    });
    openHamDv->Bind(wxEVT_BUTTON, [](wxCommandEvent&) {
        const auto* frame = wxGetApp().frame;
        std::string url = HamDv::Origin;
        if (frame && NeuralModem::isMode(frame->SelectedModemMode()))
        {
            const auto dial = frame->ConfirmedRadioFrequency();
            const auto hz = dial ? dial : wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get();
            url = HamDv::mapUrl(hz, frame->SelectedModemMode());
        }
        wxLaunchDefaultBrowser(wxString::FromUTF8(url));
    });
    const auto setMapView = [this, mapPanel, stationsView, routeView, reset, mapViews, routePane, routeHeading, regionPane](bool route) {
        stationsView->SetValue(!route);
        routeView->SetValue(route);
        StyleReporterToggle(stationsView);
        StyleReporterToggle(routeView);
        if (route == routeAndRegion_) return;
        routeAndRegion_ = route;
        routePane->GetSizer()->Show(routeHeading, routeAndRegion_);
        mapViews->Show(regionPane, routeAndRegion_);
        reset->Show(!routeAndRegion_);
        reporterMap_->SetMinSize(FromDIP(wxSize(-1, routeAndRegion_ ? 115 : 145)));
        if (detachedMap_) detachedMap_->Layout();
        else Layout();
        mapPanel->Layout();
        reporterMap_->SetViewMode(routeAndRegion_ ? ReporterMap::View::Route : ReporterMap::View::Stations);
        regionMap_->ResetView();
        ApplyMapOptions();
        RefreshMap();
    };
    stationsView->Bind(wxEVT_TOGGLEBUTTON, [setMapView](wxCommandEvent&) { setMapView(false); });
    routeView->Bind(wxEVT_TOGGLEBUTTON, [setMapView](wxCommandEvent&) { setMapView(true); });
    openRegion_ = [setMapView, showMap]() {
        if (!showMap->IsEnabled()) return;
        if (!showMap->GetValue())
        {
            showMap->SetValue(true);
            wxCommandEvent visibility(wxEVT_TOGGLEBUTTON, showMap->GetId());
            visibility.SetInt(1);
            showMap->GetEventHandler()->ProcessEvent(visibility);
        }
        setMapView(true);
    };
    reset->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { reporterMap_->ResetView(); });
    options->Bind(wxEVT_BUTTON, [this, options, configureMuf](wxCommandEvent&) {
        auto& config = wxGetApp().appConfiguration.reportingConfiguration;
        wxMenu menu;
        auto add = [this, &menu](const wxString& label, ConfigurationDataElement<bool>& value) {
            auto item = menu.AppendCheckItem(wxID_ANY, label);
            item->Check(value.get());
            menu.Bind(wxEVT_MENU, [this, &value](wxCommandEvent& event) {
                value = event.IsChecked();
                ApplyMapOptions();
            }, item->GetId());
        };
        add(_("Geographic grid"), config.freedvReporterMapGrid);
        add(_("Country borders"), config.freedvReporterMapBorders);
        add(_("Callsign labels"), config.freedvReporterMapLabels);
        add(_("Transmitting stations only"), config.freedvReporterMapTxOnly);
        add(_("Light offline map"), config.freedvReporterMapLight);
        add(_("Detailed map (OpenFreeMap)"), routeAndRegion_ ?
            config.freedvReporterPathMapsDetailed : config.freedvReporterMapDetailed);
        const auto opacityItem = menu.Append(wxID_ANY, _("MUF opacity"));
        menu.Bind(wxEVT_MENU, [configureMuf](wxCommandEvent&) { configureMuf(); }, opacityItem->GetId());
        options->PopupMenu(&menu);
    });
#ifdef HORIZON_NBTV
    auto* photos = new wxPanel(this);
    photos->SetName("reporter.voiceImagePanel");
    auto* columns = new wxGridSizer(1, 2, 0, FromDIP(8));
    auto* rxBox = new RadioSection(photos, _("Received photo"));
    auto* txBox = new RadioSection(photos, _("Photo to send"));
    auto* rxPhoto = new ReporterPhoto(rxBox, _("Waiting for a photo"));
    rxPhoto->SetName("reporter.receivedPhoto");
    auto* txPhoto = new ReporterPhoto(txBox, _("Choose a JPG or PNG"));
    txPhoto->SetName("reporter.outgoingPhoto");
    txPhoto->SetToolTip(_("Selected photo. Use Preview to see its encoded resolution."));
    rxBox->Content()->Add(rxPhoto, 1, wxEXPAND | wxBOTTOM, FromDIP(5));
    txBox->Content()->Add(txPhoto, 1, wxEXPAND | wxBOTTOM, FromDIP(5));

    auto* autoSave = new wxCheckBox(rxBox, wxID_ANY, _("Auto-save RX"));
    autoSave->SetForegroundColour(HorizonPalette::Text);
    constexpr auto autoSaveKey = "/Horizon/NBeeTV/AutoSave";
    constexpr auto photoFolderKey = "/Horizon/NBeeTV/PhotoFolder";
    autoSave->SetValue(pConfig->ReadBool(autoSaveKey, false));
    auto* photoFolder = new wxButton(rxBox, wxID_ANY, _("Folder..."), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    const auto chooseFolder = [this, photoFolder]() {
        wxDirDialog directory(this, _("Folder for received NBeeTV photos"),
            pConfig->Read(photoFolderKey, wxEmptyString), wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
        if (directory.ShowModal() != wxID_OK) return false;
        pConfig->Write(photoFolderKey, directory.GetPath());
        pConfig->Flush();
        photoFolder->SetToolTip(directory.GetPath());
        return true;
    };
    photoFolder->SetToolTip(pConfig->Read(photoFolderKey, wxEmptyString));
    photoFolder->Bind(wxEVT_BUTTON, [chooseFolder](wxCommandEvent&) { chooseFolder(); });
    autoSave->Bind(wxEVT_CHECKBOX, [autoSave, chooseFolder](wxCommandEvent&) {
        if (autoSave->GetValue() && pConfig->Read(photoFolderKey, wxEmptyString).empty() && !chooseFolder())
            autoSave->SetValue(false);
        pConfig->Write(autoSaveKey, autoSave->GetValue());
        pConfig->Flush();
    });
    auto* archiveStatus = new wxStaticText(rxBox, wxID_ANY, wxEmptyString, wxDefaultPosition,
        wxDefaultSize, wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
    archiveStatus->SetMinSize(FromDIP(wxSize(80, 16)));

    auto* save = new wxButton(rxBox, wxID_ANY, _("Save photo"));
    save->SetName("reporter.savePhoto");
    save->Disable();
    auto* receivedControls = new wxBoxSizer(wxHORIZONTAL);
    receivedControls->Add(save, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(6));
    auto* previousPhoto = new wxButton(rxBox, wxID_ANY, "<", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    auto* nextPhoto = new wxButton(rxBox, wxID_ANY, ">", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    previousPhoto->SetToolTip(_("Previous received photo"));
    nextPhoto->SetToolTip(_("Next received photo"));
    for (auto* button : {previousPhoto, nextPhoto})
    {
        button->Disable();
        receivedControls->Add(button, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(4));
    }
    auto* sender = new wxStaticText(rxBox, wxID_ANY, " ", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
    sender->SetForegroundColour(HorizonPalette::Selected);
    sender->SetFont(sender->GetFont().Bold());
    receivedControls->Add(sender, 1, wxALIGN_CENTER_VERTICAL);
    auto* archiveControls = new wxBoxSizer(wxHORIZONTAL);
    archiveControls->Add(autoSave, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(4));
    archiveControls->Add(photoFolder, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(4));
    archiveControls->Add(archiveStatus, 1, wxALIGN_CENTER_VERTICAL);


    auto* choose = new wxButton(txBox, wxID_ANY, _("Choose photo"));
    choose->SetName("reporter.choosePhoto");
    auto* send = new wxButton(txBox, wxID_ANY, _("Send photo"));
    send->SetName("reporter.sendPhoto");
    send->Disable();
    send->SetToolTip(_("During a QSO, add the photo to this transmission. In RX, send a photo-only transmission."));
    auto* stopTx = new wxButton(txBox, wxID_ANY, _("Stop TX"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    stopTx->SetName("reporter.stopNbtvTx");
    stopTx->SetMinSize(FromDIP(wxSize(80, -1)));
    stopTx->SetToolTip(_("Stop transmitting and return to RX. Keeps the selected photo."));
    stopTx->Disable();
    auto* clearPhoto = new wxButton(txBox, wxID_ANY, _("Clear photo"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    clearPhoto->SetName("reporter.clearPhoto");
    clearPhoto->SetToolTip(_("Remove the photo from the selected preset."));
    clearPhoto->Disable();
    auto* quality = new wxChoice(txBox, wxID_ANY);
    quality->SetName("reporter.photoQuality");
    quality->Append(_("High quality (192 x 144)"));
    quality->Append(_("Fast (96 x 72)"));
    quality->Append(_("Max detail (288 x 216)"));
    quality->SetSelection(2);
    quality->SetToolTip(_("Time on air: about 18 seconds in Max detail, 5 in High quality and 2 in Fast."));
    auto* presets = new wxBoxSizer(wxHORIZONTAL);
    auto activePreset = std::make_shared<int>(
        std::clamp(static_cast<int>(pConfig->ReadLong("/Horizon/NBeeTV/TxPreset", 0)), 0, 4));
    std::array<wxButton*, 5> presetButtons{};
    const auto presetKey = [](int index) {
        return wxString::Format("/Horizon/NBeeTV/TxPhoto%d", index + 1);
    };
    for (size_t index = 0; index < presetButtons.size(); ++index)
    {
        presetButtons[index] = new wxButton(txBox, wxID_ANY, wxString::Format("P%zu", index + 1),
            wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        presets->Add(presetButtons[index], 1, wxEXPAND | wxRIGHT, FromDIP(3));
    }
    const auto showPreset = [txPhoto, activePreset, presetButtons, presetKey](int index) {
        *activePreset = index;
        pConfig->Write("/Horizon/NBeeTV/TxPreset", static_cast<long>(index));
        pConfig->Flush();
        wxImage photo;
        const auto path = pConfig->Read(presetKey(index), wxEmptyString);
        if (!path.empty() && wxFileExists(path)) photo.LoadFile(path);
        txPhoto->setImage(photo);
        for (size_t item = 0; item < presetButtons.size(); ++item)
        {
            auto* button = presetButtons[item];
            const auto entry = pConfig->Read(presetKey(static_cast<int>(item)), wxEmptyString);
            const bool current = static_cast<int>(item) == index;
            button->SetLabel(wxString::Format(current ? "[P%zu]" : "P%zu", item + 1));
            button->SetBackgroundColour(current ? HorizonPalette::PttAmber : HorizonPalette::Well);
            button->SetForegroundColour(current ? HorizonPalette::Banner : HorizonPalette::Waiting);
            button->SetToolTip(entry.empty() ? _("Empty photo preset. Select it, then choose a photo.") : entry);
            button->Refresh();
        }
    };
    for (size_t index = 0; index < presetButtons.size(); ++index)
    {
        presetButtons[index]->Bind(wxEVT_BUTTON, [showPreset, index](wxCommandEvent&) {
            if (!VoiceImage::busy())
            {
                VoiceImage::clear();
                showPreset(static_cast<int>(index));
            }
        });
    }

    auto* controls = new wxWrapSizer(wxHORIZONTAL);
    for (auto* button : {send, stopTx, choose, clearPhoto})
        controls->Add(button, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(4));
    controls->Add(quality, 0, wxALIGN_CENTER_VERTICAL);

    const int rowHeight = std::max(receivedControls->GetMinSize().y, controls->GetMinSize().y);
    receivedControls->SetMinSize(-1, rowHeight);
    controls->SetMinSize(-1, rowHeight);
    auto addProgress = [this](RadioSection* section, wxBoxSizer* actions, const wxString& initial,
        const char* labelName, const char* meterName) {
        auto* line = new wxStaticText(section, wxID_ANY, initial, wxDefaultPosition, wxDefaultSize,
            wxST_ELLIPSIZE_END | wxST_NO_AUTORESIZE);
        line->SetMinSize(FromDIP(wxSize(80, 17)));
        line->SetName(labelName);
        line->SetForegroundColour(HorizonPalette::Muted);
        section->Content()->Add(line, 0, wxEXPAND);
        auto* meter = new wxGauge(section, wxID_ANY, 100, wxDefaultPosition, FromDIP(wxSize(-1, 6)));
        meter->SetName(meterName);
        meter->SetForegroundColour(HorizonPalette::Selected);
        section->Content()->Add(meter, 0, wxEXPAND | wxBOTTOM, FromDIP(6));
        section->Content()->Add(actions, 0, wxEXPAND);
        return std::pair{line, meter};
    };
    auto [receivedProgress, receivedMeter] = addProgress(rxBox, receivedControls,
        _("Waiting for a photo"), "reporter.photoReceptionProgress", "reporter.photoReceptionMeter");
    auto photoHistory = std::make_shared<std::deque<NbtvReceivedPhoto>>();
    auto currentPhoto = std::make_shared<size_t>(0);
    const auto showReceivedPhoto = [photoHistory, currentPhoto, previousPhoto, nextPhoto, rxPhoto,
        sender, receivedProgress, receivedMeter, save](size_t index) {
        *currentPhoto = index;
        const auto& photo = (*photoHistory)[index];
        rxPhoto->setImage(photo.image);
        sender->SetLabel(photo.callsign);
        receivedProgress->SetLabel(photo.details);
        receivedProgress->SetToolTip(photo.details);
        receivedMeter->SetValue(100);
        save->Enable();
        previousPhoto->Enable(index > 0);
        nextPhoto->Enable(index + 1 < photoHistory->size());
    };
    previousPhoto->Bind(wxEVT_BUTTON, [currentPhoto, showReceivedPhoto](wxCommandEvent&) {
        if (*currentPhoto > 0) showReceivedPhoto(*currentPhoto - 1);
    });
    nextPhoto->Bind(wxEVT_BUTTON, [currentPhoto, photoHistory, showReceivedPhoto](wxCommandEvent&) {
        if (*currentPhoto + 1 < photoHistory->size()) showReceivedPhoto(*currentPhoto + 1);
    });
    auto [progress, sendingMeter] = addProgress(txBox, controls,
        _("Choose a photo"), "reporter.photoTransmissionProgress", "reporter.photoTransmissionMeter");
    auto* preview = new wxButton(txBox, wxID_ANY, _("Preview"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    preview->SetToolTip(_("Decode a local copy of the photo at the selected radio quality."));
    preview->Disable();
    rxBox->Content()->Add(archiveControls, 0, wxEXPAND | wxTOP, FromDIP(3));
    txBox->Content()->Add(presets, 0, wxEXPAND | wxTOP, FromDIP(3));
    controls->Insert(4, preview, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, FromDIP(4));
    preview->Bind(wxEVT_BUTTON, [this, txPhoto, quality](wxCommandEvent&) {
        std::pair<wxImage, double> result;
        {
            wxBusyCursor wait;
            result = DecodeNbtvPreview(txPhoto->image(), quality->GetSelection());
        }
        if (!result.first.IsOk())
        {
            wxMessageBox(_("The encoded photo could not be previewed."), _("NBeeTV preview"), wxOK | wxICON_INFORMATION, this);
            return;
        }
        wxDialog dialog(this, wxID_ANY, _("NBeeTV encoded preview"));
        auto* layout = new wxBoxSizer(wxVERTICAL);
        auto details = wxString::Format(_("%d x %d pixels  |  %.1f seconds of photo signal"),
            result.first.GetWidth(), result.first.GetHeight(), result.second);
        layout->Add(new wxStaticText(&dialog, wxID_ANY, details), 0, wxALIGN_CENTER_HORIZONTAL | wxALL, FromDIP(8));
        auto image = result.first.Scale(result.first.GetWidth() * 2,
            result.first.GetHeight() * 2, wxIMAGE_QUALITY_HIGH);
        layout->Add(new wxStaticBitmap(&dialog, wxID_ANY, wxBitmap(image)), 0, wxALIGN_CENTER_HORIZONTAL | wxALL, FromDIP(8));
        layout->Add(dialog.CreateStdDialogButtonSizer(wxOK), 0, wxEXPAND | wxALL, FromDIP(8));
        dialog.SetSizerAndFit(layout);
        dialog.CentreOnParent();
        dialog.ShowModal();
    });
    columns->Add(rxBox, 0, wxEXPAND);
    columns->Add(txBox, 0, wxEXPAND);
    photos->SetSizer(columns);
    panelSizer->Add(photos, 1, wxEXPAND | wxALL, 6);
    panelSizer->Show(photos, false);

    choose->Bind(wxEVT_BUTTON, [this, activePreset, presetKey, showPreset](wxCommandEvent&) {
        wxFileDialog files(this, _("Choose a photo to send"), "", "",
            _("Images") + "|*.jpg;*.jpeg;*.png", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (files.ShowModal() != wxID_OK) return;
        wxImage source;
        if (!source.LoadFile(files.GetPath()) || !source.IsOk())
        {
            wxMessageBox(_("The selected picture could not be opened."), _("Voice + image"), wxOK | wxICON_ERROR, this);
            return;
        }
        VoiceImage::clear();
        pConfig->Write(presetKey(*activePreset), files.GetPath());
        showPreset(*activePreset);
    });
    send->Bind(wxEVT_BUTTON, [this, txPhoto, quality](wxCommandEvent&) {
        auto* frame = dynamic_cast<MainFrame*>(wxGetTopLevelParent(this));
        const auto& source = txPhoto->image();
        if (!frame || !frame->CanSendVoiceImage() || !source.IsOk() || VoiceImage::busy()) return;
        const auto call = wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign.get().Upper().ToStdString();
        if (call.empty())
        {
            wxMessageBox(_("Set your callsign in Settings before sending a photo."), _("Voice + image"), wxOK | wxICON_INFORMATION, this);
            return;
        }
        const auto picture = PrepareNbtvPhoto(source, quality->GetSelection());
        const int duration = picture.IsOk() ? VoiceImage::arm(picture.GetData(), call.c_str(), NbtvPhotoProfiles[quality->GetSelection()].quality) : 0;
        if (!duration)
        {
            wxMessageBox(_("The selected picture could not be encoded."), _("Voice + image"), wxOK | wxICON_ERROR, this);
            return;
        }
        if (!frame->BeginVoiceImageTransmit(duration))
        {
            VoiceImage::clear();
            wxMessageBox(_("The photo transmission could not be started."), _("Voice + image"), wxOK | wxICON_ERROR, this);
        }
    });
    save->Bind(wxEVT_BUTTON, [this, rxPhoto, sender, photoHistory, currentPhoto](wxCommandEvent&) {
        const wxImage image = rxPhoto->image();
        if (!image.IsOk()) return;
        auto call = sender->GetLabel();
        call.Replace("/", "-");
        auto name = call.Trim().IsEmpty() ? wxString("NBeeTV") : "NBeeTV-" + call;
        if (!photoHistory->empty()) name = (*photoHistory)[*currentPhoto].filename;
        wxFileDialog destination(this, _("Save received photo"), "", name + ".png",
            _("PNG image") + "|*.png", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (destination.ShowModal() == wxID_OK && !image.SaveFile(destination.GetPath(), wxBITMAP_TYPE_PNG))
            wxMessageBox(_("The received photo could not be saved."), _("Voice + image"), wxOK | wxICON_ERROR, this);
    });
    stopTx->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (auto* frame = dynamic_cast<MainFrame*>(wxGetTopLevelParent(this)))
            frame->StopNbtvTransmission();
    });
    clearPhoto->Bind(wxEVT_BUTTON, [this, activePreset, presetKey, showPreset](wxCommandEvent&) {
        const auto* frame = dynamic_cast<MainFrame*>(wxGetTopLevelParent(this));
        if (!frame || frame->IsNbtvTransmissionActive() || VoiceImage::busy()) return;
        VoiceImage::clear();
        pConfig->DeleteEntry(presetKey(*activePreset));
        showPreset(*activePreset);
    });

    modem->Bind(wxEVT_UPDATE_UI, [this, panelSizer, showMapArea, showMap, photos, sender, receivedProgress, rxPhoto,
        txPhoto, choose, send, stopTx, clearPhoto, quality, progress, receivedMeter, sendingMeter, preview, activePreset, showPreset, presetButtons, autoSave, archiveStatus,
        photoHistory, showReceivedPhoto, previous = std::shared_ptr<const hnbtv_image>{}, imageMode = false](wxUpdateUIEvent& event) mutable {
        event.Skip();
        auto* frame = dynamic_cast<MainFrame*>(wxGetTopLevelParent(this));
        const bool selected = frame && strcmp(frame->SelectedModemMode(), VoiceImage::Mode) == 0;
        if (selected != imageMode)
        {
            imageMode = selected;
            panelSizer->Show(photos, selected);
            showMapArea(!selected && showMap->GetValue());
            showMap->Enable(!selected);
            if (selected) showPreset(*activePreset);
            Layout();
        }
        for (const auto& complete : VoiceImage::takeCompletedPictures())
        {
            if (photoHistory->size() == 32) photoHistory->pop_front();
            photoHistory->push_back(DescribeNbtvPhoto(*complete, frame ? frame->ConfirmedRadioFrequency() : 0));
            showReceivedPhoto(photoHistory->size() - 1);
            previous = complete;
            if (!autoSave->GetValue()) continue;
            const auto directory = pConfig->Read(photoFolderKey, wxEmptyString);
            const auto& photo = photoHistory->back();
            bool written = false;
            wxString savedPath;
            if (!directory.empty() && wxDirExists(directory))
            {
                for (int suffix = 0; suffix < 100; ++suffix)
                {
                    const auto name = suffix ? photo.filename + wxString::Format("-%d", suffix) : photo.filename;
                    savedPath = wxFileName(directory, name + ".png").GetFullPath();
                    if (wxFileExists(savedPath)) continue;
                    wxFile png;
                    if (!png.Create(savedPath, false)) break;
                    wxFileOutputStream out(png);
                    written = photo.image.SaveFile(out, wxBITMAP_TYPE_PNG) && out.IsOk() && png.Flush();
                    png.Close();
                    if (!written) wxRemoveFile(savedPath);
                    break;
                }
            }
            archiveStatus->SetLabel(written ? _("Saved") : _("Auto-save failed"));
            archiveStatus->SetToolTip(written ? savedPath : directory);
        }
        if (!selected) return;
        const bool busy = VoiceImage::busy();
        const bool hasPhoto = txPhoto->image().IsOk();
        const bool canSend = frame->CanSendVoiceImage();
        const bool transmitting = frame->IsNbtvTransmissionActive();
        const bool stopping = frame->IsStoppingNbtvTransmission();
        choose->Enable(!busy);
        for (auto* button : presetButtons) button->Enable(!busy);
        quality->Enable(!busy);
        const auto stopLabel = stopping ? _("Stopping...") : _("Stop TX");
        if (stopTx->GetLabel() != stopLabel)
        {
            stopTx->SetLabel(stopLabel);
            stopTx->GetParent()->Layout();
        }
        stopTx->Enable(transmitting && !stopping);
        clearPhoto->Enable(hasPhoto && !transmitting && !busy);
        send->Enable(hasPhoto && canSend && !busy);
        preview->Enable(hasPhoto && !busy);
        txPhoto->SetToolTip(!hasPhoto ? _("Choose a photo before sending.") :
            busy ? _("A photo is already being transmitted.") :
            !canSend ? _("Start the modem in a transmit-capable configuration.") :
            _("Use Preview to see the photo at radio quality."));
        const int percent = hasPhoto ? VoiceImage::transmitPercent() : 0;
        const auto status = stopping ? _("Stopping...") :
            busy ? wxString::Format(_("Sending photo  %d%%"), percent) :
            percent == 100 ? _("Photo sent") :
            percent > 0 ? _("Photo interrupted") :
            hasPhoto && !canSend ? _("Start the modem to send") :
            hasPhoto ? wxString::Format(_("Ready to send  |  about %d s"),
                std::array{5, 2, 18}[quality->GetSelection()]) : _("Choose a photo");
        const int meterPercent = stopping || (!busy && percent < 100) ? 0 : percent;
        if (sendingMeter->GetValue() != meterPercent)
            sendingMeter->SetValue(meterPercent);
        if (status != progress->GetLabel())
        {
            progress->SetLabel(status);
            progress->GetParent()->Layout();
        }
        auto picture = VoiceImage::picture();
        if (picture && picture != previous && photoHistory->empty())
        {
            wxImage image(picture->width, picture->height);
            std::copy_n(picture->rgb, picture->width * picture->height * 3, image.GetData());
            rxPhoto->setImage(image);
            sender->SetLabel(wxString::FromAscii(picture->callsign));
            auto info = wxString::Format(_("%d x %d"), picture->width, picture->height);
            if (picture->groups_total > 1)
                info += wxString::Format(_("  |  %d/%d groups"), picture->groups_received, picture->groups_total);
            receivedProgress->SetLabel(info);
            const int groups = std::max(1, static_cast<int>(picture->groups_total));
            receivedMeter->SetValue(groups == 1 ? 100 :
                std::clamp(100 * static_cast<int>(picture->groups_received) / groups, 0, 100));
            receivedProgress->GetParent()->Layout();
            previous = std::move(picture);
        }
    });
#endif
    ApplyMapOptions();
    SetSizer(panelSizer);
#if wxCHECK_VERSION(3,1,0)
    SetMinSize(FromDIP(wxSize(390, 230)));
#else
    SetMinSize(wxSize(390, 230));
#endif

    // Set up timers. Highlight clear timer has a slightly longer interval
    // to reduce CPU usage.
    m_highlightClearTimer = new wxTimer(this);
    m_highlightClearTimer->Start(250);
    m_resortTimer = new wxTimer(this);
    m_resortTimer->Start(100);
    m_deleteTimer = new wxTimer(this);
    m_deleteTimer->Start(1000);
    
    // Create Set popup menu
    setPopupMenu_ = new wxMenu();
    assert(setPopupMenu_ != nullptr);
    
    setSaveMenuItem_ = setPopupMenu_->Append(wxID_ANY, _("Send and save message"));
    setPopupMenu_->Connect(
        setSaveMenuItem_->GetId(), wxEVT_COMMAND_MENU_SELECTED,
        wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextSendAndSaveMessage),
        NULL,
        this);

    saveMenuItem_ = setPopupMenu_->Append(wxID_ANY, _("Only save message"));
    setPopupMenu_->Connect(
        saveMenuItem_->GetId(), wxEVT_COMMAND_MENU_SELECTED,
        wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextSaveMessage),
        NULL,
        this);

    // Create Clear popup menu
    clearPopupMenu_ = new wxMenu();
    assert(clearPopupMenu_ != nullptr);

    auto clearSelectedMenuItem = clearPopupMenu_->Append(wxID_ANY, _("Remove selected from list"));
    clearPopupMenu_->Connect(
        clearSelectedMenuItem->GetId(), wxEVT_COMMAND_MENU_SELECTED,
        wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextClearSelected),
        NULL,
        this
    );

    auto clearAllMenuItem = clearPopupMenu_->Append(wxID_ANY, _("Clear all messages from list"));
    clearPopupMenu_->Connect(
        clearAllMenuItem->GetId(), wxEVT_COMMAND_MENU_SELECTED,
        wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextClearAll),
        NULL,
        this
    );
        
    // Create context menu for individual saved message items
    msgItemPopupMenu_ = new wxMenu();
    assert(msgItemPopupMenu_ != nullptr);
    contextMenuSelectedIndex_ = wxNOT_FOUND;

    auto editMsgMenuItem = msgItemPopupMenu_->Append(wxID_ANY, _("Edit message"));
    msgItemPopupMenu_->Connect(
        editMsgMenuItem->GetId(), wxEVT_COMMAND_MENU_SELECTED,
        wxCommandEventHandler(FreeDVReporterDialog::OnStatusMessageContextMenuEdit),
        NULL,
        this);

    auto deleteMsgMenuItem = msgItemPopupMenu_->Append(wxID_ANY, _("Delete message"));
    msgItemPopupMenu_->Connect(
        deleteMsgMenuItem->GetId(), wxEVT_COMMAND_MENU_SELECTED,
        wxCommandEventHandler(FreeDVReporterDialog::OnStatusMessageContextMenuDelete),
        NULL,
        this);

    msgItemPopupMenu_->AppendSeparator();

    addMsgMenuItem_ = msgItemPopupMenu_->Append(wxID_ANY, _("Add new message"));
    msgItemPopupMenu_->Connect(
        addMsgMenuItem_->GetId(), wxEVT_COMMAND_MENU_SELECTED,
        wxCommandEventHandler(FreeDVReporterDialog::OnStatusMessageContextMenuAdd),
        NULL,
        this);

    // Create popup menu for spots list
    spotsPopupMenu_ = new wxMenu();
    assert(spotsPopupMenu_ != nullptr);

    auto copyUserMessageMenuItem = spotsPopupMenu_->Append(wxID_ANY, _("Copy message"));
    spotsPopupMenu_->Connect(
        copyUserMessageMenuItem->GetId(), wxEVT_COMMAND_MENU_SELECTED, 
        wxCommandEventHandler(FreeDVReporterDialog::OnCopyUserMessage),
        NULL,
        this);
        
    // Create popup menu for callsign lookups
    callsignPopupMenu_ = new wxMenu();
    assert(callsignPopupMenu_ != nullptr);
    
    auto qrzMenuItem = callsignPopupMenu_->Append(wxID_ANY, _("Lookup via QRZ"));
    callsignPopupMenu_->Connect(
        qrzMenuItem->GetId(), wxEVT_COMMAND_MENU_SELECTED, 
        wxCommandEventHandler(FreeDVReporterDialog::OnQRZLookup),
        NULL,
        this);
        
    auto hamQthMenuItem = callsignPopupMenu_->Append(wxID_ANY, _("Lookup via HamQTH"));
    callsignPopupMenu_->Connect(
        hamQthMenuItem->GetId(), wxEVT_COMMAND_MENU_SELECTED, 
        wxCommandEventHandler(FreeDVReporterDialog::OnHamQTHLookup),
        NULL,
        this);
        
    auto hamCallMenuItem = callsignPopupMenu_->Append(wxID_ANY, _("Lookup via HamCall"));
    callsignPopupMenu_->Connect(
        hamCallMenuItem->GetId(), wxEVT_COMMAND_MENU_SELECTED, 
        wxCommandEventHandler(FreeDVReporterDialog::OnHamCallLookup),
        NULL,
        this);
    
    // Hook in events
    this->Connect(wxEVT_TIMER, wxTimerEventHandler(FreeDVReporterDialog::OnTimer), NULL, this);
    this->Connect(wxEVT_INIT_DIALOG, wxInitDialogEventHandler(FreeDVReporterDialog::OnInitDialog));
    this->Connect(wxEVT_SIZE, wxSizeEventHandler(FreeDVReporterDialog::OnSize));
    this->Connect(wxEVT_SHOW, wxShowEventHandler(FreeDVReporterDialog::OnShow));
    this->Connect(wxEVT_SYS_COLOUR_CHANGED, wxSysColourChangedEventHandler(FreeDVReporterDialog::OnSystemColorChanged));
    this->Connect(wxEVT_LEFT_DOWN, wxMouseEventHandler(FreeDVReporterDialog::DeselectItem), NULL, this);
    
    m_listSpots->Connect(wxEVT_DATAVIEW_SELECTION_CHANGED, wxDataViewEventHandler(FreeDVReporterDialog::OnItemSelectionChanged), NULL, this);
    m_listSpots->Connect(wxEVT_DATAVIEW_ITEM_ACTIVATED, wxDataViewEventHandler(FreeDVReporterDialog::OnItemDoubleClick), NULL, this);
    m_listSpots->Connect(wxEVT_MOTION, wxMouseEventHandler(FreeDVReporterDialog::AdjustToolTip), NULL, this);
    m_listSpots->Connect(wxEVT_DATAVIEW_ITEM_CONTEXT_MENU, wxDataViewEventHandler(FreeDVReporterDialog::OnItemRightClick), NULL, this);
    m_listSpots->Connect(wxEVT_DATAVIEW_COLUMN_HEADER_CLICK, wxDataViewEventHandler(FreeDVReporterDialog::OnColumnClick), NULL, this);
    m_listSpots->Bind(wxEVT_DATAVIEW_COLUMN_SORTED, [this](wxDataViewEvent& event) {
        for (unsigned index = 0; index < m_listSpots->GetColumnCount(); ++index)
        {
            auto* column = m_listSpots->GetColumn(index);
            if (column->GetBitmapBundle().IsOk())
                column->SetTitle(column->IsSortKey() ? ReporterSortGlyph(column->GetModelColumn()) : wxString());
        }
        event.Skip();
    });
    m_listSpots->Connect(wxEVT_DATAVIEW_COLUMN_HEADER_RIGHT_CLICK, wxDataViewEventHandler(FreeDVReporterDialog::OnColumnHeaderRightClick), NULL, this);
    m_listSpots->Connect(wxEVT_DATAVIEW_COLUMN_REORDERED, wxDataViewEventHandler(FreeDVReporterDialog::OnColumnReordered), NULL, this);
    m_listSpots->Connect(wxEVT_SET_FOCUS, wxFocusEventHandler(FreeDVReporterDialog::OnSetFocus), NULL, this);

    m_statusMessage->Connect(wxEVT_TEXT, wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextChange), NULL, this);
    m_buttonSend->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextSend), NULL, this);
    m_buttonClear->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextClear), NULL, this);
#if defined(__WXGTK__)
    // wxGTK fires wxEVT_CONTEXT_MENU on button-press, causing GTK to
    // dismiss PopupMenu on button release (see topFrame.cpp for the same
    // workaround on other widgets); use RIGHT_UP instead. MSW/OSX are
    // unaffected, so this is GTK-specific. Confirmed present on both
    // wxGTK 3.2 and 3.3+, so no version gate here.
    m_buttonSend->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { wxContextMenuEvent ctx; OnStatusTextSendContextMenu(ctx); });
    m_buttonClear->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { wxContextMenuEvent ctx; OnStatusTextClearContextMenu(ctx); });
#else
    m_buttonSend->Connect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(FreeDVReporterDialog::OnStatusTextSendContextMenu), NULL, this);
    m_buttonClear->Connect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(FreeDVReporterDialog::OnStatusTextClearContextMenu), NULL, this);
#endif

    m_buttonSendQSY->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(FreeDVReporterDialog::OnSendQSY), NULL, this);
    
    m_trackFrequency->Connect(wxEVT_COMMAND_CHECKBOX_CLICKED, wxCommandEventHandler(FreeDVReporterDialog::OnFilterTrackingEnable), NULL, this);
    m_trackFreqBand->Connect(wxEVT_RADIOBUTTON, wxCommandEventHandler(FreeDVReporterDialog::OnFilterTrackingEnable), NULL, this);
    m_trackExactFreq->Connect(wxEVT_RADIOBUTTON, wxCommandEventHandler(FreeDVReporterDialog::OnFilterTrackingEnable), NULL, this);
    
    // Window names, used by GUI test scripts to find controls (see test/gui).
    SetName("reporter");
    m_listSpots->SetName("reporter.listSpots");
    m_buttonSendQSY->SetName("reporter.btnSendQSY");
    m_trackFrequency->SetName("reporter.ckTrackFrequency");
    m_trackFreqBand->SetName("reporter.rbTrackFreqBand");
    m_trackExactFreq->SetName("reporter.rbTrackExactFreq");
    m_filterStatus->SetName("reporter.stFilterStatus");
    m_statusMessage->SetName("reporter.cbStatusMessage");
    getMsgPopup()->SetName("reporter.lbSavedMessages");
    m_buttonSend->SetName("reporter.btnSend");
    m_buttonClear->SetName("reporter.btnClear");

    // Update status message and MRU list
    m_statusMessage->SetValue(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterStatusText);
    for (auto& msg : wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts.get())
    {
        getMsgPopup()->Append(msg);
    }

    // Trigger filter update if we're starting with tracking enabled
    m_trackFreqBand->SetValue(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFreqBand);
    m_trackExactFreq->SetValue(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksExactFreq);
    if (wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFrequency)
    {
        m_trackFreqBand->Enable(true);
        m_trackExactFreq->Enable(true);
        
        FilterFrequency freq = 
            getFilterForFrequency_(wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency);
        setBandFilter(freq);
    }
}

#ifdef __WXMSW__
void FreeDVReporterDialog::showHamDvGlobe_(bool visible, bool detached)
{
#if defined(HORIZON_WEB_MAP)
    if (hamDvGlobeWindow_)
    {
        hamDvGlobeWindow_->Hide();
        hamDvGlobeWindow_->Destroy();
        hamDvGlobeWindow_ = nullptr;
        hamDvGlobePanel_ = nullptr;
    }
    if (hamDvGlobePanel_)
    {
        GetSizer()->Detach(hamDvGlobePanel_);
        hamDvGlobePanel_->Hide();
        hamDvGlobePanel_->Destroy();
        hamDvGlobePanel_ = nullptr;
    }
    hamDvGlobeButton_->SetValue(visible);
    StyleReporterToggle(hamDvGlobeButton_);
    if (!visible)
    {
        Layout();
        return;
    }

    wxWindow* parent = this;
    if (detached)
    {
        hamDvGlobeWindow_ = new wxFrame(this, wxID_ANY, _("HamDV globe"),
            wxDefaultPosition, FromDIP(wxSize(950, 670)));
        hamDvGlobeWindow_->SetName("reporter.detachedHamDvGlobe");
        hamDvGlobeWindow_->Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent&) { showHamDvGlobe_(false); });
        parent = hamDvGlobeWindow_;
    }

    auto* panel = new wxPanel(parent);
    hamDvGlobePanel_ = panel;
    panel->SetName("reporter.hamDvGlobePanel");
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* controls = new wxBoxSizer(wxHORIZONTAL);
    controls->Add(new wxStaticText(panel, wxID_ANY, _("HamDV globe by Pieter Ibelings (N4IP)")),
        1, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    auto* fullPage = new wxButton(panel, wxID_ANY, _("Open the full page"));
    fullPage->Bind(wxEVT_BUTTON, [](wxCommandEvent&) { wxLaunchDefaultBrowser(wxString::FromAscii(HamDv::Origin)); });
    controls->Add(fullPage, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    auto* dock = new wxButton(panel, wxID_ANY, detached ? _("Dock globe") : _("Detach globe"));
    dock->Bind(wxEVT_BUTTON, [this, detached](wxCommandEvent&) {
        CallAfter([this, detached] { showHamDvGlobe_(true, !detached); });
    });
    controls->Add(dock, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(4));
    auto* close = new wxButton(panel, wxID_ANY, _("Close globe"));
    close->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { CallAfter([this] { showHamDvGlobe_(false); }); });
    controls->Add(close, 0, wxALIGN_CENTER_VERTICAL);
    layout->Add(controls, 0, wxEXPAND | wxALL, FromDIP(4));

    auto* status = new wxStaticText(panel, wxID_ANY, _("The HamDV globe is unavailable. Open the full page in your browser."));
    layout->Add(status, 0, wxEXPAND | wxALL, FromDIP(4));
    if (wxWebView::IsBackendAvailable(wxWebViewBackendEdge))
    {
        // This is the live embed explicitly provided to Horizon by N4IP.
        const auto globe = wxString::FromAscii("https://hamdv.rfcake.com/?view=globe&key=horizon-b9bab2f6cb");
        auto config = wxWebView::NewConfiguration(wxWebViewBackendEdge);
        config.SetDataPath(wxStandardPaths::Get().GetUserLocalDataDir() + "/HamDVGlobe");
        if (auto* view = wxWebView::New(config))
        {
            const auto openExternal = [](wxWebViewEvent& event) {
                const auto url = event.GetURL();
                if (url.StartsWith("https://"))
                    wxLaunchDefaultBrowser(url);
                event.Veto();
            };
            view->Bind(wxEVT_WEBVIEW_NAVIGATING, [globe, openExternal](wxWebViewEvent& event) {
                const auto url = event.GetURL();
                if (url != globe && url != "about:blank") openExternal(event);
            });
            view->Bind(wxEVT_WEBVIEW_NEWWINDOW, openExternal);
            view->Bind(wxEVT_WEBVIEW_LOADED, [status, panel, globe](wxWebViewEvent& event) {
                if (event.GetURL() == globe)
                {
                    status->Hide();
                    panel->Layout();
                }
            });
            if (view->Create(panel, wxID_ANY, globe))
            {
                status->SetLabel(_("Loading HamDV globe..."));
                view->Bind(wxEVT_WEBVIEW_ERROR, [status, panel](wxWebViewEvent& event) {
                    status->SetLabel(_("The HamDV globe is unavailable. Open the full page in your browser."));
                    status->Show();
                    panel->Layout();
                    event.Skip();
                });
                layout->Add(view, 1, wxEXPAND);
            }
            else view->Destroy();
        }
    }
    panel->SetSizer(layout);
    if (hamDvGlobeWindow_)
    {
        auto* windowLayout = new wxBoxSizer(wxVERTICAL);
        windowLayout->Add(panel, 1, wxEXPAND);
        hamDvGlobeWindow_->SetSizer(windowLayout);
        hamDvGlobeWindow_->Show();
    }
    else
    {
        GetSizer()->Add(panel, 1, wxEXPAND | wxALL, FromDIP(6));
        Layout();
    }
#else
    (void)visible;
    (void)detached;
#endif
}
#endif

FreeDVReporterDialog::~FreeDVReporterDialog()
{
#if wxUSE_WEBREQUEST
    Unbind(wxEVT_WEBREQUEST_STATE, &FreeDVReporterDialog::onHamDvResponse_, this, HamDvRequestId);
    if (hamDvRequest_.IsOk() && hamDvRequest_.GetState() == wxWebRequest::State_Active)
        hamDvRequest_.Cancel();
#endif
    m_highlightClearTimer->Stop();
    delete m_highlightClearTimer;
    
    m_resortTimer->Stop();
    delete m_resortTimer;
    
    m_deleteTimer->Stop();
    delete m_deleteTimer;

    m_trackFrequency->Disconnect(wxEVT_COMMAND_CHECKBOX_CLICKED, wxCommandEventHandler(FreeDVReporterDialog::OnFilterTrackingEnable), NULL, this);
    m_trackFreqBand->Disconnect(wxEVT_RADIOBUTTON, wxCommandEventHandler(FreeDVReporterDialog::OnFilterTrackingEnable), NULL, this);
    m_trackExactFreq->Disconnect(wxEVT_RADIOBUTTON, wxCommandEventHandler(FreeDVReporterDialog::OnFilterTrackingEnable), NULL, this);
    
    this->Disconnect(wxEVT_TIMER, wxTimerEventHandler(FreeDVReporterDialog::OnTimer), NULL, this);
    this->Disconnect(wxEVT_SIZE, wxSizeEventHandler(FreeDVReporterDialog::OnSize));
    this->Disconnect(wxEVT_INIT_DIALOG, wxInitDialogEventHandler(FreeDVReporterDialog::OnInitDialog));
    this->Disconnect(wxEVT_SHOW, wxShowEventHandler(FreeDVReporterDialog::OnShow));
    this->Disconnect(wxEVT_LEFT_DOWN, wxMouseEventHandler(FreeDVReporterDialog::DeselectItem), NULL, this);
    
    m_listSpots->Disconnect(wxEVT_DATAVIEW_SELECTION_CHANGED, wxDataViewEventHandler(FreeDVReporterDialog::OnItemSelectionChanged), NULL, this);
    m_listSpots->Disconnect(wxEVT_DATAVIEW_ITEM_ACTIVATED, wxDataViewEventHandler(FreeDVReporterDialog::OnItemDoubleClick), NULL, this);
    m_listSpots->Disconnect(wxEVT_MOTION, wxMouseEventHandler(FreeDVReporterDialog::AdjustToolTip), NULL, this);
    m_listSpots->Disconnect(wxEVT_DATAVIEW_ITEM_CONTEXT_MENU, wxDataViewEventHandler(FreeDVReporterDialog::OnItemRightClick), NULL, this);
    m_listSpots->Disconnect(wxEVT_DATAVIEW_COLUMN_HEADER_CLICK, wxDataViewEventHandler(FreeDVReporterDialog::OnColumnClick), NULL, this);
    m_listSpots->Disconnect(wxEVT_DATAVIEW_COLUMN_HEADER_RIGHT_CLICK, wxDataViewEventHandler(FreeDVReporterDialog::OnColumnHeaderRightClick), NULL, this);
    m_listSpots->Disconnect(wxEVT_DATAVIEW_COLUMN_REORDERED, wxDataViewEventHandler(FreeDVReporterDialog::OnColumnReordered), NULL, this);
    m_listSpots->Disconnect(wxEVT_SET_FOCUS, wxFocusEventHandler(FreeDVReporterDialog::OnSetFocus), NULL, this);

    m_statusMessage->Disconnect(wxEVT_TEXT, wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextChange), NULL, this);
    m_buttonSend->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextSend), NULL, this);
    m_buttonClear->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(FreeDVReporterDialog::OnStatusTextClear), NULL, this);
#if !defined(__WXGTK__)
    m_buttonSend->Disconnect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(FreeDVReporterDialog::OnStatusTextSendContextMenu), NULL, this);
    m_buttonClear->Disconnect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(FreeDVReporterDialog::OnStatusTextClearContextMenu), NULL, this);
#endif

    m_buttonSendQSY->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(FreeDVReporterDialog::OnSendQSY), NULL, this);
    
    delete showMenu_;
    delete filterMenu_;
}

bool FreeDVReporterDialog::isTextMessageFieldInFocus()
{
    auto* focus = wxWindow::FindFocus();
    return focus && (focus == callsignSearch_ || focus == m_statusMessage || m_statusMessage->IsDescendant(focus));
}

wxDataViewColumn* FreeDVReporterDialog::getColumnForModelColId_(unsigned int col)
{
    wxDataViewColumn* item = nullptr;

    for (unsigned int index = 0; index < m_listSpots->GetColumnCount(); index++)
    {
        item = m_listSpots->GetColumn(index);
        if (item->GetModelColumn() == col)
        {
            break;
        }
        item = nullptr;
    }
    assert(item != nullptr);
    return item;
}

void FreeDVReporterDialog::refreshLayout()
{
    // Update row colors
    msgRowBackgroundColor = wxColour(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMsgRowBackgroundColor);
    msgRowForegroundColor = wxColour(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMsgRowForegroundColor);
    txRowBackgroundColor = wxColour(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterTxRowBackgroundColor);
    txRowForegroundColor = wxColour(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterTxRowForegroundColor);
    rxRowBackgroundColor = wxColour(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRxRowBackgroundColor);
    rxRowForegroundColor = wxColour(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRxRowForegroundColor);
 
    wxDataViewColumn* item = getColumnForModelColId_(DISTANCE_COL);

    if (wxGetApp().appConfiguration.reportingConfiguration.useMetricDistances)
    {
        if (!item->GetBitmapBundle().IsOk()) item->SetTitle(_("km"));
    }
    else
    {
        if (!item->GetBitmapBundle().IsOk()) item->SetTitle(_("Miles"));
    }
    
    // Refresh frequency units as appropriate.
    item = getColumnForModelColId_(FREQUENCY_COL);
    if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
    {
        if (!item->GetBitmapBundle().IsOk()) item->SetTitle("kHz");
    }
    else
    {
        if (!item->GetBitmapBundle().IsOk()) item->SetTitle("MHz");
    }

    // Change direction/heading column label based on preferences
    item = getColumnForModelColId_(HEADING_COL);
    if (wxGetApp().appConfiguration.reportingConfiguration.reportingDirectionAsCardinal)
    {
        // TRANSLATORS: Abbreviation of "Direction".
        if (!item->GetBitmapBundle().IsOk()) item->SetTitle(_("Dir"));
    }
    else
    {
        if (!item->GetBitmapBundle().IsOk()) item->SetTitle(_("Hdg"));
    }

    // Update filter status in window
    updateFilterStatus_();

    // Update column filter indicators (must happen after dynamic titles are set above)
    updateColumnFilterIndicators_();

    // Refresh all data based on current settings and filters.
    FreeDVReporterDataModel* model = (FreeDVReporterDataModel*)spotsDataModel_.get();
    model->requestColumnAutosize();
    model->refreshAllRows();

    // Update status controls.
    wxCommandEvent tmpEvent;
    OnStatusTextChange(tmpEvent);
}

void FreeDVReporterDialog::updateFilterStatus_()
{
    wxString labelText;

    if (wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnableMaxIdleFilter)
    {
        // TRANSLATORS: %d is a number of minutes.
        labelText = wxString::Format(_("Idle %d"), (int)wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMaxIdleMinutes);
    }
    else
    {
        labelText = _("Idle Off");
    }
    m_filterStatus->SetLabel(labelText);

#if wxCHECK_VERSION(3,1,3)
    if (wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnableMaxIdleFilter)
    {
        auto appearance = wxSystemSettings::GetAppearance();
        if (appearance.IsDark())
        {
            m_filterStatus->SetForegroundColour(wxTheColourDatabase->Find("SALMON"));
        }
        else
        {
            m_filterStatus->SetForegroundColour(wxTheColourDatabase->Find("FIREBRICK"));
        }
    }
    else
    {
        m_filterStatus->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
    }
#endif // wxCHECK_VERSION(3,1,3)
}

void FreeDVReporterDialog::setReporter(std::shared_ptr<FreeDVReporter> const& reporter)
{
    FreeDVReporterDataModel* model = (FreeDVReporterDataModel*)spotsDataModel_.get();
    model->setReporter(reporter);
    
    if (reporter)
    {
        // Update status message
        auto statusMsg = m_statusMessage->GetValue();
        reporter->updateMessage((const char*)statusMsg.utf8_str());
    }
}

void FreeDVReporterDialog::OnShowColumn(wxCommandEvent& event)
{
    SetReporterColumnVisible(event.GetId() - wxID_HIGHEST - 100, event.IsChecked());
}

void FreeDVReporterDialog::SetReporterColumnVisible(int columnId, bool visible)
{
    auto& preferences = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnVisibility;
    preferences->at(columnId) = visible;
    if (auto* item = showMenu_->FindItem(wxID_HIGHEST + 100 + columnId))
        item->Check(visible);

    getColumnForModelColId_(columnId)->SetHidden(!visible);
    static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get())->requestColumnAutosize();
}

void FreeDVReporterDialog::OnIdleFilter(wxCommandEvent& event)
{
    if (event.GetId() >= (wxID_HIGHEST + 200))
    {
        auto numMinutes = event.GetId() - wxID_HIGHEST - 200;
        if (numMinutes == 0)
        {
            // need to ask user for number of minutes
            numMinutes = 
                wxGetNumberFromUser(wxEmptyString, _("Enter number of minutes: "), _("Max Idle Time"), wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMaxIdleMinutes, 1, 1440, this);
            if (numMinutes > -1)
            {
                auto menuItems = idleLongerThanMenu_->GetMenuItems();
                bool found = false;
                for (auto& item : menuItems)
                {
                    if (item->GetId() == (wxID_HIGHEST + 200 + numMinutes))
                    {
                        found = true;
                        item->Check(true);
                    }
                    else
                    {
                        item->Check(false);
                    }
                }
                if (!found)
                {
                    auto item = idleLongerThanMenu_->FindItem(event.GetId());
                    item->Check(true);
                }

                wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMaxIdleMinutes =
                    numMinutes;
                wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnableMaxIdleFilter = true;
            }
            else
            {
                // No changes needed, other than putting the check marks back to
                // reflect what's in effect (selecting "Custom..." changed them).
                bool filterEnabled = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnableMaxIdleFilter;
                auto currentMinutes = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMaxIdleMinutes;
                auto menuItems = idleLongerThanMenu_->GetMenuItems();
                bool found = false;
                for (auto& item : menuItems)
                {
                    // "Disabled" is the only item without an ID of our own choosing.
                    bool isCurrent = filterEnabled ?
                        (item->GetId() == (wxID_HIGHEST + 200 + currentMinutes)) :
                        (item->GetId() < (wxID_HIGHEST + 200));
                    found |= isCurrent;
                    item->Check(isCurrent);
                }

                if (!found)
                {
                    auto item = idleLongerThanMenu_->FindItem(event.GetId());
                    item->Check(true);
                }
                return;
            }
        }
        else
        {
            auto menuItems = idleLongerThanMenu_->GetMenuItems();
            for (auto& item : menuItems)
            {
                if (item->GetId() == (wxID_HIGHEST + 200 + numMinutes))
                {
                    item->Check(true);
                }
                else
                {
                    item->Check(false);
                }
            }

            wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMaxIdleMinutes =
                numMinutes;
            wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnableMaxIdleFilter = true;
        }
    }
    else
    {
        auto menuItems = idleLongerThanMenu_->GetMenuItems();
        for (auto& item : menuItems)
        {
            if (item->GetId() != event.GetId())
            {
                item->Check(false);
            }
            else
            {
                item->Check(true);
            }
        }

        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnableMaxIdleFilter = false;
    }

    // Update filter status in window
    updateFilterStatus_();

    // Allow changes to take effect.
    FreeDVReporterDataModel* model = static_cast<FreeDVReporterDataModel*>(m_listSpots->GetModel());
    model->refreshAllRows();
}

void FreeDVReporterDialog::DeselectItem(wxMouseEvent& event)
{
    DeselectItem();
    event.Skip();
}


void FreeDVReporterDialog::DeselectItem()
{
    wxDataViewItem item = m_listSpots->GetSelection();
    if (item.IsOk())
    {
        wxGetApp().lastSelectedLoggingRow = MainApp::UNSELECTED;
        m_listSpots->Unselect(item);
    }

    if (reporterMap_) reporterMap_->SetSelected(wxEmptyString);
    if (regionMap_) regionMap_->SetSelected(wxEmptyString);
    if (auto* frame = dynamic_cast<TopFrame*>(wxGetTopLevelParent(this)))
        frame->DimQrzSelection();

    // Deselecting from here isn't reported as a selection change, so the
    // button that depends on there being a selection has to be told.
    m_buttonSendQSY->Enable(false);
}

void FreeDVReporterDialog::OnSystemColorChanged(wxSysColourChangedEvent& event)
{
    // Works around issues on wxWidgets with certain controls not changing backgrounds
    // when the user switches between light and dark mode.

    // TBD - see if this workaround is still necessary
#if 0
    wxColour currentControlBackground = wxTransparentColour;
    m_listSpots->SetBackgroundColour(currentControlBackground);
#if !defined(WIN32)
    ((wxWindow*)m_listSpots->m_headerWin)->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
#endif //!defined(WIN32)
#endif

    updateFilterStatus_();
    event.Skip();
}

bool FreeDVReporterDialog::IsActive() const
{
    auto* frame = wxGetApp().frame;
    return IsShownOnScreen() && frame && frame->IsActive();
}

wxMenu* FreeDVReporterDialog::GetReporterMenu(const wxString& label) const
{
    if (label == _("Show"))
        return showMenu_;
    if (label == _("Filter"))
        return filterMenu_;
    return nullptr;
}

void FreeDVReporterDialog::OnShow(wxShowEvent& event)
{
    if (event.IsShown())
    {
        auto selected = m_listSpots->GetSelection();
        if (selected.IsOk())
            m_listSpots->Unselect(selected);
    }
    event.Skip();
}

void FreeDVReporterDialog::OnSize(wxSizeEvent& event)
{
    Layout();
#if defined(WIN32)
    if (IsShownOnScreen())
        autosizeColumns();
#endif
    event.Skip();
}

void FreeDVReporterDialog::OnSendQSY(wxCommandEvent&)
{
    auto selected = m_listSpots->GetSelection();
    auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    if (model->canRequestQSY(selected))
    {
        model->requestQSY(selected, wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency, ""); // Custom message TBD
        
        wxString fullMessage = wxString::Format(_("QSY request sent to %s"), model->getCallsign(selected));
        wxMessageBox(fullMessage, _("FreeDV Reporter"), wxOK | wxICON_INFORMATION, this);

        DeselectItem();
    }
}

void FreeDVReporterDialog::SaveLayout()
{
    auto* splitter = static_cast<wxSplitterWindow*>(GetParent());
    if (IsShown() && splitter->IsSplit())
    {
        const wxSize size = GetSize();
        if (splitter->GetSplitMode() == wxSPLIT_VERTICAL)
            wxGetApp().appConfiguration.reporterWindowWidth = size.x;
        else
            wxGetApp().appConfiguration.reporterWindowHeight = size.y;
    }

    // Preserve sort column/ordering
    bool found = false;
    for (unsigned int index = 0; index < m_listSpots->GetColumnCount(); index++)
    {
        auto colObj = getColumnForModelColId_(index);
        if (colObj != nullptr && colObj->IsSortKey())
        {
            found = true;
            wxGetApp().appConfiguration.reporterWindowCurrentSort = colObj->GetModelColumn();
            wxGetApp().appConfiguration.reporterWindowCurrentSortDirection = colObj->IsSortOrderAscending();
            break;
        }
    }
   
    if (!found)
    {
        wxGetApp().appConfiguration.reporterWindowCurrentSort = -1;
        wxGetApp().appConfiguration.reporterWindowCurrentSortDirection = true;
    }

    // Preserve column ordering
#if !defined(WIN32)
    wxDataViewEvent tmp;
    OnColumnReordered(tmp);
#endif // !defined(WIN32)
 
    // Preserve Msg column width
    auto userMsgCol = getColumnForModelColId_(USER_MESSAGE_COL);
    wxGetApp().appConfiguration.reportingUserMsgColWidth = userMsgCol->GetWidth();
    
}

void FreeDVReporterDialog::OnItemSelectionChanged(wxDataViewEvent& event)
{
    auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    if (model->isLocalStation(event.GetItem()))
    {
        m_buttonSendQSY->Enable(false);
        return;
    }
    if (event.GetItem().IsOk() 
#if !(defined(WIN32) || defined(__APPLE__))
&& isSelectionPossible_
#endif // !(defined(WIN32) || defined(__APPLE__)
        )
    {
        refreshQSYButtonState();

        // Bring up tooltip for longer reporting messages if the user happened to click on that column.
        wxMouseEvent dummyEvent;
        AdjustToolTip(dummyEvent);

        // For logging: make sure FreeDV Reporter information is used
        wxGetApp().lastSelectedLoggingRow = MainApp::FREEDV_REPORTER;
        ShowStationCard(event.GetItem());
    }
    else
    {
        m_buttonSendQSY->Enable(false);
        DeselectItem();
    }
}

void FreeDVReporterDialog::ApplyMapOptions()
{
    auto& config = wxGetApp().appConfiguration.reportingConfiguration;
    const bool visible = config.freedvReporterMapVisible.get();
    const bool detailed = routeAndRegion_ ? config.freedvReporterPathMapsDetailed.get() :
        config.freedvReporterMapDetailed.get();
    reporterMap_->SetOptions(config.freedvReporterMapGrid, config.freedvReporterMapBorders,
        config.freedvReporterMapLabels, config.freedvReporterMapTxOnly, config.freedvReporterMapLight,
        visible && detailed);
    regionMap_->SetOptions(config.freedvReporterMapGrid, config.freedvReporterMapBorders,
        true, false, config.freedvReporterMapLight, visible && routeAndRegion_ && detailed);
}

FreeDVReporterDialog::Transmission FreeDVReporterDialog::FindTransmission(
    uint64_t frequency, const wxString& ownCallsign)
{
    auto model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    return model ? model->FindTransmission(frequency, ownCallsign) : Transmission{};
}

void FreeDVReporterDialog::RefreshMap()
{
#if wxUSE_WEBREQUEST
    const auto now = std::chrono::steady_clock::now();
    if (!hamDvSpots_.empty() && now - hamDvLastSuccess_ >= std::chrono::seconds(90))
    {
        hamDvSpots_.clear();
        static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get())->setHamDvStations(hamDvSpots_);
    }
    if ((noraTraffic_->GetValue() || mondrianTraffic_->GetValue() || paceEscherTraffic_->GetValue()) && IsShownOnScreen())
        pollHamDv_();
#endif
    if (!reporterMap_->IsShownOnScreen())
        return;
    auto model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    const bool hamDvOnly = hamDvOnly_ && hamDvOnly_->GetValue();
    auto stations = hamDvOnly ? std::vector<ReporterMapStation>{} : model->GetMapStations();
#if wxUSE_WEBREQUEST
    if (hamDvLayer_ && hamDvLayer_->GetValue())
    {
        pollHamDv_();
        auto* frame = wxGetApp().frame;
        const std::string selectedMode = frame ? frame->SelectedModemMode() : "";
        const bool neural = NeuralModem::isMode(selectedMode.c_str());
        const auto dial = frame ? frame->ConfirmedRadioFrequency() : 0;
        const auto frequency = dial ? dial : wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get();
        const auto selectedBand = neural && frequency ? getFilterForFrequency_(frequency) : model->getCurrentBandFilter();
        if (now - hamDvLastSuccess_ < std::chrono::seconds(90))
        {
            for (const auto& spot : hamDvSpots_)
            {
                if (!spot.frequency ||
                    (neural && spot.mode != selectedMode) ||
                    (selectedBand != BAND_ALL && getFilterForFrequency_(spot.frequency) != selectedBand))
                    continue;
                const auto grid = wxString::FromUTF8(spot.locator);
                if (!GridSquare::IsValid(grid)) continue;
                const auto call = wxString::FromUTF8(spot.callsign);
                const auto label = wxString::FromAscii(NeuralModem::label(spot.mode.c_str())) + " (HamDV)";
                const bool onDial = spot.transmitting && spot.frequency == frequency;
                const uint64_t activitySeconds = spot.activityMilliseconds / 1000;
                const wxDateTime activity = activitySeconds > 0 && activitySeconds < 4102444800ULL
                    ? wxDateTime(static_cast<time_t>(activitySeconds)) : wxInvalidDateTime;
                const int age = activity.IsValid() ? static_cast<int>(std::clamp(
                    static_cast<double>((wxDateTime::Now() - activity).GetMinutes()), 0.0, 1440.0)) : 0;
                stations.push_back({call, grid, spot.frequency, spot.transmitting, label, activity, age, onDial, true});
            }
        }
    }
#endif
    reporterMap_->SetStations(std::move(stations), hamDvOnly);
}

#if wxUSE_WEBREQUEST
void FreeDVReporterDialog::setTrafficSources_(bool freeDv, bool nora, bool mondrian, bool paceEscher)
{
    freeDvTraffic_->SetValue(freeDv);
    noraTraffic_->SetValue(nora);
    mondrianTraffic_->SetValue(mondrian);
    paceEscherTraffic_->SetValue(paceEscher);
    StyleReporterToggle(paceEscherTraffic_);
    StyleReporterToggle(freeDvTraffic_);
    StyleReporterToggle(noraTraffic_);
    StyleReporterToggle(mondrianTraffic_);
    static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get())->setTrafficSources(freeDv, nora, mondrian, paceEscher);
    if (nora || mondrian || paceEscher) pollHamDv_();
}

void FreeDVReporterDialog::pollHamDv_()
{
    const auto now = std::chrono::steady_clock::now();
    if (now < hamDvNextPoll_ || (hamDvRequest_.IsOk() && hamDvRequest_.GetState() == wxWebRequest::State_Active))
        return;
    hamDvNextPoll_ = now + std::chrono::seconds(20);
    const auto url = wxString::FromAscii(HamDv::Origin) + "api/state";
    hamDvRequest_ = wxWebSession::GetDefault().CreateRequest(this, url, HamDvRequestId);
    if (hamDvRequest_.IsOk())
    {
        hamDvRequest_.SetStorage(wxWebRequest::Storage_Memory);
        hamDvRequest_.SetHeader("Accept", "application/json");
        hamDvRequest_.SetHeader("Cache-Control", "no-cache");
        hamDvRequest_.Start();
    }
}

void FreeDVReporterDialog::onHamDvResponse_(wxWebRequestEvent& event)
{
    if (event.GetState() != wxWebRequest::State_Completed) return;
    const auto response = event.GetResponse();
    if (response.GetStatus() != 200 || response.GetContentLength() > 4 * 1024 * 1024) return;
    const auto data = response.AsString().utf8_string();
    if (HamDv::readSpots(std::string_view(data.data() ? data.data() : "", data.size()), hamDvSpots_))
    {
        hamDvLastSuccess_ = std::chrono::steady_clock::now();
        log_info("HamDV station snapshot updated (%zu stations)", hamDvSpots_.size());
        static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get())->setHamDvStations(hamDvSpots_);
        RefreshMap();
    }
}
#endif

void FreeDVReporterDialog::ShowStationCard(wxDataViewItem item)
{
    wxString call, grid;
    uint64_t frequency;
    auto model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    if (model->getSelectedCallsignInfo(item, call, grid, frequency))
    {
        ShowStationDetails(call, grid, frequency);
        auto& config = wxGetApp().appConfiguration.reportingConfiguration;
        auto& app = wxGetApp();
        if (!app.frame || call.empty()) return;

        const auto [host, port] = app.frame->StationSelectionDestination();
        if ((host != "127.0.0.1" && host != "localhost" && host != "::1") || port <= 0 || port > 65535) return;

        auto logger = std::dynamic_pointer_cast<WSJTXNetworkLogger>(app.logger);
        if (!logger || !logger->matchesDestination(host, port))
        {
            logger = std::make_shared<WSJTXNetworkLogger>(host, port);
            app.logger = logger;
        }
        logger->sendStationSelection(call.ToStdString(), config.reportingCallsign->ToStdString());
    }
}

void FreeDVReporterDialog::ShowStationDetails(const wxString& call, const wxString& grid, uint64_t frequency)
{
    auto& config = wxGetApp().appConfiguration.reportingConfiguration;
    reporterMap_->SetSelected(call, grid, config.reportingCallsign, config.reportingGridSquare);
    regionMap_->SetSelected(call, grid);
    if (auto* frame = wxGetApp().frame)
        frame->ShowQrzStation(call, grid, frequency, config.reportingGridSquare, config.useMetricDistances);
}

void FreeDVReporterDialog::SelectMapStation(const ReporterMapStation& station)
{
    auto model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    wxDataViewItemArray items;
    model->GetChildren(wxDataViewItem(), items);
    for (auto item : items)
    {
        wxString call, grid;
        uint64_t frequency;
        if (!model->isLocalStation(item) && model->isHamDvStation(item) == station.hamDv &&
            model->getSelectedCallsignInfo(item, call, grid, frequency) &&
            call == station.call && grid == station.grid && frequency == station.frequency)
        {
            m_listSpots->Select(item);
            m_listSpots->EnsureVisible(item);
            refreshQSYButtonState();
            wxGetApp().lastSelectedLoggingRow = MainApp::FREEDV_REPORTER;
            ShowStationCard(item);
            return;
        }
    }
    if (station.hamDv) ShowStationDetails(station.call, station.grid, station.frequency);
}

void FreeDVReporterDialog::SelectManualBand(FilterFrequency band)
{
    mufManualBand_ = band;
    auto& config = wxGetApp().appConfiguration.reportingConfiguration;
    config.freedvReporterBandFilter = band;
    config.freedvReporterBandFilterTracksFrequency = false;
    m_trackFrequency->SetValue(false);
    m_trackFreqBand->Enable(false);
    m_trackExactFreq->Enable(false);
    setBandFilter(band);

    // Defer deselection until after UI updates
    CallAfter([this]() { DeselectItem(); });
}

void FreeDVReporterDialog::FreeDVReporterDataModel::deallocateRemovedItems()
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    handler.fn = [this](CallbackHandler&) {
        std::unique_lock<std::recursive_mutex> lk(dataMtx_);
        
        std::vector<std::string> keysToRemove;
        auto curDate = wxDateTime::Now().ToUTC();
        
        for (auto& item : allReporterData_)
        {
            if (
                item.second->isPendingDelete &&
                !item.second->deleteTime.ToUTC().IsEqualUpTo(curDate, wxTimeSpan(0, 0, 1)))
            {
                keysToRemove.push_back(item.first);
                delete item.second;
            }
        }
        
        for (auto& key : keysToRemove)
        {
            allReporterData_.erase(key);
        }
    };

    fnQueue_.push_back(std::move(handler));
    parent_->CallAfter(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::execQueuedAction_, this));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::triggerResort()
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    handler.fn = [this](CallbackHandler&) {
        Resort();
    };
    fnQueue_.push_back(std::move(handler));
    parent_->CallAfter(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::execQueuedAction_, this));
}

#if defined(__APPLE__)
void FreeDVReporterDialog::FreeDVReporterDataModel::setColumnAutosize_(bool autosize)
#else
void FreeDVReporterDialog::FreeDVReporterDataModel::setColumnAutosize_(bool)
#endif // defined(__APPLE__)
{
#if defined(__APPLE__)
    if (autosize == columnsAutosized_)
    {
        return;
    }
    columnsAutosized_ = autosize;

    if (autosize)
    {
        // Re-enable autosizing
        for (unsigned int index = 0; index < parent_->m_listSpots->GetColumnCount(); index++)
        {
            auto col = parent_->m_listSpots->GetColumn(index);
            if (col->GetModelColumn() != USER_MESSAGE_COL && index != RIGHTMOST_COL)
            {
                col->SetWidth(wxCOL_WIDTH_AUTOSIZE);
            }
        }
    }
    else
    {
        // Temporarily disable autosizing prior to item updates.
        // This is due to performance issues on macOS -- see https://github.com/wxWidgets/wxWidgets/issues/25972
        for (unsigned int index = 0; index < parent_->m_listSpots->GetColumnCount(); index++)
        {
            auto col = parent_->m_listSpots->GetColumn(index);
            col->SetWidth(col->GetWidth()); // GetWidth doesn't return AUTOSIZE
        }
    }
#endif // defined(__APPLE__)
}

#if defined(__APPLE__)
// Refits just the columns whose widest text changed at the last check (see
// maxTextWidthsChanged_()). Fitting a column measures every row, so this is several
// times cheaper than refitting all of them, and the result is the same: a column's
// fitted width only depends on its widest text and its header.
void FreeDVReporterDialog::FreeDVReporterDataModel::refitChangedColumns_()
{
    for (unsigned int index = 0; index < parent_->m_listSpots->GetColumnCount(); index++)
    {
        auto col = parent_->m_listSpots->GetColumn(index);
        auto modelCol = col->GetModelColumn();
        if (modelCol == USER_MESSAGE_COL || index == RIGHTMOST_COL ||
            modelCol >= maxTextWidthChanged_.size() || !maxTextWidthChanged_[modelCol])
        {
            continue;
        }

        // Fits the column right away (wxDataViewColumn::SetWidth() on macOS).
        col->SetWidth(wxCOL_WIDTH_AUTOSIZE);
        if (!columnsAutosized_)
        {
            // Keep it at a fixed width like the others until they're all refitted.
            col->SetWidth(col->GetWidth());
        }
    }
}
#endif // defined(__APPLE__)

#if defined(__APPLE__) || defined(WIN32)
bool FreeDVReporterDialog::FreeDVReporterDataModel::maxTextWidthsChanged_()
{
    std::vector<int> maxWidths(NUM_COLS, 0);
    std::unique_ptr<wxClientDC> dc; // only created if a row needs measuring

    const auto measure = [&](ReporterData* row) {
        if (!row->isVisible || row->isPendingDelete)
        {
            return;
        }

        if (row->cellTexts.size() != NUM_COLS)
        {
            row->cellTexts.assign(NUM_COLS, wxString());
            row->cellTextWidths.assign(NUM_COLS, -1); // not measured yet
            row->cellTextsStale = true;
        }

        if (row->cellTextsStale)
        {
            // An update usually changes just one or two of a row's cells, so only
            // measure the ones whose text actually changed.
            row->cellTextsStale = false;
            for (int col = 0; col < NUM_COLS; col++)
            {
                if (col == DXCC_COL)
                {
                    continue;
                }

                wxString text = getColumnDisplayValue_(row, col);
                if (row->cellTextWidths[col] >= 0 && text == row->cellTexts[col])
                {
                    continue;
                }

                if (!dc)
                {
                    dc = std::make_unique<wxClientDC>(parent_->m_listSpots);
                    dc->SetFont(parent_->m_listSpots->GetFont()
#if defined(WIN32)
                        .Bold()
#endif
                    );
                }
                row->cellTextWidths[col] = dc->GetTextExtent(text).GetWidth();
                row->cellTexts[col] = std::move(text);
            }
        }

        for (int col = 0; col < NUM_COLS; col++)
        {
            maxWidths[col] = std::max(maxWidths[col], row->cellTextWidths[col]);
        }
    };
    measure(&localStation_);
    for (const auto& item : allReporterData_)
        measure(item.second);

    bool firstCheck = maxTextWidths_.size() != (size_t)NUM_COLS;
    maxTextWidthChanged_.assign(NUM_COLS, false);
    bool changed = false;
    for (int col = 0; col < NUM_COLS; col++)
    {
        if (firstCheck || maxWidths[col] != maxTextWidths_[col])
        {
            maxTextWidthChanged_[col] = true;
            changed = true;
        }
    }
    maxTextWidths_ = std::move(maxWidths);
    return changed;
}
#endif // defined(__APPLE__) || defined(WIN32)

void FreeDVReporterDialog::FreeDVReporterDataModel::updateHighlights()
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    
    handler.fn = [this](CallbackHandler&) {
        std::unique_lock<std::recursive_mutex> lk(dataMtx_);

        // Iterate across all visible rows. If a row is currently highlighted
        // green and it's been more than >20 seconds, clear coloring.
        auto curDate = wxDateTime::Now().ToUTC();

        wxDataViewItem currentSelection = parent_->m_listSpots->GetSelection();

        // Looked up once per pass rather than for every row.
        const wxColour windowColor = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW);
        const wxColour windowTextColor = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
        
        const auto dial = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get();
        const auto* frame = wxGetApp().frame;
        const bool monitoringDial = frame && !frame->IsRadioTransmitting();
        wxDataViewItemArray itemsAdded;
        wxDataViewItemArray itemsChanged;
        wxDataViewItemArray itemsDeleted;
        bool contentChanged = false;
        for (auto& item : allReporterData_)
        {
            if (item.second->isPendingDelete)
            {
                if (item.second->isVisible)
                {
                    setColumnAutosize_(false);
                    contentChanged = true;

                    wxDataViewItem dvi(item.second);
                    ItemDeleted(wxDataViewItem(nullptr), dvi);
                    item.second->isVisible = false;
                    parent_->Unselect(dvi);
                    itemsDeleted.Add(dvi);
                    
                    if (currentSelection.IsOk() && dvi.GetID() == currentSelection.GetID())
                    {
                        // Selection is no longer valid.
                        currentSelection = wxDataViewItem(nullptr);
                    }
                }
                continue;
            }
            auto reportData = item.second;

            bool isTransmitting = reportData->transmitting;
            bool isReceivingValidCallsign = 
                reportData->lastRxDate.IsValid() && 
                reportData->lastRxCallsign != "" &&
                reportData->lastRxDate.ToUTC().IsEqualUpTo(curDate, wxTimeSpan(0, 0, RX_COLORING_LONG_TIMEOUT_SEC));
            bool isReceivingNotValidCallsign = 
                reportData->lastRxDate.IsValid() && 
                reportData->lastRxCallsign == "" &&
                reportData->lastRxDate.ToUTC().IsEqualUpTo(curDate, wxTimeSpan(0, 0, RX_COLORING_SHORT_TIMEOUT_SEC));
            bool isMessaging = 
                reportData->lastUpdateUserMessage.IsValid() && 
                reportData->lastUpdateUserMessage.ToUTC().IsEqualUpTo(curDate, wxTimeSpan(0, 0, MSG_COLORING_TIMEOUT_SEC));

            // Messaging notifications take highest priority.
            wxColour backgroundColor = windowColor;
            wxColour foregroundColor = windowTextColor;
            const auto activity = reportData->lastTxDate.IsValid() ? reportData->lastTxDate : reportData->connectTime;
            if (!isTransmitting && !isReceivingValidCallsign && activity.IsValid())
            {
                const auto minutes = (wxDateTime::Now() - activity).GetMinutes();
                const double fade = std::clamp(static_cast<double>(minutes) / 45, 0.0, 0.42);
                const auto blend = [fade](int text, int background) {
                    return static_cast<unsigned char>(std::lround(text * (1 - fade) + background * fade));
                };
                foregroundColor = wxColour(blend(windowTextColor.Red(), windowColor.Red()),
                    blend(windowTextColor.Green(), windowColor.Green()), blend(windowTextColor.Blue(), windowColor.Blue()));
            }

            const bool onDial = monitoringDial && isTransmitting && sameDisplayedFrequency(reportData->frequency, dial);
            if (onDial)
            {
                backgroundColor = HorizonPalette::PttAmber;
                foregroundColor = HorizonPalette::Banner;
            }
            else if (isMessaging)
            {
                backgroundColor = toneRow(windowColor, parent_->msgRowBackgroundColor);
            }
            else if (isTransmitting)
            {
                backgroundColor = toneRow(windowColor, parent_->txRowBackgroundColor, 8);
            }
            else if (!isTransmitting && (isReceivingValidCallsign || isReceivingNotValidCallsign))
            {
                backgroundColor = toneRow(windowColor, parent_->rxRowBackgroundColor);
            }
    #if defined(__APPLE__)
            else
            {
                // To ensure that the columns don't have a different color than the rest of the control.
                // Needed mainly for macOS.
                backgroundColor = wxColour(wxTransparentColour);
            }
    #endif // defined(__APPLE__)

            bool isHighlightUpdated = backgroundColor != reportData->backgroundColor ||
                foregroundColor != reportData->foregroundColor || onDial != reportData->transmittingOnDial;
            reportData->transmittingOnDial = onDial;
            if (isHighlightUpdated)
            {
                reportData->backgroundColor = backgroundColor;
                reportData->foregroundColor = foregroundColor;
            }

            bool newVisibility = !isFiltered_(reportData);
            if (newVisibility != reportData->isVisible)
            {
                setColumnAutosize_(false);
                contentChanged = true;
                
                reportData->isVisible = newVisibility;
                if (newVisibility)
                {
                    // Text may have changed while the row was hidden.
                    reportData->cellTextsStale = true;

                    wxDataViewItem dvi(reportData);
                    ItemAdded(wxDataViewItem(nullptr), dvi);
                    itemsAdded.Add(dvi);
                }
                else
                {
                    wxDataViewItem dvi(reportData);
                    ItemDeleted(wxDataViewItem(nullptr), dvi);
                    itemsDeleted.Add(dvi);
                    if (currentSelection.IsOk() && currentSelection.GetID() == dvi.GetID())
                    {
                        // Selection no longer valid
                        currentSelection = wxDataViewItem(nullptr);
                    }
                }
                sortOnNextTimerInterval = true;
            }
            else
            {
                if (isHighlightUpdated || reportData->isPendingUpdate)
                {
                    if (reportData->isVisible)
                    {
                        if (reportData->isPendingUpdate)
                        {
                            contentChanged = true;
                            reportData->cellTextsStale = true;
                        }
                        reportData->isPendingUpdate = false;

                        wxDataViewItem dvi(reportData);
                        itemsChanged.Add(dvi);
                    }
                }
            }
        }
            
        if (itemsChanged.size() > 0)
        {
            setColumnAutosize_(false);
            ItemsChanged(itemsChanged);
        }
        
        if (contentChanged || columnsNeedWidthCheck_ || columnsNeedAutosize_)
        {
#if defined(__APPLE__) || defined(WIN32)
            // Refitting measures every row of every column, so only do it when the
            // widest text in some column has actually changed.
            bool refitAll = columnsNeedAutosize_;
            bool refit = maxTextWidthsChanged_() || refitAll;
#else
            // GTK sizes autosized columns itself; there's nothing to refit.
            bool refit = false;
#endif // defined(__APPLE__) || defined(WIN32)

            columnsNeedAutosize_ = false;
            columnsNeedWidthCheck_ = false;
            if (refit)
            {
#if defined(WIN32)
                // Only auto-resize columns on Windows due to known rendering bugs. Trying to do so on other
                // platforms causes excessive CPU usage for no benefit.
                parent_->autosizeColumns();
#elif defined(__APPLE__)
                if (refitAll)
                {
                    setColumnAutosize_(true);
                }
                else
                {
                    refitChangedColumns_();
                }
#else
                setColumnAutosize_(true);
#endif // defined(WIN32)
            }
        }
    };
    fnQueue_.push_back(std::move(handler));
    parent_->CallAfter(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::execQueuedAction_, this));
}

void FreeDVReporterDialog::OnTimer(wxTimerEvent& event)
{
#if !defined(WIN32)
    // Keep Last TX at least as wide as Last Update's actual current width --
    // both show the same date/time format, but Last TX is frequently still
    // empty for every row when the dialog first opens (many spotted
    // stations haven't transmitted yet this session), so its own autosize
    // alone leaves it too narrow until real content exists. Checked here
    // (a timer that's already running continuously) rather than once at
    // construction time, since neither column's real autosized width is
    // known reliably that early -- the dialog isn't shown yet and no real
    // spot data has arrived, so querying GetWidth() then only captures a
    // premature, header-only value for both columns instead of Last
    // Update's genuine one.
    auto lastUpdateWidth = getColumnForModelColId_(LAST_UPDATE_DATE_COL)->GetWidth();
    auto lastTxCol = getColumnForModelColId_(LAST_TX_DATE_COL);
    const auto& widths = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnWidths.get();
    if ((widths.size() <= LAST_TX_DATE_COL || widths[LAST_TX_DATE_COL] <= 0) &&
        lastTxCol->GetWidth() < lastUpdateWidth)
    {
        lastTxCol->SetWidth(lastUpdateWidth);
    }
#endif

    FreeDVReporterDataModel* model = (FreeDVReporterDataModel*)spotsDataModel_.get();
    if (event.GetTimer().GetId() == m_highlightClearTimer->GetId())
    {
        model->updateHighlights();
        RefreshMap();
    }
    else if (event.GetTimer().GetId() == m_deleteTimer->GetId())
    {
        model->deallocateRemovedItems();
    }
    else
    {
        if (model->sortOnNextTimerInterval)
        {
            model->triggerResort();
            model->sortOnNextTimerInterval = false;
        }
    }
}

void FreeDVReporterDialog::OnFilterTrackingEnable(wxCommandEvent&)
{
    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFrequency
        = m_trackFrequency->GetValue();
    
    m_trackFreqBand->Enable(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFrequency);
    m_trackExactFreq->Enable(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFrequency);
    
    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFreqBand =
        m_trackFreqBand->GetValue();
    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksExactFreq =
        m_trackExactFreq->GetValue();
    
    FilterFrequency freq;
    if (wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFrequency)
    {
        freq = 
            getFilterForFrequency_(wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency);
    }
    else
    {
        freq = 
            (FilterFrequency)wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilter.get();
    }

    setBandFilter(freq);

    // Defer deselection until after UI updates
    CallAfter([this]() { DeselectItem(); });
}

void FreeDVReporterDialog::OnItemDoubleClick(wxDataViewEvent& event)
{
    if (!event.GetItem().IsOk()) return;
    auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    if (model->isLocalStation(event.GetItem())) return;
    const auto reportedMode = NormalizeReporterModem(model->getTxMode(event.GetItem()).ToStdString());
    const char* modem = nullptr;
    for (const auto* supported : FreeDVInterface::Modes)
        if (reportedMode == supported)
        {
            modem = supported;
            break;
        }
#ifdef HORIZON_NBTV
    if (!modem && reportedMode == "NBEETV" && VoiceImage::available())
        modem = VoiceImage::Mode;
#endif
    wxGetApp().frame->TuneReporterStation(model->getFrequency(event.GetItem()), modem);
}

int FreeDVReporterDialog::ReportReceivedFrom(const wxString& callsign, const wxString& ownCallsign,
    uint64_t frequency) const
{
    auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    return model ? model->ReportReceivedFrom(callsign, ownCallsign, frequency) : ILogger::UNKNOWN_SNR;
}

void FreeDVReporterDialog::AdjustToolTip(wxMouseEvent&)
{
    const wxPoint pt = wxGetMousePosition();
    const auto position = m_listSpots->ScreenToClient(pt);
    wxRect rect;
    wxDataViewItem item;
    wxDataViewColumn* col;
    m_listSpots->HitTest(position, item, col);
    if (item.IsOk() && col && IsActive())
    {
        // Linux workaround to avoid inadvertent selections.
        isSelectionPossible_ = true;

        // Show popup corresponding to the full message.
        FreeDVReporterDataModel* model = (FreeDVReporterDataModel*)spotsDataModel_.get();
        tempUserMessage_ = wxT("");
        tempCallsign_ = wxT("");
    
        if (col->GetModelColumn() == USER_MESSAGE_COL)
        {
            tempUserMessage_ = model->getUserMessage(item);
            rect = m_listSpots->GetItemRect(item, col);
#if wxCHECK_VERSION(3,3,2)
            if (IsActive() && !tipWindow_ && tempUserMessage_ != wxT(""))
#else
            if (IsActive() && tipWindow_ == nullptr && tempUserMessage_ != wxT(""))
#endif  // wxCHECK_VERSION(3,3,2)
            {
                // Use screen coordinates to determine bounds.
                auto pos = rect.GetPosition();
                rect.SetPosition(ClientToScreen(pos));

#if wxCHECK_VERSION(3,3,2)
                tipWindow_ = wxTipWindow::New(m_listSpots, tempUserMessage_, 1000, &rect);
#else
                tipWindow_ = new wxTipWindow(m_listSpots, tempUserMessage_, 1000, &tipWindow_, &rect);
#endif // wxCHECK_VERSION(3,3,2)
                
                tipWindow_->Connect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(FreeDVReporterDialog::OnRightClickSpotsList), NULL, this);
                tipWindow_->Connect(wxEVT_RIGHT_DOWN, wxMouseEventHandler(FreeDVReporterDialog::SkipMouseEvent), NULL, this);
                tipWindow_->Connect(wxEVT_LEFT_DOWN, wxMouseEventHandler(FreeDVReporterDialog::OnLeftClickTooltip), NULL, this);
                tipWindow_->Connect(wxEVT_MOUSEWHEEL, wxMouseEventHandler(FreeDVReporterDialog::OnMouseWheelTooltip), NULL, this);
            
                // Make sure we actually override behavior of needed events inside the tooltip.
                for (auto& child : tipWindow_->GetChildren())
                {
                    child->Connect(wxEVT_RIGHT_DOWN, wxMouseEventHandler(FreeDVReporterDialog::SkipMouseEvent), NULL, this);
                    child->Connect(wxEVT_CONTEXT_MENU, wxContextMenuEventHandler(FreeDVReporterDialog::OnRightClickSpotsList), NULL, this);
                    child->Connect(wxEVT_LEFT_DOWN, wxMouseEventHandler(FreeDVReporterDialog::OnLeftClickTooltip), NULL, this);
                    child->Connect(wxEVT_MOUSEWHEEL, wxMouseEventHandler(FreeDVReporterDialog::OnMouseWheelTooltip), NULL, this);
                }
            }
        }
        else if (col->GetModelColumn() == DXCC_COL)
        {
            m_listSpots->SetToolTip(HorizonDxcc::Description(model->getCallsign(item)));
        }
        else if (col->GetModelColumn() == CALLSIGN_COL)
        {
            tempCallsign_ = model->getCallsign(item);
            wxVariant lastTx;
            model->GetValue(lastTx, item, LAST_TX_DATE_COL);
            const auto tip = lastTx.IsType("string") && !lastTx.GetString().empty()
                ? tempCallsign_ + "  |  " + _("Last TX") + "  " + lastTx.GetString()
                : tempCallsign_;
            if (m_listSpots->GetToolTipText() != tip) m_listSpots->SetToolTip(tip);
        }
        else
        {
            const auto column = col->GetModelColumn();
            wxString tip;
            if (column == LAST_RX_CALLSIGN_COL)
            {
                tempCallsign_ = model->getRxCallsign(item);
                tip = tempCallsign_;
            }
            else if (column == LAST_TX_DATE_COL || column == LAST_UPDATE_DATE_COL || column == VERSION_COL)
            {
                wxVariant value;
                model->GetValue(value, item, column);
                if (value.IsType("string")) tip = value.GetString();
            }
            if (m_listSpots->GetToolTipText() != tip) m_listSpots->SetToolTip(tip);
        }
    }
    else
    {
        tempUserMessage_ = wxT("");
        tempCallsign_ = wxT("");
        if (m_listSpots->GetToolTip()) m_listSpots->UnsetToolTip();
    }
}

void FreeDVReporterDialog::OnRightClickSpotsList(wxContextMenuEvent&)
{
    wxDataViewEvent contextEvent;
    OnItemRightClick(contextEvent);
}

void FreeDVReporterDialog::SkipMouseEvent(wxMouseEvent&)
{
    wxDataViewEvent contextEvent;
    OnItemRightClick(contextEvent);
}

void FreeDVReporterDialog::OnMouseWheelTooltip(wxMouseEvent& event)
{
    if (tipWindow_)
    {
        tipWindow_->Close();
    }

    event.Skip();
}

void FreeDVReporterDialog::OnLeftClickTooltip(wxMouseEvent& event)
{
    // Ensure that item is selected after tooltip closes
    CallAfter([this]() {
        const wxPoint pt = wxGetMousePosition();
        int mouseX = pt.x - m_listSpots->GetScreenPosition().x;
        int mouseY = pt.y - m_listSpots->GetScreenPosition().y;
    
        wxDataViewItem item;
        wxDataViewColumn* col;
        m_listSpots->HitTest(wxPoint(mouseX, mouseY), item, col);
        if (item.IsOk() && IsActive())
        {
            m_listSpots->Select(item);
        }
    });
    
    // Allow tip window to handle event
    event.Skip();
}

void FreeDVReporterDialog::OnSetFocus(wxFocusEvent& event)
{
    // Only select the item under the mouse if the focus came from clicking
    // on it, not from e.g. the window being brought to the front or a
    // tooltip closing while the mouse happens to be over the list.
    if (!wxGetMouseState().ButtonIsDown(wxMOUSE_BTN_ANY))
    {
        event.Skip();
        return;
    }

    CallAfter([this]() {
        const wxPoint pt = wxGetMousePosition();
        int mouseX = pt.x - m_listSpots->GetScreenPosition().x;
        int mouseY = pt.y - m_listSpots->GetScreenPosition().y;

        wxDataViewItem item;
        wxDataViewColumn* col;
        m_listSpots->HitTest(wxPoint(mouseX, mouseY), item, col);
        if (item.IsOk())
        {
            m_listSpots->Select(item);
        }
    });
    
    event.Skip();
}

void FreeDVReporterDialog::OnColumnReordered(wxDataViewEvent&)
{
    // Preserve new column ordering
    // Note: Windows uses the same indices for model column and GetColumn()
    // so we need to use an alternate implementation for that platform.
#if defined(WIN32)
    CallAfter([this]() {
        std::vector<int> newColPositions;
        std::stringstream ss;
        auto headerCtrl = m_listSpots->GenericGetHeader();
        wxArrayInt wxColumnOrder = headerCtrl->GetColumnsOrder();
        for (unsigned int index = 0; index < wxColumnOrder.GetCount(); index++)
        {
            auto col = wxColumnOrder.Item(index);
            if (col < NUM_COLS)
            {
                newColPositions.push_back(col);
                ss << col << " ";
            }
        }

        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnOrder = newColPositions;
        log_info("New column ordering: %s", ss.str().c_str());
    });
#else
    // Walk every column actually present (not just the first NUM_COLS
    // positions) and keep only real model columns -- nothing pins the
    // trailing sentinel spacer column (model ID RIGHTMOST_COL, added purely
    // to soak up leftover header width) to the last visual position during a
    // drag reorder, so it can end up among the first NUM_COLS positions.
    // Assuming it never would silently dropped a real column off the end of
    // the saved order and persisted the sentinel's ID in its place instead --
    // the source of a "new empty column" appearing after reordering.
    std::stringstream ss;
    std::vector<int> newColPositions;
    for (unsigned int index = 0; index < m_listSpots->GetColumnCount(); index++)
    {
        auto dvc = m_listSpots->GetColumn(index);
        auto modelCol = dvc->GetModelColumn();
        if (modelCol < (unsigned int)NUM_COLS)
        {
            newColPositions.push_back(modelCol);
            ss << modelCol << " ";
        }
    }

    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnOrder = newColPositions;
    log_info("New column ordering: %s", ss.str().c_str());
#endif // defined(WIN32)
}

void FreeDVReporterDialog::saveColumnFilters_()
{
    FreeDVReporterDataModel* model = static_cast<FreeDVReporterDataModel*>(m_listSpots->GetModel());

    std::vector<int> ops(NUM_COLS, FreeDVReporterDialog::FILTER_NONE);
    std::vector<wxString> vals(NUM_COLS, "");

    for (int col = 0; col < NUM_COLS; col++)
    {
        int op;
        wxString val;
        if (model->getColumnFilter(col, op, val))
        {
            ops[col] = op;
            vals[col] = val;
        }
    }

    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnFilterOperators = ops;
    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnFilterValues = vals;
}

void FreeDVReporterDialog::updateColumnFilterIndicators_()
{
    FreeDVReporterDataModel* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    if (!model) return;

    for (int col = 0; col < NUM_COLS; col++)
    {
        wxDataViewColumn* colObj = nullptr;
        for (unsigned int index = 0; index < m_listSpots->GetColumnCount(); index++)
        {
            auto c = m_listSpots->GetColumn(index);
            if (c && (int)c->GetModelColumn() == col)
            {
                colObj = c;
                break;
            }
        }
        if (!colObj) continue;

        int op;
        wxString val;
        bool hasFilter = model->getColumnFilter(col, op, val);

        const auto icon = ReporterColumnIcon(col, hasFilter);
        if (icon.IsOk())
        {
            colObj->SetBitmap(icon);
            colObj->SetTitle(colObj->IsSortKey() ? ReporterSortGlyph(col) : wxString());
        }
        else colObj->SetTitle(ReporterColumnName(col) + (hasFilter ? " *" : ""));
    }
}

void FreeDVReporterDialog::OnColumnHeaderRightClick(wxDataViewEvent& event)
{
    auto col = event.GetDataViewColumn();
    if (col == nullptr) { event.Skip(); return; }

    int modelCol = (int)col->GetModelColumn();
    if (modelCol >= NUM_COLS) { event.Skip(); return; }

    FreeDVReporterDataModel* model = static_cast<FreeDVReporterDataModel*>(m_listSpots->GetModel());

    int currentOp = FreeDVReporterDialog::FILTER_NONE;
    wxString currentVal;
    bool hasFilter = model->getColumnFilter(modelCol, currentOp, currentVal);

    wxMenu menu;

    static const struct {
        ColumnFilterOperator op;
        const char* label;
    } opItems[] = {
        {FILTER_GTE, wxTRANSLATE(">= (Greater or equal to)")},
        {FILTER_GT,  wxTRANSLATE(">  (Greater than)")},
        {FILTER_EQ,  wxTRANSLATE("=  (Equal to)")},
        {FILTER_NEQ, wxTRANSLATE("!= (Not equal to)")},
        {FILTER_LT,  wxTRANSLATE("<  (Less than)")},
        {FILTER_LTE, wxTRANSLATE("<= (Less or equal to)")},
    };

    for (auto& opItem : opItems)
    {
        auto menuItem = menu.Append(wxID_ANY, wxGetTranslation(opItem.label), wxEmptyString, wxITEM_CHECK);
        if (hasFilter && currentOp == opItem.op)
        {
            menuItem->Check(true);
        }
        ColumnFilterOperator op = opItem.op;
        menu.Bind(wxEVT_MENU, [this, modelCol, op, currentVal](wxCommandEvent&) {
            wxTextEntryDialog dlg(this, _("Enter value for column filter:"),
                _("Set Column Filter"), currentVal);
            if (dlg.ShowModal() == wxID_OK)
            {
                FreeDVReporterDataModel* m = static_cast<FreeDVReporterDataModel*>(m_listSpots->GetModel());
                m->setColumnFilter(modelCol, op, dlg.GetValue());
                saveColumnFilters_();
                updateColumnFilterIndicators_();
                updateFilterStatus_();
                m->refreshAllRows();
            }
        }, menuItem->GetId());
    }

    menu.AppendSeparator();
    auto clearItem = menu.Append(wxID_ANY, _("Clear Column Filter"));
    clearItem->Enable(hasFilter);
    menu.Bind(wxEVT_MENU, [this, modelCol](wxCommandEvent&) {
        FreeDVReporterDataModel* m = static_cast<FreeDVReporterDataModel*>(m_listSpots->GetModel());
        m->clearColumnFilter(modelCol);
        saveColumnFilters_();
        updateColumnFilterIndicators_();
        updateFilterStatus_();
        m->refreshAllRows();
    }, clearItem->GetId());

    ShowPopupMenu(m_listSpots, &menu);
    event.Skip();
}

void FreeDVReporterDialog::OnColumnClick(wxDataViewEvent& event)
{
    DeselectItem();
    event.Skip();

#if 0
    auto col = event.GetDataViewColumn();
    if (col != nullptr)
    {
        if (col->IsSortKey() && !col->IsSortOrderAscending())
        {
            col->UnsetAsSortKey();
        }
        else if (!col->IsSortKey())
        {
            col->SetSortOrder(true);
        }
        else
        {
            col->SetSortOrder(false);
        }
        event.StopPropagation();
    }
#endif // 0
}

void FreeDVReporterDialog::OpenCallsignSearch()
{
#if defined(WIN32)
    if (!callsignSearch_->IsShown()) callsignSearchScroll_ = m_listSpots->GetViewStart();
#endif
    callsignSearch_->Show();
    callsignSearch_->GetParent()->Layout();
    Layout();
    callsignSearch_->SetFocus();
    callsignSearch_->SelectAll();
}

bool FreeDVReporterDialog::CloseCallsignSearch()
{
    if (!callsignSearch_->IsShown()) return false;
    callsignSearch_->SetValue({});
    callsignSearch_->Hide();
    callsignSearch_->GetParent()->Layout();
    Layout();
#if defined(WIN32)
    m_listSpots->Scroll(callsignSearchScroll_);
#endif
    m_listSpots->SetFocus();
    return true;
}

void FreeDVReporterDialog::AddFavoriteActions(wxMenu& menu, const wxString& call)
{
    const auto key = FavoriteConfigKey(call);
    const bool favorite = pConfig->ReadBool(key + "Enabled", false);
    auto* follow = menu.AppendCheckItem(wxID_ANY, _("Favorite station"));
    follow->Check(favorite);
    auto* alert = menu.AppendCheckItem(wxID_ANY, _("Notify when this station transmits on my frequency"));
    alert->Check(pConfig->ReadBool(key + "Alert", false));
    menu.Bind(wxEVT_MENU, [this, key](wxCommandEvent& event) {
        pConfig->Write(key + "Enabled", event.IsChecked());
        if (!event.IsChecked()) pConfig->DeleteEntry(key + "Alert");
        pConfig->Flush();
        spotsDataModel_->Resort();
        m_listSpots->Refresh();
    }, follow->GetId());
    menu.Bind(wxEVT_MENU, [this, key](wxCommandEvent& event) {
        if (event.IsChecked()) pConfig->Write(key + "Enabled", true);
        pConfig->Write(key + "Alert", event.IsChecked());
        pConfig->Flush();
        m_listSpots->Refresh();
    }, alert->GetId());
}

void FreeDVReporterDialog::NotifyFavoriteTx(const wxString& call, uint64_t frequency)
{
    auto& reporting = wxGetApp().appConfiguration.reportingConfiguration;
    if (!sameDisplayedFrequency(frequency, reporting.reportingFrequency.get()) ||
        call.empty() || call.CmpNoCase(reporting.reportingCallsign.get()) == 0)
        return;
    const auto key = FavoriteConfigKey(call);
    if (!pConfig->ReadBool(key + "Enabled", false) || !pConfig->ReadBool(key + "Alert", false))
        return;
    wxNotificationMessage alert(_("Favorite station on air"),
        wxString::Format(_("%s is transmitting on %.4f MHz."), call, frequency / 1e6),
        wxGetTopLevelParent(this));
    alert.Show(5);
}

void FreeDVReporterDialog::OnItemRightClick(wxDataViewEvent& event)
{
    if (static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get())->isLocalStation(event.GetItem())) return;
    // Make sure item's deselected as it should only be selected on
    // left-click.
    DeselectItem();

    if (tipWindow_ != nullptr)
    {
        tipWindow_->Close();
        tipWindow_ = nullptr;
    }

    // Only show the popup if we're already hovering over a message or callsign.
    const wxPoint pt = wxGetMousePosition();
    int mouseX = pt.x - m_listSpots->GetScreenPosition().x;
    int mouseY = pt.y - m_listSpots->GetScreenPosition().y;
    
    if (tempUserMessage_ != wxT(""))
    {
        // 170 here has been determined via experimentation to avoid an issue 
        // on some KDE installations where the popup menu immediately closes after
        // right-clicking. This in effect causes the popup to open to the left of
        // the mouse pointer.
        ShowPopupMenu(m_listSpots, spotsPopupMenu_, wxPoint(mouseX - 170, mouseY));
    }
    else if (event.GetItem().IsOk() || !tempCallsign_.empty())
    {
        auto item = event.GetItem();
        auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
        if (tempCallsign_.empty()) tempCallsign_ = model->getCallsign(item);
        if (tempCallsign_.empty()) return;
        wxMenu menu;
        AddFavoriteActions(menu, tempCallsign_);
        menu.AppendSeparator();
        for (const auto* entry : callsignPopupMenu_->GetMenuItems())
        {
            const int id = entry->GetId();
            menu.Append(id, entry->GetItemLabel());
            menu.Bind(wxEVT_MENU, [this](wxCommandEvent& action) {
                callsignPopupMenu_->ProcessEvent(action);
            }, id);
        }
        ShowPopupMenu(m_listSpots, &menu, wxPoint(mouseX, mouseY));
    }
}

void FreeDVReporterDialog::OnCopyUserMessage(wxCommandEvent&)
{
    if (wxTheClipboard->Open())
    {
        // This data objects are held by the clipboard,
        // so do not delete them in the app.
        wxTheClipboard->SetData( new wxTextDataObject(tempUserMessage_) );
        wxTheClipboard->Close();
    }
    DeselectItem();
}

void FreeDVReporterDialog::OnQRZLookup(wxCommandEvent&)
{
    if (tempCallsign_ != wxT(""))
    {
        LaunchBrowser(wxString::Format("https://www.qrz.com/db/%s", tempCallsign_));
    }
}

void FreeDVReporterDialog::OnHamQTHLookup(wxCommandEvent&)
{
    if (tempCallsign_ != wxT(""))
    {
        LaunchBrowser(wxString::Format("https://www.hamqth.com/%s", tempCallsign_));
    }
}

void FreeDVReporterDialog::OnHamCallLookup(wxCommandEvent&)
{
    if (tempCallsign_ != wxT(""))
    {
        LaunchBrowser(wxString::Format("https://hamcall.net/call?callsign=%s", tempCallsign_));
    }
}

// The characters in a string, whole: on Windows, wxString holds UTF-16, in
// which those beyond U+FFFF (such as the ones flags are made of) each take
// two places.
static std::u32string ToCodePoints_(const wxString& str)
{
    const std::wstring& wide = str.ToStdWstring();
    std::u32string result;
    for (size_t i = 0; i < wide.size(); i++)
    {
        char32_t chr = (char32_t)wide[i];
        if (sizeof(wchar_t) == 2 && chr >= 0xD800 && chr <= 0xDBFF && i + 1 < wide.size() &&
            wide[i + 1] >= 0xDC00 && wide[i + 1] <= 0xDFFF)
        {
            chr = 0x10000 + ((chr - 0xD800) << 10) + ((char32_t)wide[i + 1] - 0xDC00);
            i++;
        }
        result += chr;
    }
    return result;
}

static wxString FromCodePoints_(const std::u32string& text)
{
    std::wstring wide;
    for (char32_t chr : text)
    {
        if (sizeof(wchar_t) == 2 && chr >= 0x10000)
        {
            chr -= 0x10000;
            wide += (wchar_t)(0xD800 + (chr >> 10));
            wide += (wchar_t)(0xDC00 + (chr & 0x3FF));
        }
        else
        {
            wide += (wchar_t)chr;
        }
    }
    return wxString(wide);
}

void FreeDVReporterDialog::OnStatusTextChange(wxCommandEvent&)
{
    auto statusMsg = m_statusMessage->GetValue();
    long insertPoint = m_statusMessage->GetInsertionPoint();

    log_debug("Status message currently %s", (const char*)statusMsg.ToUTF8());

    // Linux workaround: it's possible for some emoji flags to backspace
    // and not fully remove the flag. This logic scans the current value
    // of statusMsg for the appropriate Unicode sequence 
    // (U+1F3F4 + ... + U+E007F). If the beginning character is there
    // but not the end character, the intermediate tag characters are
    // removed along with the beginng.
    //
    // Note: it still takes a couple of backspaces before the delete process
    // begins so this is not a full workaround. Still, this significantly
    // reduces the number of times one must backspace in order to completely
    // remove the flag.
    std::u32string text = ToCodePoints_(statusMsg);
    bool changed = false;
    size_t index = 0;
    while (index < text.size())
    {
        char32_t chr = text[index];
        if (chr == 0x1F3F4)
        {
            log_debug("Found start char at index %d", (int)index);
            auto endIndex = index + 1;
            bool foundEnd = false;
            while (endIndex < text.size())
            {
                auto endChar = text[endIndex];
                if (endChar == 0xE007F)
                {
                    foundEnd = true;
                    break;
                }
                else if (!(endChar >= 0xE0061 && endChar <= 0xE007A))
                {
                    // Not lowercase tag characters; missing end character.
                    endIndex--;
                    break;
                }
                endIndex++;
            }
            log_debug("Found end at %d", (int)endIndex);

            if (!foundEnd && endIndex != index)
            {
                // Strip tag characters and beginning
                text.erase(index, endIndex + 1 - index);
                changed = true;
                // (Where the control counts positions in the same units as
                // wxString does.)
                insertPoint = FromCodePoints_(text.substr(0, index)).length();
                log_debug("status msg is now %s", (const char*)FromCodePoints_(text).ToUTF8());
                continue;
            }
            else
            {
                index = endIndex;
            }
        }
        else if (chr >= 0xE0000 && chr <= 0xE007F)
        {
            // Remove any stray tag characters that might still remain.
            text.erase(index, 1);
            changed = true;
            continue;
        }

        index++;
    }

    if (changed)
    {
        m_statusMessage->SetValue(FromCodePoints_(text));

        // Reset cursor position to end of new character
        m_statusMessage->SetInsertionPoint(insertPoint);
    }
}

void FreeDVReporterDialog::OnStatusTextSend(wxCommandEvent&)
{
    auto statusMsg = m_statusMessage->GetValue(); 

    FreeDVReporterDataModel* model = (FreeDVReporterDataModel*)spotsDataModel_.get();
    model->updateMessage(statusMsg);

    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterStatusText = statusMsg;

    // If already on the list, re-insert so wxLB_SORT keeps it in place.
    auto popup = getMsgPopup();
    auto location = popup->FindString(statusMsg, true);
    if (location >= 0)
    {
        popup->Delete(location);
        popup->Append(statusMsg);
        popup->SetSelection(popup->FindString(statusMsg, true));

        // Preserve current state of the MRU list.
        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->clear();
        for (unsigned int index = 0; index < popup->GetCount(); index++)
        {
            wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->push_back(popup->GetString(index));
        }
    }

    DeselectItem();
}

void FreeDVReporterDialog::OnStatusTextSendContextMenu(wxContextMenuEvent&)
{
    DeselectItem();
    auto popup = getMsgPopup();
    auto statusMsg = m_statusMessage->GetValue();
    bool canSave = !statusMsg.IsEmpty()
                   && popup->FindString(statusMsg, true) == wxNOT_FOUND
                   && (int)popup->GetCount() < STATUS_MESSAGE_MRU_MAX_SIZE;
    setPopupMenu_->Enable(setSaveMenuItem_->GetId(), canSave);
    setPopupMenu_->Enable(saveMenuItem_->GetId(), canSave);
    ShowPopupMenu(m_buttonSend, setPopupMenu_);
}

void FreeDVReporterDialog::OnStatusTextSendAndSaveMessage(wxCommandEvent& event)
{
    OnStatusTextSend(event);
    OnStatusTextSaveMessage(event);
}

void FreeDVReporterDialog::OnStatusTextSaveMessage(wxCommandEvent&)
{
    auto statusMsg = m_statusMessage->GetValue();
    if (statusMsg.size() > 0)
    {
        auto popup = getMsgPopup();
        auto location = popup->FindString(statusMsg, true);
        if (location >= 0)
        {
            // Don't save if already in the list.
            return;
        }
        popup->Append(statusMsg);
        popup->SetSelection(popup->FindString(statusMsg, true));

        // Preserve current state of the MRU list.
        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->clear();
        for (unsigned int index = 0; index < popup->GetCount(); index++)
        {
            wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->push_back(popup->GetString(index));
        }
    }
}

void FreeDVReporterDialog::OnStatusTextClear(wxCommandEvent&)
{
    FreeDVReporterDataModel* model = (FreeDVReporterDataModel*)spotsDataModel_.get();
    model->updateMessage("");

    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterStatusText = "";
    m_statusMessage->SetValue("");

    DeselectItem();
}

void FreeDVReporterDialog::OnStatusTextClearContextMenu(wxContextMenuEvent&)
{
    ShowPopupMenu(m_buttonClear, clearPopupMenu_);
}

void FreeDVReporterDialog::OnStatusTextClearSelected(wxCommandEvent&)
{
    auto statusMsg = m_statusMessage->GetValue();
    if (statusMsg.size() > 0)
    {
        auto popup = getMsgPopup();
        auto location = popup->FindString(statusMsg, true);
        if (location >= 0)
        {
            popup->Delete(location);
        }

        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->clear();
        for (unsigned int index = 0; index < popup->GetCount(); index++)
        {
            wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->push_back(popup->GetString(index));
        }
    }
}

void FreeDVReporterDialog::OnStatusTextClearAll(wxCommandEvent&)
{
    getMsgPopup()->Clear();
    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->clear();
}

wxListBox* FreeDVReporterDialog::getMsgPopup() const
{
    auto ctrl = m_statusMessage->GetPopupControl();
    return ctrl ? static_cast<wxListBox*>(ctrl->GetControl()) : nullptr;
}

void FreeDVReporterDialog::ShowMsgItemContextMenu(int itemIdx)
{
    contextMenuSelectedIndex_ = itemIdx;
    msgItemPopupMenu_->Enable(addMsgMenuItem_->GetId(),
        getMsgPopup()->GetCount() < STATUS_MESSAGE_MRU_MAX_SIZE);
    ShowPopupMenu(m_statusMessage, msgItemPopupMenu_);
}

void FreeDVReporterDialog::OnStatusMessageContextMenuEdit(wxCommandEvent&)
{
    auto popup = getMsgPopup();
    if (contextMenuSelectedIndex_ == wxNOT_FOUND ||
        contextMenuSelectedIndex_ >= (int)popup->GetCount())
    {
        return;
    }

    auto oldText = popup->GetString(contextMenuSelectedIndex_);
    wxTextEntryDialog dlg(this, _("Edit the saved message:"), _("Edit Message"), oldText);
    long savedW = wxGetApp().appConfiguration.msgEditDialogWidth;
    if (savedW > 0)
        dlg.SetSize(wxSize(savedW, dlg.GetSize().GetHeight()));
    if (dlg.ShowModal() != wxID_OK)
        return;
    wxGetApp().appConfiguration.msgEditDialogWidth = dlg.GetSize().GetWidth();

    auto newText = dlg.GetValue().Trim();
    if (newText.IsEmpty() || newText == oldText)
        return;

    // If the edited item is currently shown in the text field, update it.
    if (m_statusMessage->GetValue() == oldText)
        m_statusMessage->SetValue(newText);

    popup->Delete(contextMenuSelectedIndex_);
    popup->Append(newText);
    contextMenuSelectedIndex_ = wxNOT_FOUND;

    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->clear();
    for (unsigned int index = 0; index < popup->GetCount(); index++)
    {
        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->push_back(popup->GetString(index));
    }
    wxGetApp().appConfiguration.save(pConfig);
}

void FreeDVReporterDialog::OnStatusMessageContextMenuDelete(wxCommandEvent&)
{
    auto popup = getMsgPopup();
    if (contextMenuSelectedIndex_ == wxNOT_FOUND ||
        contextMenuSelectedIndex_ >= (int)popup->GetCount())
    {
        return;
    }

    popup->Delete(contextMenuSelectedIndex_);
    contextMenuSelectedIndex_ = wxNOT_FOUND;

    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->clear();
    for (unsigned int index = 0; index < popup->GetCount(); index++)
    {
        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->push_back(popup->GetString(index));
    }
    wxGetApp().appConfiguration.save(pConfig);
}

void FreeDVReporterDialog::OnStatusMessageContextMenuAdd(wxCommandEvent&)
{
    wxTextEntryDialog dlg(this, _("Enter new message:"), _("Add Message"), wxEmptyString);
    long savedW = wxGetApp().appConfiguration.msgEditDialogWidth;
    if (savedW > 0)
        dlg.SetSize(wxSize(savedW, dlg.GetSize().GetHeight()));
    if (dlg.ShowModal() != wxID_OK)
        return;
    wxGetApp().appConfiguration.msgEditDialogWidth = dlg.GetSize().GetWidth();

    auto newText = dlg.GetValue().Trim();
    if (newText.IsEmpty())
        return;

    auto popup = getMsgPopup();
    if (popup->FindString(newText, true) != wxNOT_FOUND)
        return; // already in the list

    popup->Append(newText);

    wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->clear();
    for (unsigned int index = 0; index < popup->GetCount(); index++)
    {
        wxGetApp().appConfiguration.reportingConfiguration.freedvReporterRecentStatusTexts->push_back(popup->GetString(index));
    }
    wxGetApp().appConfiguration.save(pConfig);
}

void FreeDVReporterDialog::refreshQSYButtonState()
{
    FreeDVReporterDataModel* model = (FreeDVReporterDataModel*)spotsDataModel_.get();

    // Update filter if the frequency's changed.
    if (wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFrequency)
    {
        FilterFrequency freq = 
            getFilterForFrequency_(wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency);
        
        if (model->getCurrentBandFilter() != freq || wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksExactFreq)
        {
            setBandFilter(freq);
        }
    }
    
    bool enabled = false;
    auto selected = m_listSpots->GetSelection();
    if (model->canRequestQSY(selected))
    {
        auto selectedCallsign = model->getCallsign(selected);
    
        if (model->isValidForReporting() &&
            selectedCallsign != wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign && 
            wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency > 0 &&
            freedvInterface.isRunning())
        {
            uint64_t theirFreq = model->getFrequency(selected);
            enabled = theirFreq != wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency;
        }
    }
    
    m_buttonSendQSY->Enable(enabled);
}

void FreeDVReporterDialog::OpenStationRegion()
{
    if (openRegion_) openRegion_();
}

void FreeDVReporterDialog::setBandFilter(FilterFrequency freq)
{
    if (freq < BAND_ALL || freq > BAND_OTHER) freq = BAND_ALL;
    auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    model->setBandFilter(freq);
    for (size_t i = 0; i < bandButtons_.size(); ++i)
    {
        const bool selected = i == static_cast<size_t>(freq);
        const auto bg = selected ? HorizonPalette::PttAmber : HorizonPalette::Well;
        auto* button = bandButtons_[i];
        if (button->GetValue() != selected) button->SetValue(selected);
        button->Enable(!m_trackFrequency->GetValue());
        if (button->GetBackgroundColour() == bg) continue;
        button->SetBackgroundColour(bg);
        button->SetForegroundColour(selected ? HorizonPalette::Banner : HorizonPalette::Text);
        button->Refresh();
    }

    // Update filter status in window
    updateFilterStatus_();
}

#if defined(WIN32)
void FreeDVReporterDialog::autosizeColumns()
{
    const auto* model = static_cast<FreeDVReporterDataModel*>(spotsDataModel_.get());
    const auto& widths = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnWidths.get();
    const int panelWidth = m_listSpots->GetClientSize().x;
    constexpr int versionCap = 218;
    for (int index = 0; index < NUM_COLS; ++index)
    {
        auto* column = getColumnForModelColId_(index);
        if (!column || column->IsHidden() || (static_cast<size_t>(index) < widths.size() && widths[index] > 0))
            continue;
        const int cap = index == USER_MESSAGE_COL ? std::clamp(panelWidth / 4, FromDIP(90), FromDIP(230)) :
            index == VERSION_COL ? FromDIP(versionCap) : FromDIP(260);
        // wxDataView reserves additional leading space in its first data column.
        const int padding = index == CALLSIGN_COL ? FromDIP(36) : FromDIP(16);
        const int width = std::max(column->GetMinWidth(), std::min(cap, model->getContentWidth(index) + padding));
        if (column->GetWidth() != width)
            column->SetWidth(width);
    }
}
#endif // defined(WIN32)

void FreeDVReporterDialog::FreeDVReporterDataModel::SetTransmittingOnly(bool enabled)
{
    transmittingOnly_ = enabled;
    setBandFilter(currentBandFilter_);
}

void FreeDVReporterDialog::FreeDVReporterDataModel::setBandFilter(FilterFrequency freq)
{
    filteredFrequency_ = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency;
    currentBandFilter_ = freq;

    refreshAllRows();
}

wxString FreeDVReporterDialog::FreeDVReporterDataModel::formatSnr_(float snr) const
{
    // SNRs are well under 1000, so there's no thousands separator to worry about.
    wxString result = wxString::Format(wxT("%.1f"), snr);
    if (decimalSeparator_ != wxT('.'))
    {
        result.Replace(wxT("."), wxString(decimalSeparator_));
    }
    return result;
}

wxString FreeDVReporterDialog::FreeDVReporterDataModel::makeValidTime_(std::string const& timeStr, wxDateTime& timeObj)
{
    wxRegEx& millisecondsRemoval = millisecondsRgx_;
    wxString tmp = timeStr;

    // ParseISOCombined() can't take the fraction of a second (the server
    // sends microseconds, and none at all when there are exactly zero), so
    // it's taken off here and its milliseconds added back once parsed.
    // Otherwise, e.g. stations that connected within the same second
    // can't be told apart when sorting.
    int milliseconds = 0;
    if (millisecondsRemoval.Matches(tmp))
    {
        wxString fraction = millisecondsRemoval.GetMatch(tmp); // e.g. ".123456"
        int digits = 0;
        for (size_t i = 1; i < fraction.length() && digits < 3 && wxIsdigit(fraction[i]); i++, digits++)
        {
            milliseconds = milliseconds * 10 + (int)(fraction[i].GetValue() - '0');
        }
        for (; digits < 3; digits++)
        {
            milliseconds *= 10;
        }
    }
    millisecondsRemoval.Replace(&tmp, parent_->EMPTY_STR);
    
    wxRegEx& timezoneRgx = timezoneRgx_;
    wxDateTime::TimeZone timeZone(0); // assume UTC by default
    if (timezoneRgx.Matches(tmp))
    {
        auto tzOffset = timezoneRgx.GetMatch(tmp, 1);
        auto hours = timezoneRgx.GetMatch(tmp, 2);
        auto minutes = timezoneRgx.GetMatch(tmp, 3);
        
        int tzMinutes = wxAtoi(hours) * 60;
        tzMinutes += wxAtoi(minutes);
        
        if (tzOffset == parent_->TZ_OFFSET_STR)
        {
            tzMinutes = -tzMinutes;
        }
        
        timezoneRgx.Replace(&tmp, parent_->EMPTY_STR);
        
        timeZone = wxDateTime::TimeZone(tzMinutes);
    }
    
    wxDateTime tmpDate(wxInvalidDateTime);
    if (tmpDate.ParseISOCombined(tmp))
    {
        tmpDate.MakeFromTimezone(timeZone);
        tmpDate += wxTimeSpan::Milliseconds(milliseconds);
        timeObj = tmpDate;
        if (wxGetApp().appConfiguration.reportingConfiguration.useUTCForReporting)
        {
            timeZone = wxDateTime::TimeZone(wxDateTime::TZ::UTC);
        }
        else
        {
            timeZone = wxDateTime::TimeZone(wxDateTime::TZ::Local);
        }

#if __APPLE__
        // Workaround for weird macOS bug preventing .Format from working properly when double-clicking
        // on the .app in Finder. Running the app from Terminal seems to work fine with .Format for 
        // some reason. O_o
        struct tm tmpTm;
        auto tmpDateTm = tmpDate.GetTm(timeZone);
        
        tmpTm.tm_sec = tmpDateTm.sec;
        tmpTm.tm_min = tmpDateTm.min;
        tmpTm.tm_hour = tmpDateTm.hour;
        tmpTm.tm_mday = tmpDateTm.mday;
        tmpTm.tm_mon = tmpDateTm.mon;
        tmpTm.tm_year = tmpDateTm.year - 1900;
        tmpTm.tm_wday = tmpDateTm.GetWeekDay();
        tmpTm.tm_yday = tmpDateTm.yday;
        tmpTm.tm_isdst = -1;
        
        char buf[4096];
#if wxCHECK_VERSION(3,2,0)
        wxString sysLocale = wxUILocale::GetCurrent().GetName();
        auto sysLocaleT = newlocale(LC_TIME_MASK, (const char*)sysLocale.ToUTF8(), NULL);
        if (sysLocaleT != nullptr)
        {
            strftime_l(buf, sizeof(buf), (const char*)parent_->TIME_FORMAT_STR.ToUTF8(), &tmpTm, sysLocaleT);
            freelocale(sysLocaleT);
        }
        else
#endif // wxCHECK_VERSION(3,2,0)
        {
            strftime(buf, sizeof(buf), (const char*)parent_->TIME_FORMAT_STR.ToUTF8(), &tmpTm);
        }
        return buf;
#else
        return tmpDate.Format(parent_->TIME_FORMAT_STR, timeZone);
#endif // __APPLE__
    }
    else
    {
        timeObj = wxDateTime(wxInvalidDateTime);
        return parent_->UNKNOWN_STR;
    }
}

void FreeDVReporterDialog::FreeDVReporterDataModel::execQueuedAction_()
{
    // This ensures that we handle server events in the order they're received.
    std::unique_lock<std::mutex> lk(fnQueueMtx_, std::defer_lock_t());
    lk.lock();
    auto size = fnQueue_.size();
    lk.unlock();

    while(size > 0)
    {
        lk.lock();
        auto handler = std::move(fnQueue_[0]);
        lk.unlock();

        handler.fn(handler);

        lk.lock();
        fnQueue_.pop_front();
        size = fnQueue_.size();
        lk.unlock();
    }
}

FreeDVReporterDialog::FilterFrequency FreeDVReporterDialog::getFilterForFrequency_(uint64_t freq)
{
    return GetFilterForFrequency(freq);
}

void FreeDVReporterDialog::FreeDVReporterDataModel::setColumnFilter(int col, int op, const wxString& val)
{
    if (col >= 0 && col < NUM_COLS)
    {
        columnFilterOperators_[col] = op;
        columnFilterValues_[col] = val;
    }
}

void FreeDVReporterDialog::FreeDVReporterDataModel::clearColumnFilter(int col)
{
    if (col >= 0 && col < NUM_COLS)
    {
        columnFilterOperators_[col] = FreeDVReporterDialog::FILTER_NONE;
        columnFilterValues_[col] = "";
    }
}

bool FreeDVReporterDialog::FreeDVReporterDataModel::getColumnFilter(int col, int& op, wxString& val) const
{
    if (col >= 0 && col < NUM_COLS && columnFilterOperators_[col] != FreeDVReporterDialog::FILTER_NONE)
    {
        op = columnFilterOperators_[col];
        val = columnFilterValues_[col];
        return true;
    }
    return false;
}

bool FreeDVReporterDialog::FreeDVReporterDataModel::isNumericColumn_(int col)
{
    return col == DISTANCE_COL || col == HEADING_COL || col == FREQUENCY_COL || col == SNR_COL;
}

wxString FreeDVReporterDialog::FreeDVReporterDataModel::getColumnDisplayValue_(ReporterData* data, int col) const
{
    switch (col)
    {
        case CALLSIGN_COL:       return data->callsign;
        case DXCC_COL:           return HorizonDxcc::Description(data->callsign);
        case GRID_SQUARE_COL:    return data->gridSquare;
        case DISTANCE_COL:       return data->distance;
        case HEADING_COL:        return data->heading;
        case VERSION_COL:        return data->version;
        case FREQUENCY_COL:      return data->freqString;
        case TX_MODE_COL:        return data->txMode;
        case STATUS_COL:         return data->status;
        case USER_MESSAGE_COL:   return data->userMessage;
        case LAST_TX_DATE_COL:   return data->lastTx;
        case LAST_RX_CALLSIGN_COL: return data->lastRxCallsign;
        case SNR_COL:            return data->snr;
        case LAST_UPDATE_DATE_COL: return data->lastUpdate;
        default:                 return "";
    }
}

bool FreeDVReporterDialog::FreeDVReporterDataModel::isFiltered_(ReporterData* data, bool filterSource)
{
    if (filterSource)
    {
        const bool visible = !data->hamDv ? showFreeDvTraffic_ :
            data->txMode == "Mondrian" ? showMondrianTraffic_ :
            (data->txMode == "PACE V1" || data->txMode == "Escher") ? showPaceEscherTraffic_ : showNoraTraffic_;
        if (!visible) return true;
    }
    if (localStation_.isVisible && data->callsign.CmpNoCase(localStation_.callsign) == 0)
        return true;
    if (!parent_->callsignQuery_.empty())
        return data->callsign.Upper().Find(parent_->callsignQuery_) == wxNOT_FOUND;

    bool isHidden = false;

    if (currentBandFilter_ != FilterFrequency::BAND_ALL)
    {
        auto freq = data->frequency;
        auto bandForFreq = parent_->getFilterForFrequency_(freq);

        isHidden =  
            (bandForFreq != currentBandFilter_) ||
            (wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksFrequency &&
                wxGetApp().appConfiguration.reportingConfiguration.freedvReporterBandFilterTracksExactFreq &&
                freq != filteredFrequency_);
    }

    isHidden = isHidden || (transmittingOnly_ && !data->transmitting);

    // If enabled, hide rows that exceed the max idle time.
    if (!isHidden && wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnableMaxIdleFilter)
    {
        // "Idle" is defined as someone who either:
        // * Connected more than X minutes ago and has yet to transmit, or
        // * Last transmitted more than X minutes ago.
        int maxIdleTimeMins = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterMaxIdleMinutes;
        wxDateTime maxIdleDate;
        wxDateTime origDate;
        if (data->lastTxDate.IsValid())
        {
            origDate = data->lastTxDate;
        }
        else
        {
            origDate = data->connectTime;
        }

        maxIdleDate = origDate.Add(wxTimeSpan(maxIdleTimeMins / 60, maxIdleTimeMins % 60));
        isHidden = maxIdleDate.IsEarlierThan(wxDateTime::Now());
    }

    // Apply per-column filters
    for (int col = 0; col < NUM_COLS && !isHidden; col++)
    {
        int op = columnFilterOperators_[col];
        if (op == FreeDVReporterDialog::FILTER_NONE) continue;

        wxString filterVal = columnFilterValues_[col];

        int cmpResult = 0;
        if (isNumericColumn_(col))
        {
            double filterNum = 0.0;
            if (!wxNumberFormatter::FromString(filterVal, &filterNum))
            {
                // Can't parse filter value as a number; skip this filter
                continue;
            }

            double rowNum = 0.0;
            switch (col)
            {
                case DISTANCE_COL:
                    rowNum = data->distanceVal;
                    break;
                case HEADING_COL:
                    rowNum = data->headingVal;
                    break;
                case SNR_COL:
                    rowNum = data->snrVal;
                    break;
                case FREQUENCY_COL:
                    // Filter value is entered in the same display units as the column (kHz or MHz)
                    if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
                    {
                        rowNum = data->frequency / 1000.0;
                    }
                    else
                    {
                        rowNum = data->frequency / 1000000.0;
                    }
                    break;
                default:
                    break;
            }

            if (rowNum < filterNum) cmpResult = -1;
            else if (rowNum > filterNum) cmpResult = 1;
            else cmpResult = 0;
        }
        else
        {
            wxString rowVal = getColumnDisplayValue_(data, col);
            cmpResult = rowVal.CmpNoCase(filterVal);
        }

        bool passesFilter = false;
        switch (op)
        {
            case FreeDVReporterDialog::FILTER_GTE: passesFilter = (cmpResult >= 0); break;
            case FreeDVReporterDialog::FILTER_GT:  passesFilter = (cmpResult > 0);  break;
            case FreeDVReporterDialog::FILTER_EQ:  passesFilter = (cmpResult == 0); break;
            case FreeDVReporterDialog::FILTER_NEQ: passesFilter = (cmpResult != 0); break;
            case FreeDVReporterDialog::FILTER_LT:  passesFilter = (cmpResult < 0);  break;
            case FreeDVReporterDialog::FILTER_LTE: passesFilter = (cmpResult <= 0); break;
            default: passesFilter = true; break;
        }

        isHidden |= !passesFilter;
    }

    return isHidden;
}

FreeDVReporterDialog::FreeDVReporterDataModel::FreeDVReporterDataModel(FreeDVReporterDialog* parent)
    : sortOnNextTimerInterval(false)
    , isConnected_(false)
    , parent_(parent)
    , currentBandFilter_(BAND_ALL)
    , filterSelfMessageUpdates_(false)
    , filteredFrequency_(0)
#if defined(__APPLE__)
    , columnsAutosized_(true)
#endif // defined(__APPLE__)
    , columnsNeedAutosize_(false)
    , columnsNeedWidthCheck_(false)
    , millisecondsRgx_(parent->MS_REMOVAL_RGX)
    , timezoneRgx_(parent->TIMEZONE_RGX)
    , decimalSeparator_(wxNumberFormatter::GetDecimalSeparator())
{
    // Initialize column filter state from config
    columnFilterOperators_.resize(NUM_COLS, FreeDVReporterDialog::FILTER_NONE);
    columnFilterValues_.resize(NUM_COLS, "");

    auto savedOps = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnFilterOperators.get();
    auto savedVals = wxGetApp().appConfiguration.reportingConfiguration.freedvReporterColumnFilterValues.get();

    for (int i = 0; i < NUM_COLS && i < (int)savedOps.size(); i++)
    {
        columnFilterOperators_[i] = savedOps[i];
    }
    for (int i = 0; i < NUM_COLS && i < (int)savedVals.size(); i++)
    {
        columnFilterValues_[i] = savedVals[i];
    }
}

FreeDVReporterDialog::FreeDVReporterDataModel::~FreeDVReporterDataModel()
{
    setReporter(nullptr);
    
    for (auto& kvp : allReporterData_)
    {
        delete kvp.second;
    }
    allReporterData_.clear();
}

void FreeDVReporterDialog::FreeDVReporterDataModel::setReporter(std::shared_ptr<FreeDVReporter> const& reporter)
{
    if (reporter_)
    {
        reporter_->setOnReporterConnectFn(FreeDVReporter::ReporterConnectionFn());
        reporter_->setOnReporterDisconnectFn(FreeDVReporter::ReporterConnectionFn());
        
        reporter_->setOnUserConnectFn(FreeDVReporter::ConnectionDataFn());
        reporter_->setOnUserDisconnectFn(FreeDVReporter::ConnectionDataFn());
        reporter_->setOnFrequencyChangeFn(FreeDVReporter::FrequencyChangeFn());
        reporter_->setOnTransmitUpdateFn(FreeDVReporter::TxUpdateFn());
        reporter_->setOnReceiveUpdateFn(FreeDVReporter::RxUpdateFn());

        reporter_->setMessageUpdateFn(FreeDVReporter::MessageUpdateFn());
        reporter_->setConnectionSuccessfulFn(FreeDVReporter::ConnectionSuccessfulFn());
        reporter_->setAboutToShowSelfFn(FreeDVReporter::AboutToShowSelfFn());
        
        reporter_->setRecvEndFn(FreeDVReporter::RecvEndFn());
    }
    
    auto isChanged = reporter_ != reporter;
    reporter_ = reporter;
    
    if (isChanged)
    {
        if (reporter_)
        {
            reporter_->setOnReporterConnectFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onReporterConnect_, this));
            reporter_->setOnReporterDisconnectFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onReporterDisconnect_, this));
    
            reporter_->setOnUserConnectFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onUserConnectFn_, this, _1, _2, _3, _4, _5, _6, _7));
            reporter_->setOnUserDisconnectFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onUserDisconnectFn_, this, _1, _2, _3, _4, _5, _6, _7));
            reporter_->setOnFrequencyChangeFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onFrequencyChangeFn_, this, _1, _2, _3, _4, _5));
            reporter_->setOnTransmitUpdateFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onTransmitUpdateFn_, this, _1, _2, _3, _4, _5, _6, _7));
            reporter_->setOnReceiveUpdateFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onReceiveUpdateFn_, this, _1, _2, _3, _4, _5, _6, _7));

            reporter_->setMessageUpdateFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onMessageUpdateFn_, this, _1, _2, _3));
            reporter_->setConnectionSuccessfulFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onConnectionSuccessfulFn_, this));
            reporter_->setAboutToShowSelfFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onAboutToShowSelfFn_, this));
            reporter_->setRecvEndFn(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::onRecvEndFn_, this));
        }
        else
        {
            // Spot list no longer valid, delete the items currently on there.
            // In case there's anything else on the queue prior to this, let those
            // actions fully execute before clearing entries.
            log_debug("Reporter object set to null");
            std::unique_lock<std::mutex> lk(fnQueueMtx_);
            CallbackHandler handler;
            handler.fn = [this](CallbackHandler&) {
                clearAllEntries_();
            };

            fnQueue_.push_back(std::move(handler));
            parent_->CallAfter(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::execQueuedAction_, this));
        }
    }
}

void FreeDVReporterDialog::FreeDVReporterDataModel::clearAllEntries_()
{
    std::unique_lock<std::recursive_mutex> lk(dataMtx_);
    assert(wxThread::IsMain());

    columnsNeedWidthCheck_ = true;

    for (auto& row : allReporterData_)
    {
        if (row.second->hamDv) continue;
        if (row.second->isVisible)
        {
#if !defined(__linux__)
            // For non-Linux/GTK, isVisible must be set to false prior to removal
            // to avoid referencing deallocated memory during table updates (i.e.
            // by macOS when adjusting column widths).
            row.second->isVisible = false;
#endif // !defined(__linux__)
                
            wxDataViewItem dvi(row.second);
            ItemDeleted(wxDataViewItem(nullptr), dvi);
                
#if defined(__linux__)
            // For Linux/GTK, isVisible must still remain true during
            // actual removal from the GUI or else assertion failures
            // are thrown. We can set it to false once the item's removed.
            row.second->isVisible = false;
#endif // defined(__linux__)
        }

        row.second->isPendingDelete = true;
        row.second->deleteTime = wxDateTime::Now();
    }
}

bool FreeDVReporterDialog::FreeDVReporterDataModel::HasDefaultCompare() const
{
    // Will compare by connect time if nothing is selected for sorting
    return true;
}

int FreeDVReporterDialog::FreeDVReporterDataModel::Compare (const wxDataViewItem &item1, const wxDataViewItem &item2, unsigned int column, bool ascending) const
{
    std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
    assert(wxThread::IsMain());

    if (!item1.IsOk() || !item2.IsOk())
    {
        int result = 0;
        if (!item1.IsOk())
        {
            result = 1;
        }
        else
        {
            result = -1;
        }

        result *= ascending ? 1 : -1;
        return result;

    }
    auto leftData = (ReporterData*)item1.GetID();
    auto rightData = (ReporterData*)item2.GetID();
    if (leftData == &localStation_ || rightData == &localStation_)
        return leftData == rightData ? 0 : (leftData == &localStation_ ? -1 : 1);

    // Numbers are compared rather than subtracted: the difference between
    // two of them needn't fit in (or survive being rounded to) an int.
    // Frequencies more than 2^31 Hz apart came out in the wrong order.
    auto compareNumbers = [](auto left, auto right) {
        return (left < right) ? -1 : ((left > right) ? 1 : 0);
    };

    int result = 0;
    switch(column)
    {
        case DXCC_COL:
            result = HorizonDxcc::Description(leftData->callsign).CmpNoCase(HorizonDxcc::Description(rightData->callsign));
            break;
        case CALLSIGN_COL:
            result = leftData->callsign.CmpNoCase(rightData->callsign);
            break;
        case GRID_SQUARE_COL:
            result = leftData->gridSquare.CmpNoCase(rightData->gridSquare);
            break;
        case DISTANCE_COL:
            result = compareNumbers(leftData->distanceVal, rightData->distanceVal);
            break;
        case HEADING_COL:
            result = compareNumbers(leftData->headingVal, rightData->headingVal);
            break;
        case VERSION_COL:
            result = leftData->version.CmpNoCase(rightData->version);
            break;
        case FREQUENCY_COL:
            result = compareNumbers(leftData->frequency, rightData->frequency);
            break;
        case TX_MODE_COL:
            result = leftData->txMode.CmpNoCase(rightData->txMode);
            break;
        case STATUS_COL:
            result = leftData->status.CmpNoCase(rightData->status);
            break;
        case USER_MESSAGE_COL:
        {
            // Blank entries should drop to the bottom when sorting in ascending order.
            wxString leftCopy(leftData->userMessage);
            wxString rightCopy(rightData->userMessage);
            leftCopy.Trim(false);
            leftCopy.Trim(true);
            rightCopy.Trim(false);
            rightCopy.Trim(true);

            if (leftCopy == "")
            {
                result = 1;
            }
            else if (rightCopy == "")
            {
                result = -1;
            }
            else
            {
                result = leftCopy.CmpNoCase(rightCopy);
            }
            break;
        }
        case LAST_TX_DATE_COL:
            if (leftData->lastTxDate.IsValid() && rightData->lastTxDate.IsValid())
            {
                if (leftData->lastTxDate.IsEarlierThan(rightData->lastTxDate))
                {
                    result = -1;
                }
                else if (leftData->lastTxDate.IsLaterThan(rightData->lastTxDate))
                {
                    result = 1;
                }
                else
                {
                    result = 0;
                }
            }
            else if (!leftData->lastTxDate.IsValid() && rightData->lastTxDate.IsValid())
            {
                result = -1;
            }
            else if (leftData->lastTxDate.IsValid() && !rightData->lastTxDate.IsValid())
            {
                result = 1;
            }
            else
            {
                result = 0;
            }
            break;
        case LAST_RX_CALLSIGN_COL:
            result = leftData->lastRxCallsign.CmpNoCase(rightData->lastRxCallsign);
            break;
        case SNR_COL:
            result = compareNumbers(leftData->snrVal, rightData->snrVal);
            break;
        case LAST_UPDATE_DATE_COL:
            if (leftData->lastUpdateDate.IsValid() && rightData->lastUpdateDate.IsValid())
            {
                if (leftData->lastUpdateDate.IsEarlierThan(rightData->lastUpdateDate))
                {
                    result = -1;
                }
                else if (leftData->lastUpdateDate.IsLaterThan(rightData->lastUpdateDate))
                {
                    result = 1;
                }
                else
                {
                    result = 0;
                }
            }
            else if (!leftData->lastUpdateDate.IsValid() && rightData->lastUpdateDate.IsValid())
            {
                result = -1;
            }
            else if (leftData->lastUpdateDate.IsValid() && !rightData->lastUpdateDate.IsValid())
            {
                result = 1;
            }
            else
            {
                result = 0;
            }
            break;
        case (unsigned)-1:
            if (leftData->connectTime.IsEarlierThan(rightData->connectTime))
            {
                result = -1;
            }
            else if (leftData->connectTime.IsLaterThan(rightData->connectTime))
            {
                result = 1;
            }
            else
            {
                result = 0;
            }
            break;
        default:
            assert(false);
            break;
    }

    if (result == 0 && column != (unsigned)-1)
    {
        // Also compare by connect time to ensure that we have a sort that
        // appears stable.
        if (leftData->connectTime.IsEarlierThan(rightData->connectTime))
        {
            result = -1;
        }
        else if (leftData->connectTime.IsLaterThan(rightData->connectTime))
        {
            result = 1;
        }
        else
        {
            result = 0;
        }
    }

    if (result == 0)
    {
        // As a last-ditch effort to prevent returning 0, use the pointer
        // values. Recommended by wxWidgets documentation.
        wxUIntPtr id1 = wxPtrToUInt(item1.GetID());
        wxUIntPtr id2 = wxPtrToUInt(item2.GetID());
        result = (ascending == (id1 > id2)) ? 1 : -1;
    }

    if (!ascending)
    {
        result = -result;
    }
    
    return result;
}

bool FreeDVReporterDialog::FreeDVReporterDataModel::GetAttr (const wxDataViewItem &item, unsigned int col, wxDataViewItemAttr &attr) const
{
    std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
    bool result = false;
    assert(wxThread::IsMain());
    
    if (item.IsOk())
    {
        auto row = (ReporterData*)item.GetID();
        
        if (col < RIGHTMOST_COL)
        {
            if (row->backgroundColor.IsOk())
            {
                attr.SetBackgroundColour(row->backgroundColor);
                result = true;
            }
            if (row->foregroundColor.IsOk())
            {
                attr.SetColour(row->foregroundColor);
                result = true;
            }
            if (row->transmittingOnDial)
                attr.SetBold(true);
        }
    }

    return result;
}

FreeDVReporterDialog::Transmission FreeDVReporterDialog::FreeDVReporterDataModel::FindTransmission(
    uint64_t frequency, const wxString& ownCallsign)
{
    Transmission result;
    if (!frequency) return result;
    std::lock_guard<std::recursive_mutex> lock(dataMtx_);
    for (const auto& entry : allReporterData_)
    {
        const auto& row = *entry.second;
        if (row.hamDv || row.isPendingDelete || !row.transmitting || !sameDisplayedFrequency(row.frequency, frequency))
            continue;
        result.active = true;
        if (row.callsign.empty() || row.callsign.CmpNoCase(ownCallsign) == 0) continue;
        if (!result.callsign.empty() && result.callsign.CmpNoCase(row.callsign) != 0)
        {
            result.callsign.clear();
            break;
        }
        result.callsign = row.callsign.Upper();
    }
    return result;
}

int FreeDVReporterDialog::FreeDVReporterDataModel::ReportReceivedFrom(
    const wxString& callsign, const wxString& ownCallsign, uint64_t frequency)
{
    if (callsign.empty() || ownCallsign.empty() || callsign.CmpNoCase(ownCallsign) == 0)
        return ILogger::UNKNOWN_SNR;

    const auto oldest = wxDateTime::Now() - wxTimeSpan::Minutes(10);
    std::lock_guard<std::recursive_mutex> lock(dataMtx_);
    const ReporterData* latest = nullptr;
    for (const auto& entry : allReporterData_)
    {
        const auto& row = *entry.second;
        if (row.hamDv || row.isPendingDelete || row.callsign.CmpNoCase(callsign) != 0 ||
            row.lastRxCallsign.CmpNoCase(ownCallsign) != 0 ||
            !sameDisplayedFrequency(row.lastRxFrequency, frequency) ||
            row.snrVal <= ILogger::UNKNOWN_SNR || !row.lastRxDate.IsValid() ||
            row.lastRxDate < oldest)
            continue;
        if (!latest || row.lastRxDate > latest->lastRxDate)
            latest = &row;
    }
    return latest ? latest->snrVal : ILogger::UNKNOWN_SNR;
}

std::vector<ReporterMapStation> FreeDVReporterDialog::FreeDVReporterDataModel::GetMapStations()
{
    std::lock_guard<std::recursive_mutex> lock(dataMtx_);
    std::vector<ReporterMapStation> stations;
    stations.reserve(allReporterData_.size());
    for (const auto& entry : allReporterData_)
    {
        const auto& row = *entry.second;
        if (!row.hamDv && !row.isPendingDelete && !isFiltered_(entry.second, false))
        {
            const auto activity = row.lastTxDate.IsValid() ? row.lastTxDate : row.connectTime;
            const int age = activity.IsValid() ? static_cast<int>(std::clamp(
                static_cast<double>((wxDateTime::Now() - activity).GetMinutes()), 0.0, 1440.0)) : 0;
            stations.push_back({row.callsign, row.gridSquare, row.frequency, row.transmitting, row.txMode, activity, age, row.transmittingOnDial});
        }
    }
    return stations;
}

unsigned int FreeDVReporterDialog::FreeDVReporterDataModel::GetChildren (const wxDataViewItem &item, wxDataViewItemArray &children) const
{
    assert(wxThread::IsMain());
    if (item.IsOk())
    {
        // No children.
        return 0;
    }
    else
    {
        std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
        int count = 0;
        if (localStation_.isVisible)
        {
            children.Add(wxDataViewItem(const_cast<ReporterData*>(&localStation_)));
            ++count;
        }
        for (auto& row : allReporterData_)
        {
            if (row.second->isVisible && !row.second->isPendingDelete)
            {
                count++;
                
                wxDataViewItem newItem(row.second);
                children.Add(newItem);
            }
        }

        return count;
    }
}

wxDataViewItem FreeDVReporterDialog::FreeDVReporterDataModel::GetParent (const wxDataViewItem &) const
{
    // Return root item
    return wxDataViewItem(nullptr);
}

#if !wxCHECK_VERSION(3,2,0)
unsigned int FreeDVReporterDialog::FreeDVReporterDataModel::GetColumnCount () const
{
    return RIGHTMOST_COL + 1;
}

wxString FreeDVReporterDialog::FreeDVReporterDataModel::GetColumnType (unsigned int) const
{
    wxVariant tmp("");
    return tmp.GetType();   
}
#endif // !wxCHECK_VERSION(3,2,0)


void FreeDVReporterDialog::FreeDVReporterDataModel::GetValue (wxVariant &variant, const wxDataViewItem &item, unsigned int col) const
{
    std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
    assert(wxThread::IsMain());
    if (item.IsOk())
    {
        auto row = (ReporterData*)item.GetID();
        switch (col)
        {
            case DXCC_COL:
            case CALLSIGN_COL:
                variant = wxVariant(row->callsign);
                break;
            case GRID_SQUARE_COL:
                variant = wxVariant(row->gridSquare);
                break;
            case DISTANCE_COL:
                variant = wxVariant(row->distance);
                break;
            case HEADING_COL:
                variant = wxVariant(row->heading);
                break;
            case VERSION_COL:
                variant = wxVariant(row->version);
                break;
            case FREQUENCY_COL:
                variant = wxVariant(row->freqString);
                break;
            case STATUS_COL:
                variant = wxVariant(row->status);
                break;
            case USER_MESSAGE_COL:
                variant = wxVariant(row->userMessage);
                break;
            case LAST_TX_DATE_COL:
                variant = wxVariant(row->lastTx);
                break;
            case LAST_RX_CALLSIGN_COL:
                variant = wxVariant(row->lastRxCallsign);
                break;
            case SNR_COL:
                variant = wxVariant(row->snr);
                break;
            case LAST_UPDATE_DATE_COL:
                variant = wxVariant(row->lastUpdate);
                break;
            case TX_MODE_COL:
                variant = wxVariant(row->txMode);
                break;
            case RIGHTMOST_COL:
                variant = wxVariant("");
                break;
            default:
                variant = wxVariant("NOT VALID");
                break;
        }
    }
}

bool FreeDVReporterDialog::FreeDVReporterDataModel::IsContainer (const wxDataViewItem &item) const
{
    // Single-level (i.e. no children)
    return !item.IsOk();
}

bool FreeDVReporterDialog::FreeDVReporterDataModel::SetValue (const wxVariant &, const wxDataViewItem &, unsigned int)
{
    // I think this can just return false without changing anything as this is read-only (other than what comes from the server).
    return false;
}

void FreeDVReporterDialog::FreeDVReporterDataModel::setLocalStation(const wxString& call, const wxString& grid,
    const wxString& mode, uint64_t frequency, bool running, bool transmitting)
{
    auto& row = localStation_;
    const wxDataViewItem item(&row);
    const bool wasVisible = row.isVisible;
    if (call.empty())
    {
        if (!wasVisible) return;
#if !defined(__linux__)
        row.isVisible = false;
#endif
        ItemDeleted(wxDataViewItem(), item);
#if defined(__linux__)
        row.isVisible = false;
#endif
        refreshAllRows();
#if defined(WIN32)
        if (maxTextWidthsChanged_()) parent_->autosizeColumns();
#endif
        return;
    }

    const bool khz = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz;
    const auto displayedFrequency = frequency
        ? wxNumberFormatter::ToString(frequency / (khz ? 1000.0 : 1000000.0), khz ? 1 : 4)
        : wxString{};
    const wxString status = running ? (transmitting ? _("TX") : _("RX")) : _("Modem off");
    const bool callChanged = row.callsign != call;
    if (wasVisible && !callChanged && row.gridSquare == grid && row.txMode == mode &&
        row.frequency == frequency && row.freqString == displayedFrequency && row.status == status)
        return;

    row.callsign = call;
    row.gridSquare = grid;
    row.txMode = mode;
    row.freqString = displayedFrequency;
    row.frequency = frequency;
    row.status = status;
    row.transmitting = transmitting;
    row.version = "Horizon FREEDV " HORIZON_DISPLAY_VERSION;
    row.userMessage = _("Local station");
    row.foregroundColor = HorizonPalette::PttAmber;
    row.backgroundColor = HorizonPalette::Well;
    row.cellTextsStale = true;
    row.isVisible = true;
    if (wasVisible)
        ItemChanged(item);
    else
        ItemAdded(wxDataViewItem(), item);
    if (!wasVisible || callChanged) refreshAllRows();
#if defined(WIN32)
    if (maxTextWidthsChanged_()) parent_->autosizeColumns();
#endif
}

void FreeDVReporterDialog::FreeDVReporterDataModel::setTrafficSources(bool freeDv, bool nora, bool mondrian, bool paceEscher)
{
    showFreeDvTraffic_ = freeDv;
    showNoraTraffic_ = nora;
    showMondrianTraffic_ = mondrian;
    showPaceEscherTraffic_ = paceEscher;
    refreshAllRows();
}

void FreeDVReporterDialog::FreeDVReporterDataModel::setHamDvStations(const std::vector<HamDv::Spot>& spots)
{
    std::lock_guard<std::recursive_mutex> lock(dataMtx_);
    auto& config = wxGetApp().appConfiguration.reportingConfiguration;
    const auto zone = config.useUTCForReporting
        ? wxDateTime::TimeZone(wxDateTime::UTC) : wxDateTime::TimeZone(wxDateTime::Local);
    const auto date = [](uint64_t ms) {
        const auto seconds = ms / 1000;
        return seconds && seconds < 4102444800ULL ? wxDateTime(static_cast<time_t>(seconds)) : wxInvalidDateTime;
    };
    const auto format = [this, &zone](const wxDateTime& value) {
        return value.IsValid() ? value.Format(parent_->TIME_FORMAT_STR, zone) : wxString{};
    };
    std::set<std::string> present;
    for (const auto& spot : spots)
    {
        auto key = "hamdv:" + (spot.id.empty() ? spot.callsign + ":" + spot.mode : spot.id);
        if (!present.insert(key).second) continue;
        auto& entry = allReporterData_[key];
        if (!entry)
        {
            entry = new ReporterData();
            entry->hamDv = true;
            entry->sid = std::move(key);
            entry->snrVal = ILogger::UNKNOWN_SNR;
        }
        auto& row = *entry;
        row.isPendingDelete = false;
        row.callsign = wxString::FromUTF8(spot.callsign);
        row.gridSquare = wxString::FromUTF8(spot.locator);
        row.frequency = spot.frequency;
        row.txMode = wxString::FromUTF8(NeuralModem::label(spot.mode.c_str()));
        row.transmitting = spot.transmitting;
        row.status = spot.transmitting ? "TX" : spot.receiveOnly ? RX_ONLY_STATUS : "RX";
        row.version = "HamDV";
        if (!spot.version.empty()) row.version += " · " + wxString::FromUTF8(spot.version);
        row.userMessage = wxString::FromUTF8(spot.message);
        row.lastTxDate = date(spot.lastTxMilliseconds);
        row.lastUpdateDate = date(spot.activityMilliseconds);
        row.connectTime = date(spot.connectedMilliseconds);
        row.lastTx = format(row.lastTxDate);
        row.lastUpdate = format(row.lastUpdateDate);
        row.distanceVal = row.headingVal = 0;
        row.distance.clear();
        row.heading.clear();
        if (GridSquare::IsValid(row.gridSquare) && GridSquare::IsValid(config.reportingGridSquare))
        {
            row.distanceVal = GridSquare::DistanceInKm(config.reportingGridSquare, row.gridSquare);
            if (!config.useMetricDistances) row.distanceVal *= 0.621371;
            row.distance = wxNumberFormatter::ToString(row.distanceVal, 0);
            row.headingVal = GridSquare::BearingInDegrees(config.reportingGridSquare, row.gridSquare);
        }
        row.isPendingUpdate = true;
    }
    const auto now = wxDateTime::Now();
    for (const auto& [key, row] : allReporterData_)
    {
        if (!row->hamDv || row->isPendingDelete || present.contains(key)) continue;
        if (row->isVisible)
        {
            const wxDataViewItem item(row);
#if !defined(__linux__)
            row->isVisible = false;
#endif
            ItemDeleted(wxDataViewItem(), item);
            row->isVisible = false;
            columnsNeedWidthCheck_ = true;
        }
        row->isPendingDelete = true;
        row->deleteTime = now;
    }
    refreshAllRows();
    updateHighlights();
    sortOnNextTimerInterval = true;
}

void FreeDVReporterDialog::FreeDVReporterDataModel::refreshAllRows()
{
    std::unique_lock<std::recursive_mutex> lk(dataMtx_);

#if defined(WIN32)
    bool doAutoSizeColumns = false;
#endif // defined(WIN32)
    
    wxDataViewItemArray itemsAdded;
    wxDataViewItemArray itemsDeleted;
    wxDataViewItem currentSelection = parent_->m_listSpots->GetSelection();
    
    for (auto& kvp : allReporterData_)
    {
    	if (kvp.second->isPendingDelete)
    	{
    	    continue;
    	}

        bool updated = false;
        double frequencyUserReadable = kvp.second->frequency / 1000.0;
        wxString frequencyString;
        
        if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
        {
            frequencyString = wxNumberFormatter::ToString(frequencyUserReadable, 1);
        }
        else
        {
            frequencyUserReadable /= 1000.0;
            frequencyString = wxNumberFormatter::ToString(frequencyUserReadable, 4);
        }
        
        updated |= kvp.second->freqString != frequencyString;
        kvp.second->freqString = frequencyString;

        // Refresh cardinal vs. degree directions. (There's no direction to
        // or from somewhere that isn't a usable grid square.)
        if (wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare != kvp.second->gridSquare &&
            GridSquare::IsValid(kvp.second->gridSquare) &&
            GridSquare::IsValid(wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare))
        {
            wxString newHeading;
            if (wxGetApp().appConfiguration.reportingConfiguration.reportingDirectionAsCardinal)
            {
                newHeading = GridSquare::CardinalDirection(kvp.second->headingVal);
            }
            else
            {
                newHeading = GridSquare::FormatBearing(kvp.second->headingVal);
            }

            updated |= kvp.second->heading != newHeading;
            kvp.second->heading = newHeading;
        }

        // Refresh filter state
        bool newVisibility = !isFiltered_(kvp.second);
        if (newVisibility != kvp.second->isVisible)
        {
            kvp.second->isVisible = newVisibility;
            if (newVisibility)
            {
                // Text may have changed while the row was hidden.
                kvp.second->cellTextsStale = true;

                itemsAdded.Add(wxDataViewItem(kvp.second));
#if defined(WIN32)
                doAutoSizeColumns = true;
#endif // defined(WIN32)
            }
            else
            {
                wxDataViewItem dvi(kvp.second);
                itemsDeleted.Add(dvi);
                
                if (currentSelection.IsOk() && currentSelection.GetID() == dvi.GetID())
                {
                    // Selection no longer valid
                    currentSelection = wxDataViewItem(nullptr);
                }
            }
            sortOnNextTimerInterval = true;
        }
        else if (updated && kvp.second->isVisible)
        {
            kvp.second->isPendingUpdate = true;
        }
    }
    
    if (itemsDeleted.size() > 0 || itemsAdded.size() > 0)
    {
        Cleared(); // avoids spurious errors on macOS
        columnsNeedWidthCheck_ = true;
        if (currentSelection.IsOk())
        {
            // Reselect after redraw
            parent_->CallAfter([&, currentSelection]() {
                parent_->m_listSpots->Select(currentSelection);
            });
        }
    }
    
#if defined(WIN32)
    if (doAutoSizeColumns && maxTextWidthsChanged_())
    {
        // Only auto-resize columns on Windows due to known rendering bugs. Trying to do so on other
        // platforms causes excessive CPU usage for no benefit.
        parent_->autosizeColumns();
    }
#endif // defined(WIN32)
}

void FreeDVReporterDialog::FreeDVReporterDataModel::requestQSY(wxDataViewItem selectedItem, uint64_t, wxString const& customText)
{
    if (reporter_ && canRequestQSY(selectedItem))
    {
        auto row = (ReporterData*)selectedItem.GetID();
        reporter_->requestQSY(row->sid, wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency, (const char*)customText.ToUTF8());
    }
}

// =================================================================================
// Note: these methods below do not run under the UI thread, so we need to make sure
// UI actions happen there.
// =================================================================================

void FreeDVReporterDialog::FreeDVReporterDataModel::onReporterConnect_()
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    handler.fn = [this](CallbackHandler&) {
        log_debug("Connected to server");
        filterSelfMessageUpdates_ = false;
        clearAllEntries_();
    };

    fnQueue_.push_back(std::move(handler));
    parent_->CallAfter(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::execQueuedAction_, this));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onReporterDisconnect_()
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    handler.fn = [this](CallbackHandler&) {
        log_debug("Disconnected from server");
        isConnected_ = false;
        filterSelfMessageUpdates_ = false;
        clearAllEntries_();
    };

    fnQueue_.push_back(std::move(handler));
    parent_->CallAfter(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::execQueuedAction_, this));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onUserConnectFn_(std::string sid, std::string lastUpdate, std::string callsign, std::string gridSquare, std::string version, bool rxOnly, std::string connectTime)
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    handler.sid = std::move(sid);
    handler.lastUpdate = std::move(lastUpdate);
    handler.callsign = std::move(callsign);
    handler.gridSquare = std::move(gridSquare);
    handler.version = std::move(version);
    handler.rxOnly = rxOnly;
    handler.connectTime = std::move(connectTime);

    handler.fn = [this](CallbackHandler& handler) {
        std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
        assert(wxThread::IsMain());

        std::string sid = std::move(handler.sid);
        std::string lastUpdate = std::move(handler.lastUpdate);
        std::string callsign = std::move(handler.callsign);
        std::string gridSquare = std::move(handler.gridSquare);
        std::string version = std::move(handler.version);
        std::string connectTime = std::move(handler.connectTime);
        bool rxOnly = handler.rxOnly;

        log_debug("User connected: %s (%s) with SID %s", callsign.c_str(), gridSquare.c_str(), sid.c_str());

        // Initially populate stored report data, but don't add to the viewable list just yet. 
        // We only add on frequency update and only if the filters check out.
        ReporterData* temp = new ReporterData;
        assert(temp != nullptr);
        
        // Limit grid square display to six characters.
        wxString gridSquareWxString = wxString(gridSquare).Left(6);
        
        temp->sid = sid;
        temp->callsign = wxString(callsign).Upper();
        temp->gridSquare = gridSquareWxString.Left(2).Upper() + gridSquareWxString.Mid(2, 2);

        // Lowercase final letters of grid square per standard.
        if (gridSquareWxString.Length() >= 6)
        {
            temp->gridSquare += gridSquareWxString.Mid(4, 2).Lower();
        }

        // Both ends need a usable grid square. (The user's own is whatever
        // was typed into the options and so may be incomplete.)
        bool validCharactersInGridSquare = GridSquare::IsValid(temp->gridSquare);
        bool validOwnGridSquare = GridSquare::IsValid(wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare);

        if (!validOwnGridSquare || !validCharactersInGridSquare)
        {
            // Invalid grid square means we can't calculate a distance.
            temp->distance = parent_->UNKNOWN_STR;
            temp->distanceVal = 0;
            temp->heading = parent_->UNKNOWN_STR;
            temp->headingVal = 0;
        }
        else
        {
            temp->distanceVal = GridSquare::DistanceInKm(wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare, gridSquareWxString);

            if (!wxGetApp().appConfiguration.reportingConfiguration.useMetricDistances)
            {
                // Convert to miles for those who prefer it
                // (GridSquare::DistanceInKm() returns distance in km).
                temp->distanceVal *= 0.621371;
            }

            temp->distance = wxNumberFormatter::ToString(temp->distanceVal, 0);

            if (wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare == gridSquareWxString)
            {
                temp->headingVal = 0;
                temp->heading = parent_->UNKNOWN_STR;
            }
            else
            {
                temp->headingVal = GridSquare::BearingInDegrees(wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare, gridSquareWxString);
                if (wxGetApp().appConfiguration.reportingConfiguration.reportingDirectionAsCardinal)
                {
                    temp->heading = GridSquare::CardinalDirection(temp->headingVal);
                }
                else
                {
                    temp->heading = GridSquare::FormatBearing(temp->headingVal);
                }
            }
        }

        temp->version = version;
        temp->freqString = parent_->UNKNOWN_STR;
        temp->userMessage = parent_->UNKNOWN_STR;
        temp->transmitting = false;
        
        if (rxOnly)
        {
            temp->status = RX_ONLY_STATUS;
            temp->txMode = parent_->UNKNOWN_STR;
            temp->lastTx = parent_->UNKNOWN_STR;
        }
        else
        {
            temp->status = parent_->UNKNOWN_STR;
            temp->txMode = parent_->UNKNOWN_STR;
            temp->lastTx = parent_->UNKNOWN_STR;
        }
        
        temp->lastRxCallsign = parent_->UNKNOWN_STR;
        temp->lastRxMode = parent_->UNKNOWN_STR;
        temp->snrVal = UNKNOWN_SNR_VAL;
        temp->snr = parent_->UNKNOWN_STR + wxT("  ");
        
        // Default to sane colors for rows. If we need to highlight, the timer will change
        // these later. 
        //
#if defined(__APPLE__)
        // To ensure that the columns don't have a different color than the rest of the control.
        // Needed mainly for macOS.
        temp->backgroundColor = wxColour(wxTransparentColour);
#else
        temp->backgroundColor = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW);
#endif // defined(__APPLE__)
        temp->foregroundColor = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);

        auto lastUpdateTime = makeValidTime_(lastUpdate, temp->lastUpdateDate);
        temp->lastUpdate = lastUpdateTime;
        makeValidTime_(connectTime, temp->connectTime);
        // defer visibility until timer update
        temp->isVisible = false;
        temp->isPendingUpdate = false;

        if (allReporterData_.find(sid) != allReporterData_.end() && !isConnected_)
        {
            log_warn("Received duplicate user during connection process");
            return;
        }
        
        temp->isPendingDelete = false;
        
        auto existsIter = allReporterData_.find(sid);
        if (existsIter != allReporterData_.end())
        {
            // Pending deletion prior to reconnect, so go ahead and delete now.
            delete existsIter->second;
        }
        allReporterData_[sid] = temp;
    };

    fnQueue_.push_back(std::move(handler));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onConnectionSuccessfulFn_()
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);

    CallbackHandler handler;
    handler.fn = [this](CallbackHandler&) {
        std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));

        log_debug("Fully connected to server");

        // Enable highlighting now that we're fully connected.
        isConnected_ = true;
    };

    fnQueue_.push_back(std::move(handler));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onUserDisconnectFn_(std::string sid, std::string const&, std::string const&, std::string const&, std::string const&, bool, std::string const&)
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);

    CallbackHandler handler;
    handler.sid = std::move(sid);
    handler.fn = [this](CallbackHandler& handler) {
        std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
        assert(wxThread::IsMain());

        std::string sid = std::move(handler.sid);
        log_debug("User with SID %s disconnected", sid.c_str());

        auto iter = allReporterData_.find(sid);
        if (iter != allReporterData_.end())
        {
            auto item = iter->second;
            if (item->isVisible)
            {
#if !defined(__linux__)
                // For non-Linux/GTK, isVisible must be set to false prior to removal
                // to avoid referencing deallocated memory during table updates (i.e.
                // by macOS when adjusting column widths).
                item->isVisible = false;
#endif // !defined(__linux__)
                
                wxDataViewItem dvi(item);
                ItemDeleted(wxDataViewItem(nullptr), dvi);
                
#if defined(__linux__)
                // For Linux/GTK, isVisible must still remain true during
                // actual removal from the GUI or else assertion failures
                // are thrown. We can set it to false once the item's removed.
                item->isVisible = false;
#endif // defined(__linux__)

                columnsNeedWidthCheck_ = true;
            }
            item->isPendingDelete = true;
            item->deleteTime = wxDateTime::Now();
        }
    };

    fnQueue_.push_back(std::move(handler));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onFrequencyChangeFn_(std::string sid, std::string lastUpdate, std::string const&, std::string const&, uint64_t frequencyHz)
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    handler.sid = std::move(sid);
    handler.frequencyHz = frequencyHz;
    handler.lastUpdate = std::move(lastUpdate);
    handler.fn = [this](CallbackHandler& handler) {
        std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
       
        std::string sid = std::move(handler.sid);
        uint64_t frequencyHz = handler.frequencyHz;
        std::string lastUpdate = std::move(handler.lastUpdate);
 
        auto iter = allReporterData_.find(sid);
        if (iter != allReporterData_.end())
        {
            if (iter->second->isPendingDelete)
            {
                log_warn("Got frequency change for user pending deletion (%s/%s, SID %s)", (const char*)iter->second->callsign.ToUTF8(), (const char*)iter->second->gridSquare.ToUTF8(), iter->second->sid.c_str());
                return;
            }

            double frequencyUserReadable = frequencyHz / 1000.0;
            wxString frequencyString;
            
            if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
            {
                frequencyString = wxNumberFormatter::ToString(frequencyUserReadable, 1);
            }
            else
            {
                frequencyUserReadable /= 1000.0;
                frequencyString = wxNumberFormatter::ToString(frequencyUserReadable, 4);
            }
            auto lastUpdateTime = makeValidTime_(lastUpdate, iter->second->lastUpdateDate);

            auto sortingColumn = parent_->m_listSpots->GetSortingColumn();
            bool isChanged = 
                (isSortingColumn_(sortingColumn, FREQUENCY_COL) && iter->second->frequency != frequencyHz) ||
                (isSortingColumn_(sortingColumn, LAST_UPDATE_DATE_COL) && iter->second->lastUpdate != lastUpdateTime);
            bool isDataChanged = 
                (iter->second->frequency != frequencyHz ||
                 iter->second->lastUpdate != lastUpdateTime);
            
            iter->second->frequency = frequencyHz;
            iter->second->freqString = frequencyString;
            iter->second->lastUpdate = lastUpdateTime;

            if (iter->second->isVisible)
            {            
                iter->second->isPendingUpdate |= isDataChanged;
                sortOnNextTimerInterval |= isChanged;
            }
        }
    };

    fnQueue_.push_back(std::move(handler));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onTransmitUpdateFn_(std::string sid, std::string lastUpdate, std::string const&, std::string const&, std::string txMode, bool transmitting, std::string lastTxDate)
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    handler.sid = std::move(sid);
    handler.txMode = std::move(txMode);
    handler.transmitting = transmitting;
    handler.lastTxDate = std::move(lastTxDate);
    handler.lastUpdate = std::move(lastUpdate);
    handler.fn = [this](CallbackHandler& handler) {
        std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
   
        std::string sid = std::move(handler.sid);
        std::string txMode = std::move(handler.txMode);
        bool transmitting = handler.transmitting;
        std::string lastTxDate = std::move(handler.lastTxDate);
        std::string lastUpdate = std::move(handler.lastUpdate); 

        auto iter = allReporterData_.find(sid);
        if (iter != allReporterData_.end())
        {
            if (iter->second->isPendingDelete)
            {
                log_warn("Got TX change for user pending deletion (%s/%s, SID %s)", (const char*)iter->second->callsign.ToUTF8(), (const char*)iter->second->gridSquare.ToUTF8(), iter->second->sid.c_str());
                return;
            }

            bool isChanged = iter->second->transmitting != transmitting;
            if (isChanged && transmitting)
                parent_->NotifyFavoriteTx(iter->second->callsign, iter->second->frequency);
            bool isDataChanged = isChanged;
            
            iter->second->transmitting = transmitting;
        
            auto sortingColumn = parent_->m_listSpots->GetSortingColumn();
            std::string txStatus = "RX";
            if (transmitting)
            {
                txStatus = "TX";
            }
            // RX-only clients publish their selected modem in the same mode
            // message, but their RX-only status must remain intact.
            isChanged |= isSortingColumn_(sortingColumn, TX_MODE_COL) && iter->second->txMode != txMode;
            isDataChanged |= iter->second->txMode != txMode;
            iter->second->txMode = txMode;

            if (iter->second->status != RX_ONLY_STATUS)
            {
                isChanged |= isSortingColumn_(sortingColumn, STATUS_COL) && iter->second->status != txStatus;
                isDataChanged |= iter->second->status != txStatus;
                
                iter->second->status = txStatus;
            
                auto lastTxTime = makeValidTime_(lastTxDate, iter->second->lastTxDate);
                isChanged |= (isSortingColumn_(sortingColumn, LAST_TX_DATE_COL) && iter->second->lastTx != lastTxTime);
                isDataChanged |= iter->second->lastTx != lastTxTime;
                iter->second->lastTx = lastTxTime;
            }
        
            auto lastUpdateTime = makeValidTime_(lastUpdate, iter->second->lastUpdateDate);
            iter->second->lastUpdate = lastUpdateTime;

            if (iter->second->isVisible)
            { 
                iter->second->isPendingUpdate |= isDataChanged;
                sortOnNextTimerInterval |= isChanged;
            }
        }
    };

    fnQueue_.push_back(std::move(handler));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onReceiveUpdateFn_(std::string sid, std::string lastUpdate, std::string const&, std::string const&, std::string receivedCallsign, float snr, std::string rxMode)
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    handler.sid = std::move(sid);
    handler.lastUpdate = std::move(lastUpdate);
    handler.receivedCallsign = std::move(receivedCallsign);
    handler.snr = snr;
    handler.rxMode = std::move(rxMode);
    handler.fn = [this](CallbackHandler& handler) {
        std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
   
        std::string sid = std::move(handler.sid);
        std::string lastUpdate = std::move(handler.lastUpdate);
        std::string receivedCallsign = std::move(handler.receivedCallsign);
        float snr = handler.snr;
        std::string rxMode = std::move(handler.rxMode);
 
        auto iter = allReporterData_.find(sid);
        if (iter != allReporterData_.end())
        {            
            if (iter->second->isPendingDelete)
            {
                log_warn("Got RX change for user pending deletion (%s/%s, SID %s)", (const char*)iter->second->callsign.ToUTF8(), (const char*)iter->second->gridSquare.ToUTF8(), iter->second->sid.c_str());
                return;
            }

            wxString receivedCallsignWx(receivedCallsign);
            wxString rxModeWx(rxMode);

            auto sortingColumn = parent_->m_listSpots->GetSortingColumn();
            bool isChanged = 
                (isSortingColumn_(sortingColumn, LAST_RX_CALLSIGN_COL) && iter->second->lastRxCallsign != receivedCallsignWx);
            bool isDataChanged =
                iter->second->lastRxCallsign != receivedCallsignWx ||
                iter->second->lastRxMode != rxModeWx;
            
            iter->second->lastRxCallsign = receivedCallsignWx;
            iter->second->lastRxMode = rxModeWx;

            wxString snrString = formatSnr_(snr) + wxT("  ");
            if (receivedCallsign == "" && rxMode == "")
            {
                // Frequency change--blank out SNR too.
                isChanged |=
                    (isSortingColumn_(sortingColumn, LAST_RX_CALLSIGN_COL) && iter->second->lastRxCallsign != parent_->UNKNOWN_STR) ||
                    (isSortingColumn_(sortingColumn, SNR_COL) && iter->second->snr != parent_->UNKNOWN_STR) ||
                    iter->second->lastRxDate.IsValid();
                isDataChanged |=
                    iter->second->lastRxCallsign != parent_->UNKNOWN_STR ||
                    iter->second->lastRxMode != parent_->UNKNOWN_STR ||
                    iter->second->snr != parent_->UNKNOWN_STR ||
                    iter->second->lastRxDate.IsValid();
                
                iter->second->lastRxCallsign = parent_->UNKNOWN_STR;
                iter->second->lastRxMode = parent_->UNKNOWN_STR;
                iter->second->snrVal = UNKNOWN_SNR_VAL;
                iter->second->snr = parent_->UNKNOWN_STR;
                iter->second->lastRxDate = wxDateTime(wxInvalidDateTime);
            }
            else
            {
                isChanged |=
                    (isSortingColumn_(sortingColumn, SNR_COL) && iter->second->snr != snrString);
                isDataChanged |=
                    iter->second->snr != snrString;
                
                iter->second->snrVal = std::isfinite(snr) && snr > UNKNOWN_SNR_VAL && snr <= 100
                    ? static_cast<int>(std::lround(snr)) : UNKNOWN_SNR_VAL;
                iter->second->snr = snrString;
                iter->second->lastRxDate = wxDateTime::Now();
                iter->second->lastRxFrequency = iter->second->frequency;
            }
       
            auto lastUpdateTime = makeValidTime_(lastUpdate, iter->second->lastUpdateDate);
            iter->second->lastUpdate = lastUpdateTime;
        
            if (iter->second->isVisible)
            { 
                iter->second->isPendingUpdate |= isDataChanged;
                sortOnNextTimerInterval |= isChanged;
            }
        }
    };

    fnQueue_.push_back(std::move(handler));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onMessageUpdateFn_(std::string sid, std::string lastUpdate, std::string message)
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    CallbackHandler handler;
    handler.sid = std::move(sid);
    handler.lastUpdate = std::move(lastUpdate);
    handler.message = std::move(message);
    handler.fn = [this](CallbackHandler& handler) {
        std::unique_lock<std::recursive_mutex> lk(const_cast<std::recursive_mutex&>(dataMtx_));
   
        std::string sid = std::move(handler.sid);
        std::string lastUpdate = std::move(handler.lastUpdate); 
        std::string message = std::move(handler.message);

        auto iter = allReporterData_.find(sid);
        if (iter != allReporterData_.end())
        {        
            if (iter->second->isPendingDelete)
            {
                log_warn("Got message change for user pending deletion (%s/%s, SID %s)", (const char*)iter->second->callsign.ToUTF8(), (const char*)iter->second->gridSquare.ToUTF8(), iter->second->sid.c_str());
                return;
            }

            auto sortingColumn = parent_->m_listSpots->GetSortingColumn();
            bool isChanged = false;
            if (message.size() == 0)
            {
                isChanged |= (isSortingColumn_(sortingColumn, USER_MESSAGE_COL) && iter->second->userMessage != parent_->UNKNOWN_STR);
                iter->second->userMessage = parent_->UNKNOWN_STR;
            }
            else
            {
                auto msgAsWxString = wxString::FromUTF8(message.c_str());
                isChanged |= (isSortingColumn_(sortingColumn, USER_MESSAGE_COL) && iter->second->userMessage != msgAsWxString);
                iter->second->userMessage = msgAsWxString;
            }
        
            auto lastUpdateTime = makeValidTime_(lastUpdate, iter->second->lastUpdateDate);
            iter->second->lastUpdate = lastUpdateTime;

            // Only highlight on non-empty messages.
            bool ourCallsign = iter->second->callsign == wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign;
            bool filteringSelf = ourCallsign && filterSelfMessageUpdates_;
        
            if (message.size() > 0 && !filteringSelf)
            {
                iter->second->lastUpdateUserMessage = iter->second->lastUpdateDate;
            }
            else if (ourCallsign && filteringSelf)
            {
                // Filter only until we show up again, then return to normal behavior.
                filterSelfMessageUpdates_ = false;
            }
       
            if (iter->second->isVisible)
            {
                iter->second->isPendingUpdate = true;
                sortOnNextTimerInterval |= isChanged;
            }
        }
    };

    fnQueue_.push_back(std::move(handler));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onAboutToShowSelfFn_()
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);

    CallbackHandler handler;
    handler.fn = [this](CallbackHandler&) {
        filterSelfMessageUpdates_ = true;
    };

    fnQueue_.push_back(std::move(handler));
    parent_->CallAfter(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::execQueuedAction_, this));
}

void FreeDVReporterDialog::FreeDVReporterDataModel::onRecvEndFn_()
{
    std::unique_lock<std::mutex> lk(fnQueueMtx_);
    if (fnQueue_.size() > 0)
    {
        parent_->CallAfter(std::bind(&FreeDVReporterDialog::FreeDVReporterDataModel::execQueuedAction_, this));
    }
}
