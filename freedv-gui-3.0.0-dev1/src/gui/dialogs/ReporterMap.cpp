#include "ReporterMap.h"
#include "../util/HorizonPalette.h"
#include "../util/GridSquare.h"
#include "../../config/HorizonLogLink.h"
#include <algorithm>
#include <array>
#include <numbers>
#include <cmath>
#include <locale>
#include <map>
#include <sstream>
#include <wx/dcbuffer.h>
#include <wx/base64.h>
#include <wx/control.h>
#include <wx/graphics.h>
#include <wx/image.h>
#include <wx/mstream.h>
#include <cstring>
#include <wx/intl.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#if wxUSE_WEBREQUEST && wxUSE_XML
#include <wx/xml/xml.h>
#endif
#ifdef HORIZON_WEB_MAP
#include <wx/filesys.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>
#include <wx/webview.h>
#include <wx/wfstream.h>
#include "util/logging/ulog.h"
#endif

namespace
{
#ifdef HORIZON_WEB_MAP
const wxString MapHost = "maps.horizonfreedv.local";
const wxString MapOrigin = "https://" + MapHost + "/";
const wxString MapPage = MapOrigin + "index.html";

class MapResources : public wxWebViewHandler
{
public:
    MapResources() : wxWebViewHandler("horizon-map") { SetVirtualHost(MapHost); }

    wxFSFile* GetFile(const wxString& uri) override
    {
        wxString name;
        if (!uri.StartsWith("horizon-map:", &name))
            return nullptr;
        wxString type;
        if (name == "index.html") type = "text/html";
        else if (name == "map.css" || name == "maplibre-gl.css") type = "text/css";
        else if (name == "map.js" || name == "maplibre-gl-csp.js" || name == "maplibre-gl-csp-worker.js")
            type = "application/javascript";
        else return nullptr;
        wxFileName file(wxStandardPaths::Get().GetExecutablePath());
        file.AppendDir("horizon-map");
        file.SetFullName(name);
        auto stream = new wxFileInputStream(file.GetFullPath());
        if (!stream->IsOk())
        {
            delete stream;
            return nullptr;
        }
        return new wxFSFile(stream, uri, type, wxEmptyString, wxDateTime());
    }
};
#endif

struct Shape
{
    char layer;
    std::vector<std::pair<double, double>> points;
};

using Coordinate = std::pair<double, double>;
const wxColour PskRed("#8E1D2F");
const wxColour PskEdge("#DD767B");
#if wxUSE_WEBREQUEST && wxUSE_XML
constexpr int PskRequestId = -42;
#endif

constexpr int MufWidth = 1440, MufHeight = 720;
constexpr std::array MufBandIds{0, 1, 3, 5, 7, 10, 14, 18, 21, 24, 28, 50};
static_assert(MufBandIds.size() == BAND_OTHER);

wxString MufBandName(FilterFrequency band)
{
    constexpr const char* bands[] = {
        "", "160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m", "6m"
    };
    return band >= BAND_160M && band < BAND_OTHER ? wxString::FromAscii(bands[band]) : wxString();
}

std::optional<Coordinate> LocatorPoint(const wxString& grid)
{
    if (!GridSquare::IsValid(grid)) return std::nullopt;
    double lat, lon;
    GridSquare::ToLatLon(grid, lat, lon);
    if (std::abs(lat) > 90 || std::abs(lon) > 180) return std::nullopt;
    return Coordinate{lon, lat};
}

std::vector<Coordinate> GreatCircle(const wxString& origin, const wxString& destination)
{
    const auto start = LocatorPoint(origin), end = LocatorPoint(destination);
    if (!start || !end) return {};
    const auto [lon1, lat1] = *start;
    const auto [lon2, lat2] = *end;

    constexpr double radians = std::numbers::pi / 180.0;
    const auto unit = [](double lat, double lon) {
        lat *= radians;
        lon *= radians;
        return std::array{std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat)};
    };
    const auto a = unit(lat1, lon1), b = unit(lat2, lon2);
    const double dot = std::clamp(a[0]*b[0] + a[1]*b[1] + a[2]*b[2], -1.0, 1.0);
    std::array tangent{b[0] - dot*a[0], b[1] - dot*a[1], b[2] - dot*a[2]};
    double length = std::hypot(tangent[0], tangent[1], tangent[2]);
    if (length < 1e-10)
    {
        if (dot > 0) return {{lon1, lat1}, {lon1, lat1}};
        tangent = {-std::sin(lon1*radians), std::cos(lon1*radians), 0.0};
        length = 1;
    }
    const double angle = std::acos(dot);
    std::vector<Coordinate> result;
    constexpr int steps = 64;
    for (int i = 0; i <= steps; ++i)
    {
        const double t = angle * i / steps;
        const double cosT = std::cos(t), sinT = std::sin(t) / length;
        const double x = cosT*a[0] + sinT*tangent[0], y = cosT*a[1] + sinT*tangent[1];
        const double z = cosT*a[2] + sinT*tangent[2];
        double lon = i == steps ? lon2 : std::atan2(y, x) / radians;
        const double lat = i == steps ? lat2 : std::atan2(z, std::hypot(x, y)) / radians;
        if (!result.empty()) lon += 360 * std::round((result.back().first - lon) / 360);
        result.emplace_back(lon, lat);
    }
    return result;
}

[[maybe_unused]] void WriteCall(std::ostream& stream, const wxString& call)
{
    stream << '"';
    for (wxUniChar c : call)
    {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '/' || c == '-')
            stream << static_cast<char>(c.GetValue());
    }
    stream << '"';
}

const std::vector<Shape>& WorldShapes()
{
    static const auto shapes = [] {
        constexpr const char* data[] = {
#include "ReporterMapData.inc"
        };
        std::vector<Shape> shapes;
        for (auto line : data)
        {
            std::istringstream coords(line);
            coords.imbue(std::locale::classic());
            Shape shape;
            coords >> shape.layer;
            double lon, lat;
            char comma;
            while (coords >> lon >> comma >> lat)
                shape.points.emplace_back(lon, lat);
            if (shape.points.size() >= 2)
                shapes.push_back(std::move(shape));
        }
        return shapes;
    }();
    return shapes;
}
}

ReporterMap::ReporterMap(wxWindow* parent, std::function<void(const ReporterMapStation&)> select, View view)
    : wxPanel(parent), select_(std::move(select)), view_(view)
{
    SetName(view_ == View::Region ? "reporter.regionMap" : "reporter.stationMap");
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(FromDIP(wxSize(-1, 145)));
    SetToolTip(_("Scroll to zoom, drag to move, click a station to open its QRZ card."));
    Bind(wxEVT_PAINT, &ReporterMap::Paint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        ClampCentre();
#ifdef HORIZON_WEB_MAP
        if (detailedView_)
            detailedView_->SetSize(GetClientRect());
#endif
        Refresh(false);
        e.Skip();
    });
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        StopDetailed(_("Detailed map unavailable. Showing the offline map."));
    }, detailLoadTimer_.GetId());
#if wxUSE_WEBREQUEST
    Bind(wxEVT_WEBREQUEST_STATE, &ReporterMap::OnMufResponse, this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        FetchMuf();
        SyncMuf();
        Refresh(false);
    }, mufTimer_.GetId());
#endif
#if wxUSE_WEBREQUEST && wxUSE_XML
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        FetchPsk();
        RefreshPskPins();
    }, pskTimer_.GetId());
#endif
    Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
        if (e.GetWheelDelta() == 0)
            return;
        double oldX = ScaleX(), oldY = ScaleY();
        auto offset = e.GetPosition() - wxPoint(GetClientSize().x / 2, GetClientSize().y / 2);
        zoom_ = std::clamp(zoom_ * std::pow(1.35, double(e.GetWheelRotation()) / e.GetWheelDelta()), 1.0, view_ == View::Region ? 160.0 : 24.0);
        lon_ += offset.x * (1.0 / oldX - 1.0 / ScaleX());
        lat_ -= offset.y * (1.0 / oldY - 1.0 / ScaleY());
        ClampCentre();
        Refresh(false);
    });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        down_ = last_ = e.GetPosition();
        dragging_ = false;
        if (!HasCapture()) CaptureMouse();
    });
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { dragging_ = false; });
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        if (!HasCapture() || !e.LeftIsDown())
        {
            if (view_ == View::Stations || pskVisible_)
            {
                hover_ = e.GetPosition();
                Refresh(false);
            }
            return;
        }
        hover_.reset();
        auto pos = e.GetPosition();
        if (!dragging_ && std::abs(pos.x - down_.x) + std::abs(pos.y - down_.y) < FromDIP(4))
            return;
        dragging_ = true;
        lon_ -= (pos.x - last_.x) / ScaleX();
        lat_ += (pos.y - last_.y) / ScaleY();
        last_ = pos;
        ClampCentre();
        Refresh(false);
    });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent& event) {
        if (hover_)
        {
            hover_.reset();
            Refresh(false);
        }
        event.Skip();
    });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        if (!HasCapture())
            return;
        ReleaseMouse();
        if (dragging_)
            return;
        std::vector<ReporterMapStation> matches;
        auto radius = FromDIP(9);
        for (const auto& [point, idx] : visiblePins_)
        {
            auto delta = point - e.GetPosition();
            if (delta.x * delta.x + delta.y * delta.y <= radius * radius)
                matches.push_back(pins_[idx].station);
        }
        if (matches.size() == 1)
            select_(matches.front());
        else if (!matches.empty())
        {
            wxMenu menu;
            constexpr int first = 1000;
            for (size_t i = 0; i < matches.size(); ++i)
                menu.Append(first + int(i), wxString::Format("%s   %.4f MHz", matches[i].call, matches[i].frequency / 1e6));
            int selection = GetPopupMenuSelectionFromUser(menu, e.GetPosition());
            if (selection >= first)
                select_(matches.at(selection - first));
        }
    });
}

ReporterMap::~ReporterMap()
{
#if wxUSE_WEBREQUEST && wxUSE_XML
    pskTimer_.Stop();
    if (pskRequest_.IsOk() && pskRequest_.GetState() == wxWebRequest::State_Active)
        pskRequest_.Cancel();
#endif
#if wxUSE_WEBREQUEST
    Unbind(wxEVT_WEBREQUEST_STATE, &ReporterMap::OnMufResponse, this);
    if (mufRequest_.IsOk() && mufRequest_.GetState() == wxWebRequest::State_Active)
        mufRequest_.Cancel();
#endif
}

bool ReporterMap::MufSnapshotAvailable() const
{
    return mufUpdated_.IsValid() && (wxDateTime::Now() - mufUpdated_).GetMinutes() < 15;
}

bool ReporterMap::MufReady() const
{
    return mufVisible_ && mufBand_ > BAND_ALL && mufBand_ < BAND_OTHER &&
        MufSnapshotAvailable() && !mufZones_[mufBand_].empty();
}

wxString ReporterMap::MufDescription() const
{
    if (!mufVisible_) return {};
    const auto band = MufBandName(mufBand_);
    if (band.empty()) return _("Select a band from 160m to 6m to view MUF zones.");
    const auto dial = mufFrequency_ ? wxString::Format(wxS("%s \u00b7 %.3f \u00b7 "), band, mufFrequency_ / 1e6)
        : band + wxS(" \u00b7 ");
    if (mufRegion_ < 0) return dial + _("Set your locator in Reporting to view MUF zones.");
    if (!MufSnapshotAvailable())
    {
        auto status = dial + (mufError_.empty() ? (mufUpdated_.IsValid() ? _("HF+ DXView zones have expired.") : _("Loading HF+ DXView zones...")) : mufError_);
        if (mufUpdated_.IsValid()) status += "  |  " + mufUpdated_.ToUTC().FormatISOTime() + " UTC";
        return status;
    }
    auto description = dial + (MufReady() ? _("MUF zones") : _("No observed zones"));
    description += "  |  " + mufUpdated_.ToUTC().FormatISOTime() + " UTC";
    if (!mufError_.empty()) description += "  |  " + mufError_;
    return description;
}

FilterFrequency ReporterMap::MufBandForFrequency(uint64_t frequency)
{
    const auto band = GetFilterForFrequency(frequency);
    return band == BAND_VHF_UHF && frequency > 54000000 ? BAND_OTHER : band;
}

void ReporterMap::SetMuf(bool visible, int opacity, uint64_t frequency, FilterFrequency band,
    const wxString& locator)
{
    const auto point = LocatorPoint(locator);
    const int region = point
        ? 1000 * std::clamp(static_cast<int>((point->second + 90) / 4), 0, 44) +
                 std::clamp(static_cast<int>((point->first + 180) / 6), 0, 59)
        : -1;
    if (mufVisible_ == visible && (!visible ||
        (mufOpacity_ == opacity && mufFrequency_ == frequency && mufBand_ == band && mufRegion_ == region)))
        return;

    const bool enabling = visible && !mufVisible_;
    const bool opacityChanged = opacity != mufOpacity_;
    const bool bandChanged = band != mufBand_;
    const bool regionChanged = region != mufRegion_;
    mufVisible_ = visible;
    mufOpacity_ = std::clamp(opacity, 0, 100);
    mufFrequency_ = frequency;
    mufBand_ = band;
    if (regionChanged)
    {
        mufRegion_ = region;
        mufZones_ = {};
        mufUpdated_ = wxInvalidDateTime;
        mufLastRequest_ = wxInvalidDateTime;
        mufError_.clear();
    }
#if wxUSE_WEBREQUEST
    if ((!visible || regionChanged) && mufRequest_.IsOk() &&
        mufRequest_.GetState() == wxWebRequest::State_Active)
        mufRequest_.Cancel();
    if (visible && (enabling || bandChanged || regionChanged))
    {
        if (regionChanged) mufRequest_ = wxWebRequest();
        FetchMuf();
        mufTimer_.Start(60 * 1000);
    }
    else if (!visible)
        mufTimer_.Stop();
#else
    mufError_ = _("MUF data unavailable.");
#endif
    const bool rebuild = visible && (enabling || bandChanged || regionChanged);
    if (rebuild) RebuildMufArea();
    else if (visible && opacityChanged) UpdateMufOpacity();
    SyncMuf(rebuild);
    Refresh(false);
}

#if wxUSE_WEBREQUEST
void ReporterMap::FetchMuf()
{
    if (!mufVisible_ || mufRegion_ < 0 || MufBandName(mufBand_).empty() ||
        (mufRequest_.IsOk() && mufRequest_.GetState() == wxWebRequest::State_Active))
        return;
    const auto now = wxDateTime::Now();
    if (mufLastRequest_.IsValid() && (now - mufLastRequest_).GetSeconds() < 55) return;
    if (mufUpdated_.IsValid() && (now - mufUpdated_).GetMinutes() < 5) return;
    mufLastRequest_ = now;
    mufRequest_ = wxWebSession::GetDefault().CreateRequest(this, wxString::Format(
        "https://hf.dxview.org/map/refresh?band=0&alert=0&active=1&id=%d", mufRegion_), mufRegion_);
    if (mufRequest_.IsOk())
    {
        mufRequest_.SetStorage(wxWebRequest::Storage_Memory);
        mufRequest_.Start();
    }
    else mufError_ = _("HF+ DXView zones unavailable.");
}

void ReporterMap::OnMufResponse(wxWebRequestEvent& event)
{
#if wxUSE_XML
    if (event.GetId() == PskRequestId)
    {
        OnPskResponse(event);
        return;
    }
#endif
    if (!mufVisible_ || event.GetId() != mufRegion_ ||
        event.GetState() == wxWebRequest::State_Active || event.GetState() == wxWebRequest::State_Idle ||
        event.GetState() == wxWebRequest::State_Cancelled)
        return;

    constexpr int maxBytes = 2 * 1024 * 1024;
    constexpr double degrees = 180 / std::numbers::pi;
    const auto response = event.GetResponse();
    bool updated = false;
    if (event.GetState() == wxWebRequest::State_Completed && response.GetStatus() == 200 &&
        response.GetContentLength() <= maxBytes)
    {
        const auto json = response.AsString().utf8_string();
        const auto root = HorizonLogLink::Json::Parse(json);
        const auto zones = root.Get("zones").Array();
        if (json.size() <= maxBytes && !root.Get("v").String().empty() && zones.size() <= 20000)
        {
            decltype(mufZones_) observed;
            for (const auto& zone : zones)
            {
                const int id = zone.Get("band").Integer(-1);
                const auto band = std::find(MufBandIds.begin() + 1, MufBandIds.end(), id);
                if (band == MufBandIds.end()) continue;
                const auto positions = zone.Get("digital_perimeter").Array();
                if (positions.size() < 3) continue;
                MufRing ring;
                ring.reserve(positions.size());
                for (const auto& position : positions)
                {
                    const auto pair = position.Array();
                    if (pair.size() != 2) break;
                    const double lat = pair[0].Number(999) * degrees;
                    double lon = pair[1].Number(999) * degrees;
                    if (!std::isfinite(lat) || !std::isfinite(lon) ||
                        std::abs(lat) > 90.06 || std::abs(lon) > 180.06) break;
                    lon = std::clamp(lon, -180.0, 180.0);
                    if (!ring.empty()) lon += 360 * std::round((ring.back().first - lon) / 360);
                    ring.emplace_back(lon, std::clamp(lat, -90.0, 90.0));
                }
                if (ring.size() == positions.size())
                    observed[band - MufBandIds.begin()].push_back(std::move(ring));
            }
            mufZones_ = std::move(observed);
            mufUpdated_ = wxDateTime::Now();
            mufError_.clear();
            updated = true;
        }
    }
    if (!updated) mufError_ = _("HF+ DXView zones unavailable.");
    RebuildMufArea();
    SyncMuf(true);
    Refresh(false);
}
#endif

void ReporterMap::RebuildMufArea()
{
    mufAreaImage_ = wxNullImage;
    mufArea_ = wxNullBitmap;
    mufPng_.clear();
    if (!MufReady()) return;

    constexpr int width = MufWidth, height = MufHeight;
    wxBitmap mask(width, height, 24);
    {
        wxMemoryDC dc(mask);
        dc.SetBackground(*wxBLACK_BRUSH);
        dc.Clear();
        dc.SetBrush(wxBrush(wxColour(195, 195, 195)));
        dc.SetPen(wxPen(*wxWHITE, 3));
        for (const auto& ring : mufZones_[mufBand_])
        {
            std::vector<wxPoint> points;
            points.reserve(ring.size());
            for (const auto& [lon, lat] : ring)
                points.emplace_back(std::lround((lon + 180) * width / 360),
                    std::lround((90 - lat) * height / 180));
            for (const auto offset : {-width, 0, width})
                dc.DrawPolygon(static_cast<int>(points.size()), points.data(), offset);
        }
    }
    const auto maskImage = mask.ConvertToImage();
    wxImage image(width, height);
    const auto amber = HorizonPalette::PttAmber;
    image.SetRGB(wxRect(0, 0, width, height), amber.Red(), amber.Green(), amber.Blue());
    image.InitAlpha();
    for (int i = 0; i < width * height; ++i)
        image.GetAlpha()[i] = maskImage.GetData()[3 * i];
    mufAreaImage_ = image;
    UpdateMufOpacity();
#ifdef HORIZON_WEB_MAP
    wxImage mercator(width, height);
    mercator.InitAlpha();
    const double radians = std::numbers::pi / 180;
    const double limit = std::asinh(std::tan(85 * radians));
    for (int y = 0; y < height; ++y)
    {
        const double projected = limit * (1 - 2 * (y + 0.5) / height);
        const auto index = std::clamp(static_cast<int>((90 - std::atan(std::sinh(projected)) / radians) * height / 180),
            0, height - 1);
        std::memcpy(mercator.GetData() + 3 * width * y, image.GetData() + 3 * width * index, 3 * width);
        std::memcpy(mercator.GetAlpha() + width * y, image.GetAlpha() + width * index, width);
    }
    wxMemoryOutputStream png;
    if (mercator.SaveFile(png, wxBITMAP_TYPE_PNG))
        mufPng_ = wxBase64Encode(png.GetOutputStreamBuffer()->GetBufferStart(), png.GetSize());
#endif
}

void ReporterMap::UpdateMufOpacity()
{
    if (!mufAreaImage_.IsOk() || mufOpacity_ == 0)
    {
        mufArea_ = wxNullBitmap;
        return;
    }
    auto image = mufAreaImage_.Copy();
    auto* alpha = image.GetAlpha();
    const auto size = image.GetSize();
    for (int i = 0; i < size.x * size.y; ++i)
        alpha[i] = alpha[i] * mufOpacity_ / 100;
    mufArea_ = wxBitmap(image);
}

void ReporterMap::SyncMuf(bool updateData)
{
#ifdef HORIZON_WEB_MAP
    if (!detailReady_) return;
    std::ostringstream script;
    script.imbue(std::locale::classic());
    script << "horizonMuf(" << (MufReady() ? "true" : "false") << ',' << mufOpacity_ / 100.0 << ',';
    const auto description = MufDescription().utf8_string();
    script << '"' << wxBase64Encode(description.data(), description.size()).ToStdString() << '"';
    script << ',';
    if (!updateData) script << "null";
    else script << '"' << mufPng_.ToStdString() << '"';
    script << ");";
    detailedView_->RunScriptAsync(wxString::FromUTF8(script.str()));
#else
    (void)updateData;
#endif
}

void ReporterMap::SetPskSpots(bool visible, int minutes, FilterFrequency band)
{
    if (visible == pskVisible_ && minutes == pskMinutes_ && band == pskBand_)
        return;
    pskVisible_ = visible;
    pskMinutes_ = minutes;
    pskBand_ = band;
#if wxUSE_WEBREQUEST && wxUSE_XML
    if (visible)
    {
        FetchPsk();
        if (!pskTimer_.IsRunning()) pskTimer_.Start(30 * 1000);
    }
    else pskTimer_.Stop();
#else
    pskStatus_ = _("PSK Reporter unavailable.");
#endif
    RefreshPskPins();
}

#if wxUSE_WEBREQUEST && wxUSE_XML
void ReporterMap::FetchPsk()
{
    const auto now = wxDateTime::Now();
    if ((pskLastRequest_.IsValid() && (now - pskLastRequest_).GetSeconds() < 300) ||
        (pskRequest_.IsOk() && pskRequest_.GetState() == wxWebRequest::State_Active))
        return;
    pskLastRequest_ = now;
    pskStatus_ = _("Loading FreeDV spots from PSK Reporter...");
    pskRequest_ = wxWebSession::GetDefault().CreateRequest(this,
        "https://retrieve.pskreporter.info/query?mode=FREEDV&flowStartSeconds=-3600&rptlimit=1000&rronly=1&noactive=1",
        PskRequestId);
    if (pskRequest_.IsOk())
    {
        pskRequest_.SetStorage(wxWebRequest::Storage_Memory);
        pskRequest_.Start();
    }
    else pskStatus_ = _("PSK Reporter unavailable.");
}

void ReporterMap::OnPskResponse(wxWebRequestEvent& event)
{
    const auto state = event.GetState();
    if (state == wxWebRequest::State_Active || state == wxWebRequest::State_Idle ||
        state == wxWebRequest::State_Cancelled)
        return;
    const auto response = event.GetResponse();
    const auto since = wxDateTime::Now() - wxTimeSpan::Hours(1);
    constexpr int maxBytes = 2 * 1024 * 1024;
    pskStatus_ = _("PSK Reporter unavailable.");
    if (state == wxWebRequest::State_Completed && response.GetStatus() == 200 &&
        response.GetContentLength() <= maxBytes)
    {
        const auto data = response.AsString().utf8_string();
        wxMemoryInputStream input(data.data(), data.size());
        wxXmlDocument document;
        if (data.size() <= maxBytes && document.Load(input) &&
            document.GetRoot() && document.GetRoot()->GetName() == "receptionReports")
        {
            std::vector<PskSpot> spots;
            for (auto* node = document.GetRoot()->GetChildren(); node; node = node->GetNext())
            {
                if (node->GetName() != "receptionReport" ||
                    node->GetAttribute("mode", "").CmpNoCase("FREEDV") != 0)
                    continue;
                unsigned long long frequency;
                long long seconds;
                if (!node->GetAttribute("frequency", "").ToULongLong(&frequency) || frequency == 0 ||
                    !node->GetAttribute("flowStartSeconds", "").ToLongLong(&seconds) ||
                    seconds < since.GetTicks() || seconds > wxDateTime::Now().GetTicks())
                    continue;
                long snr;
                const auto hasSnr = node->GetAttribute("sNR", node->GetAttribute("snr", "")).ToLong(&snr);
                spots.push_back({
                    node->GetAttribute("senderCallsign", "").Left(32).Upper(),
                    node->GetAttribute("senderLocator", "").Left(8).Upper(),
                    node->GetAttribute("receiverCallsign", "").Left(32).Upper(),
                    node->GetAttribute("receiverLocator", "").Left(8).Upper(),
                    frequency, wxDateTime(static_cast<time_t>(seconds)),
                    hasSnr ? std::optional<long>(snr) : std::nullopt
                });
            }
            pskSpots_ = std::move(spots);
            pskStatus_.clear();
            pskUpdated_ = wxDateTime::Now();
        }
    }
    RefreshPskPins();
}
#endif

void ReporterMap::RefreshPskPins()
{
    pskPins_.clear();
    if (pskVisible_)
    {
        const auto since = wxDateTime::Now() - wxTimeSpan::Minutes(pskMinutes_);
        std::map<wxString, std::pair<const PskSpot*, bool>> latest;
        const auto remember = [&latest](const wxString& call, const wxString& grid,
            const PskSpot& spot, bool sender) {
            if (call.empty() || !LocatorPoint(grid)) return;
            const auto previous = latest.find(call);
            if (previous == latest.end() || previous->second.first->time < spot.time)
                latest[call] = {&spot, sender};
        };
        for (const auto& spot : pskSpots_)
        {
            if (spot.time < since ||
                (pskBand_ != BAND_ALL && GetFilterForFrequency(spot.frequency) != pskBand_))
                continue;
            remember(spot.sender, spot.senderGrid, spot, true);
            remember(spot.receiver, spot.receiverGrid, spot, false);
        }
        for (const auto& [call, entry] : latest)
        {
            const auto [spot, sender] = entry;
            const auto& grid = sender ? spot->senderGrid : spot->receiverGrid;
            const auto [lon, lat] = *LocatorPoint(grid);
            auto details = wxString::Format("%s  %s  %s", call, sender ? "TX" : "RX", grid);
            details += "\n" + wxString::Format(wxS("TX %s %s  \u2192  RX %s %s"),
                spot->sender, spot->senderGrid, spot->receiver, spot->receiverGrid);
            details += "\n" + wxString::Format("FreeDV  %.6f MHz", spot->frequency / 1e6);
            if (spot->snr) details += wxString::Format("  %+.0f dB", static_cast<double>(*spot->snr));
            const auto utc = spot->time.ToUTC();
            details += "\n" + utc.FormatISODate() + " " + utc.FormatISOTime() + " UTC";
            pskPins_.push_back({lon, lat, std::move(details), call});
        }
    }
    SyncPsk();
    Refresh(false);
}

wxString ReporterMap::PskDescription() const
{
    if (!pskVisible_) return {};
    auto status = pskStatus_;
    if (status.empty())
        status = pskPins_.empty() ? _("No FreeDV spots for this filter.") : _("PSK Reporter");
    if (pskUpdated_.IsValid())
        status += "  |  " + pskUpdated_.ToUTC().FormatISOTime() + " UTC";
    return status;
}

void ReporterMap::SyncPsk()
{
#ifdef HORIZON_WEB_MAP
    if (!detailReady_) return;
    std::ostringstream script;
    script.imbue(std::locale::classic());
    script << "horizonPsk([";
    const char* separator = "";
    for (const auto& pin : pskPins_)
    {
        const auto details = pin.details.utf8_string();
        const auto call = pin.call.utf8_string();
        script << separator << "{lon:" << pin.lon << ",lat:" << pin.lat << ",details:\""
               << wxBase64Encode(details.data(), details.size()).ToStdString() << "\",call:\""
               << wxBase64Encode(call.data(), call.size()).ToStdString() << "\"}";
        separator = ",";
    }
    const auto status = PskDescription();
    const auto utf8 = status.utf8_string();
    script << "],\"" << wxBase64Encode(utf8.data(), utf8.size()).ToStdString() << "\");";
    detailedView_->RunScriptAsync(wxString::FromUTF8(script.str()));
#endif
}

void ReporterMap::SetStations(std::vector<ReporterMapStation> stations, bool hamDvOnly)
{
    if (stations_ == stations && hamDvOnly_ == hamDvOnly)
        return;
    hamDvOnly_ = hamDvOnly;
    stations_ = std::move(stations);
    ++pinsRevision_;
    pins_.clear();
    for (const auto& station : stations_)
    {
        if (!GridSquare::IsValid(station.grid))
            continue;
        double lat, lon;
        GridSquare::ToLatLon(station.grid, lat, lon);
        if (std::abs(lon) <= 180 && std::abs(lat) <= 90)
            pins_.push_back({station, lat, lon});
    }
    visiblePins_.clear();
    SyncDetailed();
    Refresh(false);
}

bool ReporterMap::HasVisibleRoute() const
{
    return view_ != View::Region && !route_.empty() &&
        (view_ == View::Route || !hamDvOnly_ || std::any_of(stations_.begin(), stations_.end(),
            [this](const ReporterMapStation& station) {
                return station.hamDv && station.call == selected_ && station.grid == selectedGrid_;
            }));
}

void ReporterMap::SetSelected(const wxString& call, const wxString& grid,
    const wxString& home, const wxString& homeGrid)
{
    if (selected_ == call && selectedGrid_ == grid && home_ == home && homeGrid_ == homeGrid)
        return;
    selected_ = call;
    selectedGrid_ = grid;
    home_ = home;
    homeGrid_ = homeGrid;
    if (view_ == View::Region)
        region_ = LocatorPoint(selectedGrid_);
    else
        route_ = GreatCircle(homeGrid_, selectedGrid_);
    if (view_ != View::Stations)
        ResetView();
    else
    {
        SyncDetailed();
        Refresh(false);
    }
}

void ReporterMap::SetViewMode(View view)
{
    if (view == view_) return;
    view_ = view;
    visiblePins_.clear();
    ResetView();
}

void ReporterMap::SetOptions(bool grid, bool borders, bool labels, bool txOnly, bool light, bool detailed)
{
    grid_ = grid;
    borders_ = borders;
    labels_ = labels;
    txOnly_ = txOnly;
    light_ = light;
    SetDetailed(detailed);
    SyncDetailed();
    visiblePins_.clear();
    Refresh(false);
}

void ReporterMap::ResetView()
{
    zoom_ = 1;
    lon_ = lat_ = 0;
    if (view_ == View::Route && !route_.empty())
    {
        double west = route_.front().first, east = west;
        double south = route_.front().second, north = south;
        for (auto [lon, lat] : route_)
        {
            west = std::min(west, lon);
            east = std::max(east, lon);
            south = std::min(south, lat);
            north = std::max(north, lat);
        }
        lon_ = std::remainder((west + east) * 0.5, 360.0);
        lat_ = (south + north) * 0.5;
        zoom_ = std::clamp(std::min(295.0 / std::max(1.0, east - west),
                                  140.0 / std::max(1.0, north - south)), 1.0, 18.0);
        ClampCentre();
    }
    else if (view_ == View::Region && region_)
    {
        lon_ = region_->first;
        lat_ = region_->second;
        zoom_ = selectedGrid_.length() >= 6 ? 48 : 24;
        ClampCentre();
    }
    SyncDetailed(true);
    Refresh(false);
}

void ReporterMap::SetDetailed(bool enabled)
{
    if (detailedRequested_ == enabled)
        return;
    detailedRequested_ = enabled;
    if (!enabled)
    {
        StopDetailed(wxEmptyString);
        return;
    }
#ifdef HORIZON_WEB_MAP
    if (!wxWebView::IsBackendAvailable(wxWebViewBackendEdge))
    {
        StopDetailed(_("Detailed map needs Microsoft Edge WebView2."));
        return;
    }
    auto config = wxWebView::NewConfiguration(wxWebViewBackendEdge);
    config.SetDataPath(wxStandardPaths::Get().GetUserLocalDataDir() + "/ReporterMap");
    detailedView_ = wxWebView::New(config);
    if (!detailedView_)
    {
        StopDetailed(_("Detailed map could not start."));
        return;
    }
    detailedView_->RegisterHandler(wxSharedPtr<wxWebViewHandler>(new MapResources()));
    detailedView_->AddScriptMessageHandler("wxHorizonMap");
    detailedView_->Bind(wxEVT_WEBVIEW_NAVIGATING, [](wxWebViewEvent& event) {
        if (event.GetURL() != MapPage && event.GetURL() != "about:blank")
            event.Veto();
    });
    detailedView_->Bind(wxEVT_WEBVIEW_NEWWINDOW, [](wxWebViewEvent& event) {
        auto url = event.GetURL();
        if (url.StartsWith("https://www.openstreetmap.org/") || url.StartsWith("https://openfreemap.org/"))
            wxLaunchDefaultBrowser(url);
        event.Veto();
    });
    detailedView_->Bind(wxEVT_WEBVIEW_SCRIPT_MESSAGE_RECEIVED, [this](wxWebViewEvent& event) {
        if (event.GetEventObject() != detailedView_)
            return;
        auto message = event.GetString();
        if (message == "ready")
        {
            log_info("Detailed map loaded (%s)", view_ == View::Region ? "region" : view_ == View::Route ? "route" : "stations");
            detailReady_ = true;
            detailLoadTimer_.Stop();
            detailStatus_.clear();
            detailedView_->SetLabel(view_ == View::Region ? "Detailed station region" : "Detailed station map");
            detailedView_->SetSize(GetClientRect());
            detailedView_->Show();
            SyncDetailed(true);
            SyncMuf(true);
            SyncPsk();
        }
        else if (message == "unavailable")
        {
            StopDetailed(_("Detailed map unavailable. Showing the offline map."));
        }
        else if (message.StartsWith("map-status:"))
        {
            log_info("Detailed map: %s", (const char*)message.Mid(11).Left(180).utf8_str());
        }
        else
        {
            wxString target;
            if (!detailReady_ || !message.StartsWith("select:", &target))
                return;
            unsigned long revision, index;
            if (target.BeforeFirst(':').ToULong(&revision) && target.AfterFirst(':').ToULong(&index) &&
                revision == pinsRevision_ && index < pins_.size() && (!txOnly_ || pins_[index].station.transmitting))
                select_(pins_[index].station);
        }
    });
    detailedView_->Bind(wxEVT_WEBVIEW_ERROR, [this](wxWebViewEvent& event) {
        if (event.GetEventObject() == detailedView_ && event.GetURL() == MapPage)
        {
            log_warn("Could not open the detailed map page: %s", (const char*)event.GetString().utf8_str());
            StopDetailed(_("Detailed map unavailable. Showing the offline map."));
        }
    });
    if (!detailedView_->Create(this, wxID_ANY, MapPage, wxDefaultPosition, GetClientSize()))
    {
        StopDetailed(_("Detailed map could not start."));
        return;
    }
    detailedView_->SetName(view_ == View::Region ? "reporter.detailedRegion" : "reporter.detailedMap");
    detailedView_->SetLabel("Loading detailed map");
    detailedView_->EnableContextMenu(false);
    detailedView_->EnableAccessToDevTools(false);
    detailedView_->Show();
    detailStatus_ = _("Loading detailed map...");
    detailLoadTimer_.StartOnce(23000);
#else
    StopDetailed(_("Detailed map is unavailable in this build."));
#endif
    Refresh(false);
}

void ReporterMap::StopDetailed(const wxString& message)
{
    detailLoadTimer_.Stop();
    detailReady_ = false;
#ifdef HORIZON_WEB_MAP
    if (detailedView_)
    {
        auto view = detailedView_;
        detailedView_ = nullptr;
        view->Hide();
        view->CallAfter([view]() { view->Destroy(); });
    }
#endif
    detailStatus_ = message;
    Refresh(false);
}

void ReporterMap::SyncDetailed(bool recenter)
{
#ifdef HORIZON_WEB_MAP
    if (!detailReady_)
        return;

    std::ostringstream script;
    script.imbue(std::locale::classic());
    script << "horizonUpdate([";
    bool first = true;
    for (size_t i = 0; view_ == View::Stations && i < pins_.size(); ++i)
    {
        const auto& pin = pins_[i];
        if (txOnly_ && !pin.station.transmitting && pin.station.call != selected_)
            continue;
        if (!first) script << ',';
        first = false;
        script << "{id:" << i << ",revision:" << pinsRevision_ << ",lon:" << pin.lon << ",lat:" << pin.lat
               << ",tx:" << std::boolalpha << pin.station.transmitting
               << ",onDial:" << pin.station.onDial
               << ",selected:" << (pin.station.call == selected_) << ",age:" << pin.station.ageMinutes;
        if (pin.station.hamDv)
        {
            const auto& colour = pin.station.transmitting ? HorizonPalette::HamDvTx : HorizonPalette::HamDvRx;
            script << ",hamDvColour:\"" << colour.GetAsString(wxC2S_HTML_SYNTAX).ToStdString() << '"';
        }
        script << ",last:";
        WriteCall(script, pin.station.activity.IsValid() ? pin.station.activity.FormatISOTime() : wxString());
        script << ",call:";
        WriteCall(script, pin.station.call);
        script << '}';
    }
    script << "]," << std::boolalpha << grid_ << ',' << borders_ << ',' << labels_ << ",[";
    if (HasVisibleRoute())
    {
        for (size_t i = 0; i < route_.size(); ++i)
        {
            if (i > 0) script << ',';
            const auto [lon, lat] = route_[i];
            script << '[' << lon << ',' << std::clamp(lat, -85.0, 85.0) << ']';
        }
    }
    script << "],";
    WriteCall(script, home_.empty() ? wxString("Station") : home_);
    script << ',';
    WriteCall(script, selected_);
    script << ',' << recenter << ',';
    if (view_ == View::Region && region_)
    {
        script << '[' << region_->first << ',' << std::clamp(region_->second, -85.0, 85.0)
               << ',' << (selectedGrid_.length() >= 6 ? 8 : 7) << ',';
        WriteCall(script, selectedGrid_.Upper());
        script << ']';
    }
    else
        script << "null";
    script << ',' << int(view_) << ',';
    WriteCall(script, view_ == View::Stations && HasVisibleRoute()
        ? wxString::Format(wxS("%.0f km  \u00B7  %s"),
            GridSquare::DistanceInKm(homeGrid_, selectedGrid_),
            GridSquare::FormatBearing(GridSquare::BearingInDegrees(homeGrid_, selectedGrid_)))
        : wxString());
    script << ");";
    detailedView_->RunScriptAsync(wxString::FromUTF8(script.str()));
#else
    (void)recenter;
#endif
}

double ReporterMap::ScaleX() const
{
    return std::max(0.01, GetClientSize().x / 360.0 * zoom_);
}

double ReporterMap::ScaleY() const
{
    return std::max(0.01, GetClientSize().y / 180.0 * zoom_);
}

wxPoint ReporterMap::Project(double lon, double lat) const
{
    auto size = GetClientSize();
    return {int(std::lround(size.x * 0.5 + (lon - lon_) * ScaleX())),
            int(std::lround(size.y * 0.5 - (lat - lat_) * ScaleY()))};
}

void ReporterMap::ClampCentre()
{
    auto size = GetClientSize();
    double lonLimit = std::max(0.0, 180 - size.x / (2 * ScaleX()));
    double latLimit = std::max(0.0, 90 - size.y / (2 * ScaleY()));
    lon_ = view_ != View::Stations ? std::remainder(lon_, 360.0) : std::clamp(lon_, -lonLimit, lonLimit);
    lat_ = std::clamp(lat_, -latLimit, latLimit);
}

void ReporterMap::Paint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    const bool useMufPalette = mufVisible_ && !light_;
    const wxColour ocean = light_ ? wxColour("#D9ECF8") : wxColour(useMufPalette ? "#0C1B2E" : "#101F33");
    const wxColour land = light_ ? wxColour("#BED4B7") : wxColour(useMufPalette ? "#112439" : "#244A44");
    const wxColour outline = light_ ? wxColour("#739783") : wxColour(useMufPalette ? "#46677E" : "#4E7C72");
    const wxColour text = light_ ? wxColour("#142F49") : wxColour("#F1F6FC");
    dc.SetBackground(wxBrush(ocean));
    dc.Clear();

    const int firstCopy = view_ != View::Stations ? -1 : 0;
    const int lastCopy = view_ != View::Stations ? 1 : 0;
    for (int copy = firstCopy; copy <= lastCopy; ++copy)
    {
        if (copy != 0 && std::abs(lon_ - 360 * copy) >= 180 + 180 / zoom_)
            continue;
        const double shift = 360 * copy;
        for (char layer : {'L', 'W', 'B'})
        {
            if (layer == 'B' && !borders_)
                continue;
            dc.SetPen(wxPen(outline));
            dc.SetBrush(wxBrush(layer == 'W' ? ocean : land));
            for (const auto& shape : WorldShapes())
            {
                if (shape.layer != layer)
                    continue;
                std::vector<wxPoint> points;
                points.reserve(shape.points.size());
                for (auto [lon, lat] : shape.points)
                    points.push_back(Project(lon + shift, lat));
                if (layer == 'B')
                    dc.DrawLines(int(points.size()), points.data());
                else
                    dc.DrawPolygon(int(points.size()), points.data());
            }
        }
        if (grid_)
        {
            dc.SetPen(wxPen(light_ ? wxColour("#95ACB7") : wxColour(useMufPalette ? "#2E455C" : "#40566B"), 1, wxPENSTYLE_DOT));
            for (int lon = -180; lon <= 180; lon += 30)
                dc.DrawLine(Project(lon + shift, -90), Project(lon + shift, 90));
            for (int lat = -60; lat <= 60; lat += 30)
                dc.DrawLine(Project(-180 + shift, lat), Project(180 + shift, lat));
        }
    }
    if (MufReady() && mufOpacity_ > 0 && mufArea_.IsOk())
    {
        std::unique_ptr<wxGraphicsContext> graphics(wxGraphicsContext::Create(dc));
        if (graphics)
        {
            for (int copy = firstCopy; copy <= lastCopy; ++copy)
            {
                const auto corner = Project(-180 + 360 * copy, 90);
                graphics->DrawBitmap(mufArea_, corner.x, corner.y, 360 * ScaleX(), 180 * ScaleY());
            }
            graphics->Flush();
        }
    }
    if (HasVisibleRoute())
    {
        const double shift = 360 * std::round((lon_ - route_.front().first) / 360);
        for (const auto offset : {shift - 360, shift, shift + 360})
        {
            std::vector<wxPoint> line;
            for (auto [lon, lat] : route_) line.push_back(Project(lon + offset, lat));
            if (view_ == View::Route)
            {
                dc.SetPen(wxPen(ocean, FromDIP(5)));
                dc.DrawLines(static_cast<int>(line.size()), line.data());
            }
            dc.SetPen(wxPen(HorizonPalette::Waiting, FromDIP(view_ == View::Route ? 3 : 1)));
            dc.DrawLines(static_cast<int>(line.size()), line.data());
            dc.SetTextBackground(ocean);
            dc.SetBackgroundMode(wxBRUSHSTYLE_SOLID);
            const auto marker = [&](const wxPoint& point, const wxColour& colour, const wxString& name, int y) {
                dc.SetPen(wxPen(ocean, 2));
                dc.SetBrush(wxBrush(colour));
                dc.DrawCircle(point, FromDIP(5));
                dc.SetTextForeground(colour);
                const auto extent = dc.GetTextExtent(name);
                const int x = point.x + extent.x + FromDIP(9) <= GetClientSize().x
                    ? point.x + FromDIP(8) : point.x - extent.x - FromDIP(8);
                dc.DrawText(name, x, point.y + FromDIP(y));
            };
            marker(line.front(), HorizonPalette::Waiting, home_.empty() ? wxString("Station") : home_, -16);
            if (view_ == View::Route)
                marker(line.back(), HorizonPalette::Selected, selected_, 4);
            else if (GetClientRect().Contains(line[line.size() / 2]))
            {
                const auto info = wxString::Format(wxS("%.0f km  \u00B7  %s"),
                    GridSquare::DistanceInKm(homeGrid_, selectedGrid_),
                    GridSquare::FormatBearing(GridSquare::BearingInDegrees(homeGrid_, selectedGrid_)));
                marker(line[line.size() / 2], HorizonPalette::Waiting, info, 5);
            }
        }
    }
    if (view_ == View::Region && region_)
    {
        const double lon = region_->first + 360 * std::round((lon_ - region_->first) / 360);
        const auto point = Project(lon, region_->second);
        dc.SetPen(wxPen(HorizonPalette::Selected, FromDIP(1)));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.DrawCircle(point, FromDIP(13));
        dc.SetBrush(wxBrush(HorizonPalette::Selected));
        dc.SetPen(wxPen(ocean, FromDIP(2)));
        dc.DrawCircle(point, FromDIP(6));
        dc.SetTextForeground(text);
        dc.SetTextBackground(ocean);
        dc.SetBackgroundMode(wxBRUSHSTYLE_SOLID);
        const wxString caption = selected_ + "  " + selectedGrid_.Upper();
        const int extent = dc.GetTextExtent(caption).x;
        const int x = point.x + extent + FromDIP(16) <= GetClientSize().x
            ? point.x + FromDIP(15) : point.x - extent - FromDIP(15);
        dc.DrawText(caption, x, point.y - FromDIP(10));
    }
    else if ((view_ == View::Region && !region_) || (view_ == View::Route && route_.empty()))
    {
        const wxString message = view_ == View::Route && !selected_.empty() &&
                GridSquare::IsValid(selectedGrid_)
            ? _("Set your own locator in Reporting to show the route.")
            : _("Select a station with a valid locator.");
        dc.SetTextForeground(text);
        dc.SetTextBackground(ocean);
        dc.SetBackgroundMode(wxBRUSHSTYLE_SOLID);
        const wxSize size = GetClientSize(), extent = dc.GetTextExtent(message);
        dc.DrawText(message, std::max(FromDIP(6), (size.x - extent.x) / 2), (size.y - extent.y) / 2);
    }
    visiblePins_.clear();
    auto hovered = pins_.size();
    wxArrayString nearby;
    const auto recordNearby = [&nearby](const wxString& call) {
        if (nearby.Index(call) == wxNOT_FOUND) nearby.Add(call);
    };
    int closest = FromDIP(12) * FromDIP(12);
    for (int pass = 0; pass < 2; ++pass)
    {
        for (size_t i = 0; view_ == View::Stations && i < pins_.size(); ++i)
        {
            const auto& pin = pins_[i];
            const bool selected = pin.station.call == selected_;
            if (selected != (pass == 1) || (txOnly_ && !pin.station.transmitting && !selected))
                continue;
            const auto pos = Project(pin.lon, pin.lat);
            if (!GetClientRect().Contains(pos))
                continue;
            visiblePins_.emplace_back(pos, i);
            const int radius = FromDIP(selected ? 9 : 6);
            const auto colour = pin.station.hamDv
                ? (pin.station.transmitting ? HorizonPalette::HamDvTx : HorizonPalette::HamDvRx)
                : pin.station.transmitting
                    ? (pin.station.onDial ? HorizonPalette::PttAmber : HorizonPalette::LiveTx)
                    : HorizonPalette::Selected;
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(HorizonPalette::Banner));
            dc.DrawCircle(pos, radius + FromDIP(2));
            dc.SetPen(wxPen(wxColour("#E3FAFF"), FromDIP(selected ? 2 : 1)));
            dc.SetBrush(wxBrush(colour));
            dc.DrawCircle(pos, radius);
            if (hover_)
            {
                const auto delta = pos - *hover_;
                const int distance = delta.x * delta.x + delta.y * delta.y;
                const auto hitRadius = FromDIP(12);
                if (distance < hitRadius * hitRadius) recordNearby(pin.station.call);
                if (distance < closest)
                {
                    closest = distance;
                    hovered = i;
                }
            }
        }
    }

    dc.SetFont(GetFont().Bold());
    std::vector<wxRect> labels;
    const auto drawLabel = [&](const wxPoint& pos, const Pin& pin, bool priority, bool selected) {
        const auto extent = dc.GetTextExtent(pin.station.call);
        const int gap = FromDIP(selected ? 13 : 10);
        wxRect box(pos.x + gap, pos.y - extent.y - FromDIP(2),
            extent.x + FromDIP(8), extent.y + FromDIP(4));
        const auto area = GetClientSize();
        if (box.GetRight() >= area.x)
            box.x = pos.x - box.width - gap;
        box.x = std::clamp(box.x, 0, std::max(0, area.x - box.width));
        box.y = std::clamp(box.y, 0, std::max(0, area.y - box.height));
        const auto overlaps = [&labels](const wxRect& candidate) {
            return std::any_of(labels.begin(), labels.end(),
                [&candidate](const wxRect& other) { return candidate.Intersects(other); });
        };
        if (overlaps(box))
        {
            const int xLeft = std::max(0, pos.x - gap - box.width);
            const int xRight = std::min(pos.x + gap, std::max(0, area.x - box.width));
            const int below = std::min(pos.y + gap, std::max(0, area.y - box.height));
            const wxPoint alternatives[] = {{xLeft, box.y}, {xRight, box.y}, {xRight, below}, {xLeft, below}};
            const auto available = std::find_if(std::begin(alternatives), std::end(alternatives),
                [&](const wxPoint& point) { return !overlaps(wxRect(point, box.GetSize())); });
            if (available == std::end(alternatives)) return;
            box.SetPosition(*available);
        }

        const auto colour = pin.station.hamDv
            ? (pin.station.transmitting ? HorizonPalette::HamDvTx : HorizonPalette::HamDvRx)
            : selected ? HorizonPalette::Selected :
            pin.station.onDial ? HorizonPalette::PttAmber : pin.station.transmitting ? HorizonPalette::LiveTx : HorizonPalette::Text;
        dc.SetPen(wxPen(priority ? colour : HorizonPalette::Border));
        dc.SetBrush(wxBrush(HorizonPalette::Banner));
        dc.DrawRoundedRectangle(box, FromDIP(4));
        dc.SetTextForeground(colour);
        dc.SetBackgroundMode(wxBRUSHSTYLE_TRANSPARENT);
        dc.DrawText(pin.station.call, box.x + FromDIP(4), box.y + FromDIP(2));
        labels.push_back(box);
    };
    // Reserve space for the selected and hovered labels before drawing neighbours.
    for (auto it = visiblePins_.rbegin(); it != visiblePins_.rend(); ++it)
    {
        const auto& [pos, i] = *it;
        if (pins_[i].station.call == selected_)
        {
            drawLabel(pos, pins_[i], true, true);
            break;
        }
    }
    const bool overMuf = mufVisible_ && hover_ && hover_->y >= GetClientSize().y - FromDIP(26);
    const auto hoverText = overMuf ? _("Observed digital propagation from your locator. Data from HF+ DXView / NG0E.") :
        hovered < pins_.size() && pins_[hovered].station.activity.IsValid()
        ? pins_[hovered].station.call + "  " + pins_[hovered].station.activity.FormatISOTime()
        : _("Scroll to zoom, drag to move, click a station to open its QRZ card.");
    for (const auto& [pos, i] : visiblePins_)
        if (i == hovered && pins_[i].station.call != selected_)
            drawLabel(pos, pins_[i], true, false);
    for (const auto& [pos, i] : visiblePins_)
        if (i != hovered && pins_[i].station.call != selected_ && pins_[i].station.onDial)
            drawLabel(pos, pins_[i], true, false);
    if (labels_)
        for (const auto& [pos, i] : visiblePins_)
            if (i != hovered && pins_[i].station.call != selected_ && !pins_[i].station.onDial)
                drawLabel(pos, pins_[i], false, false);
    if (!detailStatus_.empty())
    {
        dc.SetTextForeground(text);
        dc.SetTextBackground(ocean);
        dc.SetBackgroundMode(wxBRUSHSTYLE_SOLID);
        dc.DrawText(detailStatus_, FromDIP(8), FromDIP(8));
    }
    if (mufVisible_)
    {
        dc.SetTextForeground(HorizonPalette::Text);
        dc.SetBackgroundMode(wxBRUSHSTYLE_TRANSPARENT);
        dc.SetFont(GetFont().Bold());
        const int pad = FromDIP(6);
        const int swatch = FromDIP(8);
        const auto size = GetClientSize();
        const int height = dc.GetCharHeight() + 2 * pad;
        const int y = std::max(0, size.y - height);
        const auto line = wxControl::Ellipsize(MufDescription(), dc, wxELLIPSIZE_END,
            std::max(1, size.x - 4 * pad - swatch));
        const int width = dc.GetTextExtent(line).x;
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(HorizonPalette::Banner));
        dc.DrawRectangle(0, y, size.x, height);
        if (MufReady())
        {
            dc.SetBrush(wxBrush(HorizonPalette::PttAmber));
            dc.DrawRoundedRectangle(pad, y + (height - swatch) / 2, swatch, swatch, FromDIP(2));
        }
        dc.DrawText(line, std::max(2 * pad + swatch, (size.x - width) / 2), y + pad);
    }
    if (!pskVisible_)
    {
        const auto tip = nearby.size() > 1 ? wxJoin(nearby, '\n') : hoverText;
        if (GetToolTipText() != tip) SetToolTip(tip);
        return;
    }

    const PskPin* pskHovered = nullptr;
    const int radius = FromDIP(7);
    int pskClosest = FromDIP(11) * FromDIP(11);
    dc.SetPen(wxPen(PskEdge, FromDIP(1)));
    dc.SetBrush(wxBrush(PskRed));
    for (const auto& pin : pskPins_)
    {
        const auto lon = pin.lon + 360 * std::round((lon_ - pin.lon) / 360);
        const auto pos = Project(lon, pin.lat);
        if (!GetClientRect().Contains(pos)) continue;
        const wxPoint polygon[] = {{pos.x, pos.y - radius}, {pos.x + radius, pos.y},
            {pos.x, pos.y + radius}, {pos.x - radius, pos.y}};
        dc.DrawPolygon(4, polygon);
        if (!hover_) continue;
        const auto delta = pos - *hover_;
        const int distance = delta.x * delta.x + delta.y * delta.y;
        const auto hitRadius = FromDIP(11);
        if (distance < hitRadius * hitRadius) recordNearby(pin.call);
        if (distance < pskClosest)
        {
            pskClosest = distance;
            pskHovered = &pin;
        }
    }

    const auto nativeTip = pskHovered ? wxString() : nearby.size() > 1 ? wxJoin(nearby, '\n') : hoverText;
    if (GetToolTipText() != nativeTip) SetToolTip(nativeTip);
    for (const bool hovering : {false, true})
    {
        if (hovering && !pskHovered) continue;
        auto message = hovering ? pskHovered->details : PskDescription();
        if (hovering && nearby.size() > 1)
            message += "\n" + _("Nearby stations") + "\n" + wxJoin(nearby, ' ');
        if (message.empty()) continue;
        const int pad = FromDIP(8);
        const auto size = GetClientSize();
        const auto lines = wxSplit(message, '\n');
        const int lineHeight = dc.GetCharHeight() + FromDIP(3);
        int width = 0;
        for (const auto& line : lines) width = std::max(width, dc.GetTextExtent(line).x);
        width = std::min(width + 2 * pad, std::max(1, size.x - 2 * pad));
        const int height = static_cast<int>(lines.size()) * lineHeight + 2 * pad;
        const int x = hovering ? std::clamp(hover_->x + radius, 0, std::max(0, size.x - width)) : pad;
        const int y = hovering ? std::clamp(hover_->y - height - pad, 0, std::max(0, size.y - height)) : pad;
        dc.SetBackgroundMode(wxBRUSHSTYLE_TRANSPARENT);
        dc.SetPen(wxPen(HorizonPalette::Border, FromDIP(1)));
        dc.SetBrush(wxBrush(HorizonPalette::Banner));
        dc.SetTextForeground(HorizonPalette::PttAmber);
        dc.DrawRoundedRectangle(x, y, width, height, FromDIP(5));
        int lineY = y + pad;
        for (const auto& line : lines)
        {
            dc.DrawText(wxControl::Ellipsize(line, dc, wxELLIPSIZE_END,
                std::max(1, width - 2 * pad)), x + pad, lineY);
            lineY += lineHeight;
        }
    }
}
