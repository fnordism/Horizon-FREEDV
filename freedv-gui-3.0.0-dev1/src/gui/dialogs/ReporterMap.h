#ifndef HORIZON_REPORTER_MAP_H
#define HORIZON_REPORTER_MAP_H
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>
#include <wx/panel.h>
#include <wx/bitmap.h>
#include <wx/image.h>
#include "filter_frequency.h"
#include <wx/datetime.h>
#include <wx/timer.h>
#if wxUSE_WEBREQUEST
#include <wx/webrequest.h>
#endif

class wxWebView;

struct ReporterMapStation
{
    wxString call;
    wxString grid;
    uint64_t frequency;
    bool transmitting;
    wxString mode;
    wxDateTime activity;
    int ageMinutes = 0;
    bool onDial = false;
    bool hamDv = false;
    bool operator==(const ReporterMapStation&) const = default;
};

class ReporterMap : public wxPanel
{
public:
    enum class View { Stations, Route, Region };
    ReporterMap(wxWindow* parent, std::function<void(const ReporterMapStation&)> select,
        View view = View::Stations);
    ~ReporterMap() override;
    void SetStations(std::vector<ReporterMapStation> stations, bool hamDvOnly = false);
    void SetSelected(const wxString& call, const wxString& grid = {},
        const wxString& home = {}, const wxString& homeGrid = {});
    void SetViewMode(View view);
    void SetOptions(bool grid, bool borders, bool labels, bool txOnly, bool light, bool detailed);
    void ResetView();
    static FilterFrequency MufBandForFrequency(uint64_t frequency);
    void SetMuf(bool visible, int opacity, uint64_t frequency, FilterFrequency band,
        const wxString& locator);
    void SetPskSpots(bool visible, int minutes, FilterFrequency band = BAND_ALL);
    wxString MufDescription() const;

private:
    struct Pin
    {
        ReporterMapStation station;
        double lat;
        double lon;
    };
    std::function<void(const ReporterMapStation&)> select_;
    std::vector<ReporterMapStation> stations_;
    std::vector<Pin> pins_;
    std::vector<std::pair<wxPoint, size_t>> visiblePins_;
    wxString selected_, selectedGrid_, home_, homeGrid_;
    View view_;
    std::optional<std::pair<double, double>> region_;
    std::vector<std::pair<double, double>> route_;
    bool hamDvOnly_ = false;
    bool HasVisibleRoute() const;
    double zoom_ = 1;
    double lon_ = 0;
    double lat_ = 0;
    bool grid_ = true, borders_ = true, labels_ = false, txOnly_ = false, light_ = false;
    bool dragging_ = false;
    wxPoint down_, last_;
    std::optional<wxPoint> hover_;
    wxWebView* detailedView_ = nullptr;
    bool detailedRequested_ = false;
    bool detailReady_ = false;
    wxString detailStatus_;
    wxTimer detailLoadTimer_{this};
    unsigned long pinsRevision_ = 0;
    using MufRing = std::vector<std::pair<double, double>>;
    bool mufVisible_ = false;
    int mufOpacity_ = 60;
    uint64_t mufFrequency_ = 0;
    FilterFrequency mufBand_ = BAND_OTHER;
    int mufRegion_ = -1;
    std::array<std::vector<MufRing>, BAND_OTHER> mufZones_;
    wxImage mufAreaImage_;
    wxBitmap mufArea_;
    wxString mufPng_;
    wxDateTime mufUpdated_;
    wxDateTime mufLastRequest_;
    wxTimer mufTimer_{this};
    wxString mufError_;
#if wxUSE_WEBREQUEST
    wxWebRequest mufRequest_;
    void FetchMuf();
    void OnMufResponse(wxWebRequestEvent& event);
#endif
    bool MufReady() const;
    bool MufSnapshotAvailable() const;
    void RebuildMufArea();
    void UpdateMufOpacity();
    void SyncMuf(bool updateData = false);
    struct PskSpot
    {
        wxString sender, senderGrid, receiver, receiverGrid;
        unsigned long long frequency;
        wxDateTime time;
        std::optional<long> snr;
    };
    struct PskPin
    {
        double lon, lat;
        wxString details;
        wxString call;
    };
    bool pskVisible_ = false;
    int pskMinutes_ = 30;
    FilterFrequency pskBand_ = BAND_ALL;
    std::vector<PskSpot> pskSpots_;
    std::vector<PskPin> pskPins_;
    wxString pskStatus_;
    wxDateTime pskUpdated_;
    wxString PskDescription() const;
    void RefreshPskPins();
    void SyncPsk();
#if wxUSE_WEBREQUEST && wxUSE_XML
    wxTimer pskTimer_{this};
    wxWebRequest pskRequest_;
    wxDateTime pskLastRequest_;
    void FetchPsk();
    void OnPskResponse(wxWebRequestEvent&);
#endif
    void SetDetailed(bool enabled);
    void SyncDetailed(bool recenter = false);
    void StopDetailed(const wxString& message);
    double ScaleX() const;
    double ScaleY() const;
    wxPoint Project(double lon, double lat) const;
    void ClampCentre();
    void Paint(wxPaintEvent&);
};
#endif
