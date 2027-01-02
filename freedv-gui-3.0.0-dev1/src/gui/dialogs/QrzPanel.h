#ifndef HORIZON_QRZ_PANEL_H
#define HORIZON_QRZ_PANEL_H
#include <cstdint>
#include <functional>
#include "../util/QrzFreeDvLog.h"
#include <future>
#include <map>
#include <string>
#include <wx/image.h>
#include <wx/panel.h>
#include <wx/timer.h>
#include <wx/datetime.h>

class wxButton;
class wxStaticText;

class QrzPanel : public wxPanel
{
public:
    explicit QrzPanel(wxWindow* parent);
    void ShowAccountSettings();
    using LogbookUpdate = std::function<void(wxString, wxString, const QrzFreeDvLog::Counts&)>;
    void SetLogbookUpdate(LogbookUpdate update);
    void SetSelectionVisible(bool selected);
    wxString NameFor(const wxString& callsign) const;
    void SelectStation(const wxString& call, const wxString& grid, uint64_t frequency,
        const wxString& homeGrid, bool metric);

private:
    friend class TestAgent;
    static wxImage DecodePhotoBytes(const std::string& bytes);
    struct Result
    {
        wxString session;
        wxString error;
        wxImage photo;
        std::map<wxString, wxString> fields;
    };
    struct CachedProfile
    {
        Result result;
        wxDateTime fetched;
    };
    std::map<wxString, CachedProfile> profileCache_;
    wxPanel* accent_;
    wxStaticText* callLabel_;
    wxStaticText* stationLabel_;
    wxStaticText* operatorLabel_;
    wxStaticText* details_;
    wxButton* web_;
    wxButton* photoButton_;
    wxStaticText* photoPlaceholder_;
    wxPanel* photoWell_;
    wxImage photo_;
    void SetPhoto(const wxImage& image);
    void EnlargePhoto();
    wxTimer timer_{this};
    struct LogbookResult
    {
        QrzFreeDvLog::Counts counts{};
        wxString status;
    };
    wxTimer bookTimer_{this, wxWindow::NewControlId()};
    std::future<LogbookResult> bookPending_;
    unsigned bookRevision_ = 0, bookRunningRevision_ = 0;
    LogbookUpdate updateLogbook_;
    void LookupLogbook();
    void PollLogbook(wxTimerEvent&);
    static LogbookResult FetchLogbook(const wxString& key, const wxString& call);
    wxString call_, session_, stationGrid_, homeGrid_, profileGrid_;
    uint64_t frequency_ = 0;
    bool metric_ = true;
    void UpdateStationDetails();
    unsigned revision_ = 0, runningRevision_ = 0;
    std::future<Result> pending_;
    void Lookup();
    void Poll(wxTimerEvent&);
    void ShowResult(const Result&);
    static Result Fetch(const wxString& user, const wxString& password, const wxString& session, const wxString& call);
};
class QrzLogbookStats final : public wxPanel
{
public:
    explicit QrzLogbookStats(wxWindow* parent);
    void SetStatistics(wxString call, wxString status, const QrzFreeDvLog::Counts& counts);

private:
    void Paint(wxPaintEvent&);
    wxString call_;
    QrzFreeDvLog::Counts counts_{};
    int firstBand_ = 0;
};
#endif
