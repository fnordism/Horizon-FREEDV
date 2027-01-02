//==========================================================================
// Name:            log_entry.cpp
// Purpose:         Dialog for confirming log entry.
// Created:         Dec 17, 2025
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

#include "../../main.h"
#include "../../logging/WSJTXNetworkLogger.h"
#include <wx/wx.h>
#include <wx/valnum.h>
#include <wx/file.h>
#include <wx/filedlg.h>
#include "log_entry.h"
#include "freedv_interface.h"
#include "../util/HorizonPalette.h"
#include <wx/timer.h>
#include <cmath>
#include <exception>

extern std::atomic<int> g_analog;

LogEntryDialog::LogEntryDialog(wxWindow* parent, wxWindowID id, const wxString& title, const wxPoint& pos, const wxSize& size, long style) 
    : wxDialog(parent, id, title, pos, size, style)
{    
    WXWIDGETS_SET_LAYOUT_DIRECTION;
       
    // Create top-level of control hierarchy.
    wxPanel* panel = new wxPanel(this);
    panel->SetBackgroundColour(HorizonPalette::Banner);
    wxBoxSizer* sectionSizer = new wxBoxSizer(wxVERTICAL);
    
    wxStaticBox* logEntryBox = new wxStaticBox(panel, wxID_ANY, _("Log Entry"));
    logEntryBox->SetForegroundColour(HorizonPalette::Text);
    logEntryBox->SetBackgroundColour(HorizonPalette::Banner);
    wxStaticBoxSizer* logEntryBoxSizer = new wxStaticBoxSizer(logEntryBox, wxVERTICAL);

    auto* gridSizerLogEntry = new wxFlexGridSizer(0, 2, FromDIP(6), FromDIP(12));
    gridSizerLogEntry->AddGrowableCol(1);

    // Log entry fields
    wxStaticText* labelMyCall = new wxStaticText(logEntryBox, wxID_ANY, _("Your Call:"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelMyCall, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    wxStaticText* labelMyCallVal = new wxStaticText(logEntryBox, wxID_ANY, wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign, wxDefaultPosition, wxDefaultSize, 0);
    gridSizerLogEntry->Add(labelMyCallVal, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL), 2);

    wxStaticText* labelMyLocator = new wxStaticText(logEntryBox, wxID_ANY, _("Your Locator:"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelMyLocator, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    wxStaticText* labelMyLocatorVal = new wxStaticText(logEntryBox, wxID_ANY, wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare, wxDefaultPosition, wxDefaultSize, 0);
    gridSizerLogEntry->Add(labelMyLocatorVal, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL), 2);
    
    wxStaticText* labelTime = new wxStaticText(logEntryBox, wxID_ANY, _("Time (UTC):"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelTime, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    labelTimeVal_ = new wxStaticText(logEntryBox, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, 0);
    gridSizerLogEntry->Add(labelTimeVal_, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL), 2);

    wxStaticText* labelDxCall = new wxStaticText(logEntryBox, wxID_ANY, _("DX Call:"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelDxCall, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    dxCall_ = new wxTextCtrl(logEntryBox, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(100, -1), 0);
    gridSizerLogEntry->Add(dxCall_, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL), 2);

    wxStaticText* labelDxGrid = new wxStaticText(logEntryBox, wxID_ANY, _("DX Locator:"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelDxGrid, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    dxGrid_ = new wxTextCtrl(logEntryBox, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(100, -1), 0);
    gridSizerLogEntry->Add(dxGrid_, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL), 2);

    labelFrequency_ = new wxStaticText(logEntryBox, wxID_ANY, _("Frequency (Hz):"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelFrequency_, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    frequency_ = new wxTextCtrl(logEntryBox, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(100, -1), 0);
    gridSizerLogEntry->Add(frequency_, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL), 2);

    auto* labelMode = new wxStaticText(logEntryBox, wxID_ANY, _("Mode:"), wxDefaultPosition, wxSize(125, -1));
    gridSizerLogEntry->Add(labelMode, 0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
    mode_ = new wxChoice(logEntryBox, wxID_ANY);
    mode_->SetName("logEntry.mode");
    mode_->SetToolTip(_("Mode saved for this QSO."));
    for (const auto* mode : FreeDVInterface::Modes)
        mode_->Append(wxString::FromAscii(NeuralModem::label(mode)));
#ifdef HORIZON_NBTV
    mode_->Append("NBeeTV");
#endif
    mode_->Append("SSB");
    gridSizerLogEntry->Add(mode_, 0, wxEXPAND);

    logEntryBoxSizer->Add(gridSizerLogEntry, 0, wxEXPAND | wxALL, FromDIP(8));
    auto* header = new wxPanel(panel);
    header->SetBackgroundColour(HorizonPalette::Card);
    contact_ = new wxStaticText(header, wxID_ANY, _("QSO"), wxDefaultPosition, wxDefaultSize,
        wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
    contact_->SetFont(contact_->GetFont().Bold().Larger());
    contact_->SetForegroundColour(HorizonPalette::Selected);
    summary_ = new wxStaticText(header, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
        wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
    summary_->SetFont(summary_->GetFont().Bold());
    summary_->SetMinSize(wxSize(-1, summary_->GetCharHeight()));
    summary_->SetForegroundColour(HorizonPalette::Waiting);
    auto* headerSizer = new wxBoxSizer(wxVERTICAL);
    headerSizer->Add(contact_, 0, wxEXPAND | wxTOP | wxLEFT | wxRIGHT, FromDIP(9));
    headerSizer->Add(summary_, 0, wxEXPAND | wxBOTTOM | wxLEFT | wxRIGHT, FromDIP(9));
    header->SetSizer(headerSizer);
    sectionSizer->Add(header, 0, wxEXPAND | wxALL, FromDIP(8));
    sectionSizer->Add(logEntryBoxSizer, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(8));
    
    wxStaticText* labelTxReport = new wxStaticText(logEntryBox, wxID_ANY, _("Report sent (dB)"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelTxReport, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    txReport_ = new wxTextCtrl(logEntryBox, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(72, -1)), 0);
    txReport_->SetToolTip(_("SNR measured by Horizon while receiving this station."));
    txReport_->SetHint(_("Optional"));
    gridSizerLogEntry->Add(txReport_, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL), 2);
    
    wxStaticText* labelRxReport = new wxStaticText(logEntryBox, wxID_ANY, _("Report received (dB)"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelRxReport, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    rxReport_ = new wxTextCtrl(logEntryBox, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(72, -1)), 0);
    rxReport_->SetToolTip(_("SNR reported by this station when it received you."));
    rxReport_->SetHint(_("Optional"));
    gridSizerLogEntry->Add(rxReport_, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL), 2);
    
    wxStaticText* labelName = new wxStaticText(logEntryBox, wxID_ANY, _("Name:"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelName, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    name_ = new wxTextCtrl(logEntryBox, wxID_ANY, wxEmptyString, wxDefaultPosition, FromDIP(wxSize(205, -1)), 0);
    name_->SetToolTip(_("Filled from the QRZ station card when the callsign matches."));
    gridSizerLogEntry->Add(name_, 0, wxEXPAND);
    
    wxStaticText* labelComments = new wxStaticText(logEntryBox, wxID_ANY, _("Comments:"), wxDefaultPosition, wxSize(125,-1), 0);
    gridSizerLogEntry->Add(labelComments, 0, static_cast<int>(wxALIGN_CENTER_VERTICAL) | wxALIGN_RIGHT, 2);

    comments_ = new wxTextCtrl(logEntryBox, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(125, -1), 0);
    gridSizerLogEntry->Add(comments_, 0, wxEXPAND);
    for (auto* child : logEntryBox->GetChildren())
        if (auto* label = dynamic_cast<wxStaticText*>(child))
            label->SetForegroundColour(HorizonPalette::Text);

    destination_ = new wxStaticText(panel, wxID_ANY, _("ADIF export available"), wxDefaultPosition, wxDefaultSize,
        wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
    destination_->SetName("logEntry.destination");
    sectionSizer->Add(destination_, 0, wxEXPAND | wxALL, FromDIP(8));
    
    // OK/Cancel buttons
    wxBoxSizer* buttonSizer = new wxBoxSizer(wxHORIZONTAL);

    m_buttonOK = new wxButton(panel, wxID_OK, _("Send to log"));
    m_buttonOK->SetDefault();
    auto* saveAdif = new wxButton(panel, wxID_ANY, _("Save ADIF..."));
    saveAdif->SetName("logEntry.saveAdif");
    saveAdif->Bind(wxEVT_BUTTON, &LogEntryDialog::OnOK, this);

    m_buttonCancel = new wxButton(panel, wxID_CANCEL);
    buttonSizer->Add(m_buttonCancel, 0, wxALL, 2);
    buttonSizer->Add(saveAdif, 0, wxALL, 2);
    buttonSizer->Add(m_buttonOK, 0, wxALL, 2);

    sectionSizer->Add(buttonSizer, 0, wxALIGN_RIGHT | wxRIGHT | wxBOTTOM, FromDIP(8));
    
    // Trigger auto-layout of window.
    // ==============================
    panel->SetSizer(sectionSizer);
    
    wxBoxSizer* panelSizer = new wxBoxSizer(wxVERTICAL);
    panelSizer->Add(panel, 0, static_cast<int>(wxEXPAND), 0);
    this->SetSizerAndFit(panelSizer);
    
    this->Layout();
    this->Centre(wxBOTH);
    this->SetMinSize(GetBestSize());

    // Names for automated GUI testing.
    SetName("logEntry");
    labelMyCallVal->SetName("logEntry.myCall");
    labelMyLocatorVal->SetName("logEntry.myLocator");
    labelTimeVal_->SetName("logEntry.time");
    dxCall_->SetName("logEntry.dxCall");
    dxGrid_->SetName("logEntry.dxLocator");
    labelFrequency_->SetName("logEntry.labelFrequency");
    frequency_->SetName("logEntry.frequency");
    txReport_->SetName("logEntry.txReport");
    rxReport_->SetName("logEntry.rxReport");
    name_->SetName("logEntry.name");
    comments_->SetName("logEntry.comments");
    m_buttonOK->SetName("logEntry.btnOK");
    m_buttonCancel->SetName("logEntry.btnCancel");
    
    // Hook in events
    this->Connect(wxEVT_INIT_DIALOG, wxInitDialogEventHandler(LogEntryDialog::OnInitDialog));
    this->Connect(wxEVT_CLOSE_WINDOW, wxCloseEventHandler(LogEntryDialog::OnClose));
       
    m_buttonOK->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(LogEntryDialog::OnOK), NULL, this);
    m_buttonCancel->Connect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(LogEntryDialog::OnCancel), NULL, this);
}

LogEntryDialog::~LogEntryDialog()
{
    logger_ = nullptr;

    this->Disconnect(wxEVT_INIT_DIALOG, wxInitDialogEventHandler(LogEntryDialog::OnInitDialog));
    this->Disconnect(wxEVT_CLOSE_WINDOW, wxCloseEventHandler(LogEntryDialog::OnClose));
       
    m_buttonOK->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(LogEntryDialog::OnOK), NULL, this);
    m_buttonCancel->Disconnect(wxEVT_COMMAND_BUTTON_CLICKED, wxCommandEventHandler(LogEntryDialog::OnCancel), NULL, this);
}

void LogEntryDialog::OnInitDialog(wxInitDialogEvent&)
{
    // empty
}

void LogEntryDialog::UpdateDestination()
{
    const auto [host, port] = wxGetApp().frame->QsoLogDestination();
    const bool available = !host.empty() && port > 0 && port <= 65535;
    const auto target = available ? wxString::Format(_("UDP destination: %s:%d"), wxString::FromUTF8(host), port)
        : _("UDP not configured. Save ADIF is available.");
    if (destination_->GetLabel() != target)
    {
        destination_->SetLabelText(target);
        destination_->SetToolTip(target);
        destination_->SetForegroundColour(available ? HorizonPalette::Selected : HorizonPalette::Muted);
        destination_->Refresh();
    }
    m_buttonOK->Enable(available);
}

void LogEntryDialog::ShowDialog(const wxString& dxCall, const wxString& dxGrid, const wxDateTime& logTime,
    uint64_t freqHz, int localSnr, int remoteSnr)
{
    logTime_ = logTime;
    labelTimeVal_->SetLabel(logTime_.ToUTC().FormatISOTime());
    snr_ = localSnr;
    const auto reportText = [](int value) {
        return value <= ILogger::UNKNOWN_SNR ? wxString() : wxString::Format("%+d", value);
    };
    const auto sent = reportText(localSnr);
    const auto received = reportText(remoteSnr);
    txReport_->ChangeValue(sent);
    rxReport_->ChangeValue(received);

    logger_ = wxGetApp().logger;
    dxCall_->SetValue(dxCall);
    dxGrid_->SetValue(dxGrid);
    
    double freqDouble = freqHz;
    int precision = 0;
    if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
    {
        freqDouble /= 1000;
        precision = 3;
        labelFrequency_->SetLabel(_("Frequency (kHz):"));
    }
    else
    {
        freqDouble /= 1000000;
        precision = 6;
        labelFrequency_->SetLabel(_("Frequency (MHz):"));
    }

    wxString freqString = wxNumberFormatter::ToString(freqDouble, precision, wxNumberFormatter::Style_None);
    frequency_->SetValue(freqString);
    auto* frame = wxGetApp().frame;
    const auto currentMode = g_analog.load(std::memory_order_acquire) ? "SSB" :
        NeuralModem::label(frame->SelectedModemMode());
    if (!mode_->SetStringSelection(wxString::FromAscii(currentMode)))
        mode_->SetSelection(0);
    nameEdited_ = false;
    name_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { nameEdited_ = true; });
    const auto updateName = [this, frame]() {
        if (!nameEdited_)
        {
            const auto name = frame->QrzNameFor(dxCall_->GetValue().Trim().Trim(false));
            if (name_->GetValue() != name)
                name_->ChangeValue(name);
        }
    };
    const auto update = [this, dxCall, freqString, sent, received, updateName](wxCommandEvent&) {
        const auto call = dxCall_->GetValue().Trim().Trim(false);
        if (call.CmpNoCase(dxCall) != 0 || frequency_->GetValue() != freqString)
        {
            if (txReport_->GetValue() == sent) txReport_->ChangeValue({});
            if (rxReport_->GetValue() == received) rxReport_->ChangeValue({});
            snr_ = ILogger::UNKNOWN_SNR;
        }
        updateName();
        const auto mode = mode_->GetStringSelection();
        const auto unit = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz ? " kHz" : " MHz";
        const auto snr = snr_ <= ILogger::UNKNOWN_SNR ? _("SNR unavailable") : wxString::Format("%+d dB", snr_);
        contact_->SetLabelText(call.empty() ? _("QSO") : call);
        summary_->SetLabelText(frequency_->GetValue() + unit + "  |  " + mode + "  |  " + snr);
    };
    dxCall_->Bind(wxEVT_TEXT, update);
    frequency_->Bind(wxEVT_TEXT, update);
    mode_->Bind(wxEVT_CHOICE, update);
    wxCommandEvent initial;
    update(initial);
    UpdateDestination();
    Fit();
    CentreOnParent();
    dxCall_->SetFocus();

    wxTimer nameTimer(this, wxWindow::NewControlId());
    const auto refreshName = [this, updateName](wxTimerEvent&) {
        updateName();
        UpdateDestination();
    };
    Bind(wxEVT_TIMER, refreshName, nameTimer.GetId());
    nameTimer.Start(250);
    ShowModal();
    nameTimer.Stop();
    Unbind(wxEVT_TIMER, refreshName, nameTimer.GetId());
    dxCall_->Unbind(wxEVT_TEXT, update);
    frequency_->Unbind(wxEVT_TEXT, update);
    mode_->Unbind(wxEVT_CHOICE, update);
}

void LogEntryDialog::OnOK(wxCommandEvent& event)
{
    int64_t freqHz = 0;
    const auto call = dxCall_->GetValue().Trim().Trim(false).Upper();
    const auto grid = dxGrid_->GetValue().Trim().Trim(false);

    if (frequency_->GetValue() == "" ||
        call.empty())
    {
        wxMessageBox( _("Frequency and DX Call must be filled in in order to log the contact."), _("Error"), wxICON_ERROR);
    }
    else
    {
        // Forward to logger
        double freqDouble = 0;
        if (!wxNumberFormatter::FromString(frequency_->GetValue(), &freqDouble) ||
            !std::isfinite(freqDouble) || freqDouble <= 0 ||
            freqDouble > (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz ? 1000000000.0 : 1000000.0))
        {
            wxMessageBox(_("Enter a valid positive radio frequency."), _("QSO Logging"), wxOK | wxICON_ERROR, this);
            return;
        }
        
        if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
        {
            freqDouble *= 1000;
        }
        else
        {
            freqDouble *= 1000000;
        }
        freqHz = std::llround(freqDouble);
        if (freqHz <= 0)
        {
            wxMessageBox(_("Enter a valid positive radio frequency."), _("QSO Logging"), wxOK | wxICON_ERROR, this);
            return;
        }
        
        wxString sent = txReport_->GetValue().Trim().Trim(false);
        wxString received = rxReport_->GetValue().Trim().Trim(false);
        const auto normalizeReport = [](wxString& report) {
            if (report.empty()) return true;
            long db = 0;
            if (!report.ToLong(&db)) return false;
            report = wxString::Format("%+ld", db);
            return true;
        };
        if (!normalizeReport(sent) || !normalizeReport(received))
        {
            wxMessageBox(_("Enter a whole number in dB for each report, or leave it blank."),
                _("QSO Logging"), wxOK | wxICON_ERROR, this);
            return;
        }

        const auto modem = mode_->GetStringSelection().utf8_string();
        std::time_t timeSinceUnixEpoch = logTime_.GetTicks();
        if (event.GetId() != wxID_OK)
        {
            auto& config = wxGetApp().appConfiguration.reportingConfiguration;
            const auto adif = WSJTXNetworkLogger::formatAdif(
                std::chrono::system_clock::from_time_t(timeSinceUnixEpoch),
                call.utf8_string(), grid.utf8_string(),
                config.reportingCallsign.get().utf8_string(), config.reportingGridSquare.get().utf8_string(),
                freqHz, received.utf8_string(), sent.utf8_string(),
                name_->GetValue().utf8_string(), comments_->GetValue().utf8_string(), modem);
            wxFileDialog file(this, _("Save QSO to ADIF"), wxEmptyString, "Horizon-FREEDV.adi",
                _("ADIF files (*.adi)") + "|*.adi", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
            if (file.ShowModal() == wxID_OK)
            {
                wxTempFile output(file.GetPath());
                if (!output.IsOpened() || !output.Write(adif.data(), adif.size()) || !output.Commit())
                    wxMessageBox(_("The QSO could not be saved."), _("QSO Logging"), wxOK | wxICON_ERROR, this);
            }
            return;
        }

        const auto [host, port] = wxGetApp().frame->QsoLogDestination();
        if (host.empty() || port < 1 || port > 65535)
        {
            wxMessageBox(_("Enable QSO logging and set its UDP destination in Settings."), _("QSO Logging"), wxOK | wxICON_ERROR, this);
            return;
        }
        try
        {
            auto logger = std::dynamic_pointer_cast<WSJTXNetworkLogger>(logger_);
            if (!logger || !logger->matchesDestination(host, port))
                logger = std::make_shared<WSJTXNetworkLogger>(host, port);
            logger->logContactWithMode(
                std::chrono::system_clock::from_time_t(timeSinceUnixEpoch),
                (const char*)call.ToUTF8(),
                (const char*)grid.ToUTF8(),
                (const char*)wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign->ToUTF8(),
                (const char*)wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare->ToUTF8(),
                freqHz,
                (const char*)received.ToUTF8(),
                (const char*)sent.ToUTF8(),
                (const char*)name_->GetValue().ToUTF8(),
                (const char*)comments_->GetValue().ToUTF8(),
                snr_, modem);
        }
        catch (const std::exception& error)
        {
            wxMessageBox(wxString::Format(_("Could not send the QSO to %s:%d. %s"),
                wxString::FromUTF8(host), port, wxString::FromUTF8(error.what())),
                _("QSO Logging"), wxOK | wxICON_ERROR, this);
            return;
        }
        this->EndModal(wxOK);
    }
}

void LogEntryDialog::OnCancel(wxCommandEvent&)
{
    this->EndModal(wxCANCEL);
}

void LogEntryDialog::OnClose(wxCloseEvent&)
{
    this->EndModal(wxCANCEL);
}
