/*
  ongui.cpp

  The simpler GUI event handlers.
*/

#include <sstream>
#include <iomanip>
#include <locale>
#include <cmath>
#include <cstring>
#include <vector>
#include <utility>
#include <deque>
#include <filesystem>
#include <fstream>

#include "main.h"
#include "RadioText.h"
#include "config/HorizonRelease.h"
#include <wx/filename.h>
#include <wx/file.h>
#include "gui/util/HorizonPalette.h"
#include "gui/util/HorizonPreferences.h"
#include <wx/fileconf.h>
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/choicdlg.h>
#ifdef HORIZON_NBTV
#include "nbtv/VoiceImage.h"
#endif

#include "git_version.h"
#include "build_date.h"
#include "gui/dialogs/dlg_filter.h"
#include "gui/dialogs/dlg_options.h"
#include "gui/dialogs/dlg_setup_wizard.h"
#include "gui/dialogs/freedv_reporter.h"
#include "gui/dialogs/monitor_volume_adj.h"
#include "gui/dialogs/log_entry.h"
#include "gui/util/FrequencyOps.h"

#if defined(WIN32)
#include "rig_control/omnirig/OmniRigController.h"
#endif // defined(WIN32)

extern std::atomic<int>   g_analog;
extern std::atomic<bool>   g_tx;
extern std::atomic<int64_t> g_rxMutedUntilNs;
extern std::atomic<int64_t> g_rxInputLatencyUs;

// Maximum time to keep RX muted after TX while waiting for the radio to
// confirm that it has stopped transmitting.
static constexpr auto RX_MUTE_MAX_WAIT_FOR_RADIO = std::chrono::milliseconds(2000);

// Longest audio device latency that's believed. Some sound systems report
// ones that can't be right (e.g. about 2055 seconds for record streams on
// some PipeWire versions, #1601), and waiting that long after TX would keep
// RX muted, or hold up going back to RX.
static constexpr int64_t MAX_AUDIO_LATENCY_US = 1000000;

static int64_t GetPlausibleLatencyUs_(const std::shared_ptr<IAudioDevice>& device, const char* which)
{
    if (!device)
    {
        return 0;
    }

    int64_t latency = device->getLatencyInMicroseconds();
    if (latency < 0 || latency > MAX_AUDIO_LATENCY_US)
    {
        int64_t used = latency < 0 ? 0 : MAX_AUDIO_LATENCY_US;
        log_warn(
            "The %s device reported a latency of %lld us; using %lld us instead",
            which, (long long)latency, (long long)used);
        latency = used;
    }
    return latency;
}

extern std::atomic<bool>  g_monitorTxAudio;
extern std::atomic<float> g_monitorTxAudioVol;
extern std::atomic<int>   g_State, g_prev_State;
extern FreeDVInterface freedvInterface;
extern short *g_error_hist, *g_error_histn;
extern std::atomic<int> g_resyncs;
extern int g_Nc;
extern int g_txLevel;
extern std::atomic<float> g_txLevelScale;
extern int g_tuneLevel;
extern std::atomic<float> g_tuneLevelScale;

extern wxConfigBase *pConfig;
extern std::atomic<bool> endingTx;
extern std::atomic<int> g_outfifo1_empty;
extern std::atomic<bool> g_voice_keyer_tx;
extern paCallBackData* g_rxUserdata;

extern std::atomic<SNDFILE*>            g_sfRecFileFromModulator;
extern std::atomic<bool>                g_recFileFromModulator;
extern std::atomic<SNDFILE*> g_sfRecFile;
extern std::atomic<bool> g_recFileFromRadio;

extern std::atomic<bool>                g_playFileFromRadio;

extern std::atomic<SNDFILE*> g_sfRecMicFile;

extern wxMutex g_mutexProtectingCallbackData;

extern std::atomic<bool>     g_totBeepActive;

static wxString bandNameForFilter(FilterFrequency band);

extern std::atomic<bool> g_eoo_enqueued;

void clickTune(float frequency); // callback to pass new click freq

//-------------------------------------------------------------------------
// Forces redraw of main panels on window resize.
//-------------------------------------------------------------------------
void MainFrame::topFrame_OnSize( wxSizeEvent& event )
{
    m_auiNbookCtrl->Refresh();
    TopFrame::topFrame_OnSize(event);
}

void MainFrame::OnActivateWindow(wxActivateEvent& event)
{
    if (m_reporterDialog != nullptr)
    {
        m_reporterDialog->closeTooltip();
    }
    
    event.Skip();
}

//-------------------------------------------------------------------------
// OnToolsFreeDVReporter()
//-------------------------------------------------------------------------
void MainFrame::OnToolsFreeDVReporter(wxCommandEvent&)
{
    if (m_reporterDialog == nullptr)
    {
        m_reporterDialog = new FreeDVReporterDialog(m_workspaceSplitter);
    }

    m_reporterDialog->refreshLayout();
    SetReporterPaneVisible(true);
}

//-------------------------------------------------------------------------
// OnToolsFreeDVReporterUI()
//-------------------------------------------------------------------------
void MainFrame::OnToolsFreeDVReporterUI(wxUpdateUIEvent& event)
{
    event.Enable(wxGetApp().appConfiguration.reportingConfiguration.freedvReporterHostname->ToStdString() != "");
}

//-------------------------------------------------------------------------
// OnToolsSetupWizard()
//-------------------------------------------------------------------------
void MainFrame::OnToolsSetupWizard(wxCommandEvent&)
{
    SetupWizard wizard(this);
    wizard.ShowModal();
}

void MainFrame::OnToolsSetupWizardUI(wxUpdateUIEvent& event)
{
    event.Enable(!m_RxRunning.load(std::memory_order_acquire));
}

//-------------------------------------------------------------------------
// OnToolsFilter()
//-------------------------------------------------------------------------
void MainFrame::OnToolsFilter(wxCommandEvent& event)
{
    if (m_filterDialog == nullptr)
    {
         m_filterDialog = new FilterDlg(NULL, m_RxRunning.load(std::memory_order_acquire), &m_newMicInFilter, &m_newSpkOutFilter);
    }
    else
    {
        m_filterDialog->Iconize(false);
        m_filterDialog->SetFocus();
        m_filterDialog->Raise();
    }
    
    if (event.GetEventType() == wxEVT_BUTTON && event.GetInt() > 0)
        m_filterDialog->SelectEqualiser(event.GetInt() == 2);
    m_filterDialog->Show();
}

//-------------------------------------------------------------------------
// OnToolsOptions()
//-------------------------------------------------------------------------
void MainFrame::OnToolsOptions(wxCommandEvent& event)
{
    bool oldFreqAsKHz = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz;

    wxUnusedVar(event);

    if (optionsDlg == nullptr)
    {
        optionsDlg = new OptionsDlg(NULL);
        // Initialize the session-active state so controls are displayed
        // correctly in case a session is already running.
        optionsDlg->setSessionActive(m_RxRunning.load(std::memory_order_acquire));
    }
    else
    {
        // The same dialog is shown each time, and still has the return code it
        // was closed with the last time. wxWidgets 3.3.4 on GTK takes one that's
        // already set to mean that the dialog closed itself while being set up,
        // and so wouldn't show it a second time.
        optionsDlg->SetReturnCode(0);
    }

    if (optionsDlg->ShowModal() == wxOK)
    {
        // Update reporting list.
        updateReportingFreqList_();

        // UDP logging may have been turned on or off.
        if (!m_RxRunning.load(std::memory_order_acquire))
        {
            m_logQSO->Enable(canLogQso_());
        }
    
        // Show/hide frequency box based on CAT control configuration.
        m_freqBox->Show(isFrequencyControlEnabled_());
        
        // Show/hide stats box
        statsPane->Show(wxGetApp().appConfiguration.showDecodeStats);

        // XXX - with really short windows, wxWidgets sometimes doesn't size
        // the components properly until the user resizes the window (even if only
        // by a pixel or two). As a really hacky workaround, we emulate this behavior
        // when restoring window sizing. These resize events also happen after configuration
        // is restored but I'm not sure this is necessary.
        wxSize size = GetSize();
        auto w = size.GetWidth();
        auto h = size.GetHeight();
        CallAfter([=, this]()
        {
            SetSize(w, h);
        });
        CallAfter([=, this]()
        {
            SetSize(w + 1, h + 1);
        });
        CallAfter([=, this]()
        {
            SetSize(w, h);
        });

        // Show/hide callsign combo box based on reporting Status
        if (wxGetApp().appConfiguration.reportingConfiguration.reportingEnabled)
        {
            m_txtCtrlCallSign->Hide();
        }
        else
        {
            m_cboLastReportedCallsigns->Hide();
        }
        
        // Update voice keyer file if different
        wxFileName fullVKPath(wxGetApp().appConfiguration.voiceKeyerWaveFilePath, wxGetApp().appConfiguration.voiceKeyerWaveFile);
        if (wxString::FromUTF8(vkFileName_.c_str()) != fullVKPath.GetFullPath())
        {
            // Clear filename to force reselection next time VK is triggered.
            vkFileName_ = "";
            vkFileCache_.preload(vkFileName_);
            wxGetApp().appConfiguration.voiceKeyerWaveFile = "";
        }
        
        // Adjust frequency labels on main window
        wxListItem colInfo;
        m_lastReportedCallsignListView->GetColumn(1, colInfo);
        if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
        {
            m_freqBox->SetLabel(_("Radio Freq. (kHz)"));
            colInfo.SetText(_("kHz"));
        }
        else
        {
            m_freqBox->SetLabel(_("Radio Freq. (MHz)"));
            colInfo.SetText(_("MHz"));
        }
        m_lastReportedCallsignListView->SetColumn(1, colInfo);

        // If the "Frequency as kHz" option has changed, update the frequencies
        // in the main window's callsign list.
        if (oldFreqAsKHz != wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
        {
            for (int index = 0; index < m_lastReportedCallsignListView->GetItemCount(); index++)
            {
                wxString newFreq = "";
                wxString freq = m_lastReportedCallsignListView->GetItemText(index, 1);
                double freqDouble = 0;
                wxNumberFormatter::FromString(freq, &freqDouble);

                if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
                {
                    freqDouble *= 1000.0;
                    newFreq = wxNumberFormatter::ToString(freqDouble, 1);
                }
                else
                {
                    freqDouble /= 1000.0;
                    newFreq = wxNumberFormatter::ToString(freqDouble, 4);
                }

                m_lastReportedCallsignListView->SetItem(index, 1, newFreq);
            }
        }

        // Initialize FreeDV Reporter if required.
        if (!m_RxRunning.load(std::memory_order_acquire))
        {
            initializeFreeDVReporter_();
            if (!modemTransition_) connectCatReadout_(true);
        }
        
        // Refresh distance column label in case setting was changed.
        if (m_reporterDialog != nullptr)
        {
            m_reporterDialog->refreshLayout();
        }

        // Relayout window so that the changes can take effect.
        m_panel->Layout();
    }
}

//-------------------------------------------------------------------------
// OnToolsOptionsUI()
//-------------------------------------------------------------------------
void MainFrame::OnToolsOptionsUI(wxUpdateUIEvent&)
{
}

//-------------------------------------------------------------------------
// OnHelpCheckUpdates()
//-------------------------------------------------------------------------
void MainFrame::OnHelpCheckUpdates(wxCommandEvent&)
{
    CheckForHorizonUpdates(true);
}

static void ShowHorizonUpdateUnavailable(wxWindow* parent)
{
    wxMessageDialog dialog(parent, _("Could not check for updates. Open the Horizon FREEDV releases page?"),
        _("Horizon FREEDV updates"), wxYES_NO | wxNO_DEFAULT | wxICON_INFORMATION);
    if (dialog.ShowModal() == wxID_YES) LaunchBrowser(HorizonRelease::Repository);
}

void MainFrame::CheckForHorizonUpdates(bool manual)
{
#if wxUSE_WEBREQUEST
    horizonUpdateManual_ = horizonUpdateManual_ || manual;
    if (manual) SetStatusText(_("Checking GitHub for Horizon FREEDV updates…"));
    if (horizonUpdateRequest_.IsOk()) return;

    horizonUpdateRequest_ = wxWebSession::GetDefault().CreateRequest(this, HorizonRelease::Feed);
    if (horizonUpdateRequest_.IsOk())
    {
        horizonUpdateRequest_.SetHeader("Accept", "application/vnd.github+json");
        horizonUpdateRequest_.SetHeader("User-Agent", "Horizon-FREEDV/" HORIZON_VERSION);
        horizonUpdateRequest_.SetStorage(wxWebRequest::Storage_Memory);
#if wxCHECK_VERSION(3, 3, 0)
        horizonUpdateRequest_.SetTimeouts(5000, 8000);
#endif
        horizonUpdateRequest_.Start();
        return;
    }
    horizonUpdateManual_ = false;
#endif
    if (manual)
    {
        SetStatusText(wxEmptyString);
        ShowHorizonUpdateUnavailable(this);
    }
}

#if wxUSE_WEBREQUEST
void MainFrame::OnHorizonUpdateResponse(wxWebRequestEvent& event)
{
    const auto state = event.GetState();
    if (state == wxWebRequest::State_Active || state == wxWebRequest::State_Idle) return;
    horizonUpdateRequest_ = {};
    const bool manual = std::exchange(horizonUpdateManual_, false);
    if (terminating_) return;
    if (manual) SetStatusText(wxEmptyString);
    else if (!wxConfigBase::Get()->ReadBool("/Horizon/CheckUpdatesAtStartup", wxGetApp().customConfigFileName.empty())) return;

    std::optional<HorizonRelease::Release> release;
    if (state == wxWebRequest::State_Completed && event.GetResponse().GetStatus() == 200)
    {
        const auto contents = event.GetResponse().AsString().ToUTF8();
        if (contents.data()) release = HorizonRelease::Read({contents.data(), contents.length()});
    }
    if (!release)
    {
        if (manual) ShowHorizonUpdateUnavailable(this);
        return;
    }

    if (release->version <= *HorizonRelease::ParseVersion(HORIZON_VERSION))
    {
        if (manual)
            wxMessageBox(wxString::Format(_("No newer Horizon FREEDV release is available. Installed version: %s."), wxT(HORIZON_DISPLAY_VERSION)),
                _("Horizon FREEDV updates"), wxOK | wxICON_INFORMATION, this);
        return;
    }

    horizonUpdateTag_ = wxString::FromUTF8(release->tag);
    horizonUpdateNotes_ = wxString::FromUTF8(release->notes);
#ifdef __WXMSW__
    horizonUpdateHasInstaller_ = !release->windowsInstaller.empty();
#endif
    horizonUpdateUrl_ = wxString::FromUTF8(horizonUpdateHasInstaller_ ? release->windowsInstaller : release->page);
    ShowHorizonUpdateNotice();
}

void MainFrame::ShowHorizonUpdateNotice()
{
    if (terminating_ || horizonUpdateTag_.empty()) return;
    if (IsRadioTransmitting() || !IsEnabled())
    {
        horizonUpdateNoticeTimer_.StartOnce(1000);
        return;
    }

    const auto tag = std::exchange(horizonUpdateTag_, wxString{});
    const auto url = horizonUpdateUrl_;
    wxMessageDialog dialog(this,
        wxString::Format(_("Horizon FREEDV %s is available. Installed version: %s."), tag, wxT(HORIZON_DISPLAY_VERSION)),
        _("Horizon FREEDV updates"), wxYES_NO | wxNO_DEFAULT | wxICON_INFORMATION);
    auto notes = std::exchange(horizonUpdateNotes_, wxString{}).Trim(true).Trim(false);
    if (notes.length() > 450) notes = notes.Left(450).Trim(true) + wxS("…");
    if (!notes.empty()) dialog.SetExtendedMessage(notes);
    dialog.SetYesNoLabels(horizonUpdateHasInstaller_ ? _("Download for Windows") : _("View release"), _("Later"));
    if (dialog.ShowModal() == wxID_YES) LaunchBrowser(url);
}
#endif

//-------------------------------------------------------------------------
// OnHelpCheckUpdatesUI()
//-------------------------------------------------------------------------
void MainFrame::OnHelpCheckUpdatesUI(wxUpdateUIEvent& event)
{
    event.Enable(!m_RxRunning.load(std::memory_order_acquire));
}

//-------------------------------------------------------------------------
// OnHelpManual()
//-------------------------------------------------------------------------
void MainFrame::OnHelpManual( wxCommandEvent& )
{
    LaunchBrowser("https://github.com/freedv/freedv-gui/blob/master/USER_MANUAL.pdf");
}

//-------------------------------------------------------------------------
// OnHelp()
//-------------------------------------------------------------------------
void MainFrame::OnHelp( wxCommandEvent& )
{
    LaunchBrowser("https://freedv.org/#getting-help");
}

//-------------------------------------------------------------------------
//OnHelpAbout()
//-------------------------------------------------------------------------
void MainFrame::OnHelpAbout(wxCommandEvent& event)
{
    wxUnusedVar(event);
    wxString message = wxT("Horizon FREEDV " HORIZON_DISPLAY_VERSION "\n\n");
    message += _("Horizon edition by HB9TIH Marco.") + "\n";
    message += _("Questions and suggestions") + wxString("\nhb9tih@gmail.com\n\n");
    message += _("To support Horizon FREEDV, click PayPal next to the UTC clock.") + "\n\n";
    message += _("Based on FreeDV GUI by David Witten KD0EAG and David Rowe VK5DGR. FreeDV GUI is maintained by Mooneer Salem K6AQ and David Rowe VK5DGR.") + "\n\n";
    message += _("Distributed under the GNU General Public License, version 3 (GPLv3).") + "\n";
    message += _("You may redistribute this software under GPLv3. See COPYING. This software comes with no warranty.") + "\n\n";
    message += wxS("NBeeTV 0.8.5 - Copyright (C) 2026 Lee (BX4ACP) and NBeeTV contributors\n\n");
    message += wxString::FromUTF8(hamlib_version);
    wxMessageBox(message, _("About Horizon FREEDV"), wxOK | wxICON_INFORMATION, this);
}

void MainFrame::onFrequencyModeChange_(IRigFrequencyController* controller, uint64_t freq, IRigFrequencyController::Mode mode)
{
    CallAfter([this, controller, mode, freq]() {
        if (wxGetApp().rigFrequencyController.get() != controller) return;

        if (m_txtModeStatus->GetToolTip()) m_txtModeStatus->UnsetToolTip();
        if (m_bannerRadio->GetToolTip()) m_bannerRadio->UnsetToolTip();

        // Update string value.
        switch(mode)
        {
            case IRigFrequencyController::USB:
                m_txtModeStatus->SetLabel(wxT("USB"));
                m_txtModeStatus->Enable(true);
                break;
            case IRigFrequencyController::DIGU:
                m_txtModeStatus->SetLabel(wxT("DATA-U"));
                m_txtModeStatus->Enable(true);
                break;
            case IRigFrequencyController::LSB:
                m_txtModeStatus->SetLabel(wxT("LSB"));
                m_txtModeStatus->Enable(true);
                break;
            case IRigFrequencyController::DIGL:
                m_txtModeStatus->SetLabel(wxT("DATA-L"));
                m_txtModeStatus->Enable(true);
                break;
            case IRigFrequencyController::FM:
                m_txtModeStatus->SetLabel(wxT("FM"));
                m_txtModeStatus->Enable(true);
                break;
            case IRigFrequencyController::DIGFM:
                m_txtModeStatus->SetLabel(wxT("FM-D"));
                m_txtModeStatus->Enable(true);
                break;
            case IRigFrequencyController::AM:
                m_txtModeStatus->SetLabel(wxT("AM"));
                m_txtModeStatus->Enable(true);
                break;
            default:
                m_txtModeStatus->SetLabel(_("unk"));
                m_txtModeStatus->Enable(false);
                break;
        }

        const auto newFreq = freq;

        auto& rigConfig = wxGetApp().appConfiguration.rigControlConfiguration;
        const bool analog = g_analog.load(std::memory_order_relaxed);
        const bool useAnalogModes = rigConfig.hamlibUseAnalogModes;
        const bool upperSideband = UsesUpperSidebandOnEveryBand(SelectedModemMode());
        const bool escher = std::strcmp(SelectedModemMode(), NeuralModem::Escher) == 0;
        const auto expectedMode = GetModeForFrequency(freq, useAnalogModes, analog, upperSideband, escher);
        const bool isMatchingMode = mode == expectedMode ||
            (expectedMode == IRigFrequencyController::DIGU && mode == IRigFrequencyController::USB) ||
            (expectedMode == IRigFrequencyController::DIGL && mode == IRigFrequencyController::LSB);

        if (isMatchingMode)
        {
            m_txtModeStatus->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
        }
        else
        {
            m_txtModeStatus->SetForegroundColour(wxColor(*wxRED));
        }

        // Update frequency box, unless what's reported was read from the
        // radio before the frequency FreeDV last asked for was set: that would
        // put FreeDV back where it was for a moment (and anything done in that
        // moment, e.g. switching to analog, would go by the old frequency).
        const bool staleFrequency = controller->isFrequencyChangePending(freq);
        if (freq > 0)
            lastCatUpdate_ = std::chrono::steady_clock::now();
        if (freq > 0 && !staleFrequency)
        {
            if (actualCatFrequency_ && freq != actualCatFrequency_ &&
                (std::strcmp(SelectedModemMode(), NeuralModem::PaceV1) == 0 || escher))
                freedvInterface.requestNeuralRxReset();
            actualCatFrequency_ = freq;
        }
        const auto oldRadioMode = actualRadioMode_;
        actualRadioMode_ = !staleFrequency && freq > 0 ? mode : IRigFrequencyController::UNKNOWN;
        if (requestedCatFrequency_ && !staleFrequency && freq > 0)
        {
            const bool frequencyMatches = freq == requestedCatFrequency_;
            const bool modeMatches = requestedCatMode_ == IRigFrequencyController::UNKNOWN ||
                mode == requestedCatMode_;
            if (frequencyMatches && modeMatches)
            {
                requestedCatFrequency_ = 0;
                catTuningUnconfirmed_ = false;
            }
        }

        updateEscherRadioGuard_();

        if (!staleFrequency && freq > 0 && (
            !wxGetApp().appConfiguration.reportingConfiguration.reportingEnabled ||
            !wxGetApp().appConfiguration.reportingConfiguration.manualFrequencyReporting))
        {
            // wxString::Format() doesn't respect locale but wxNumberFormatter should. Use the latter instead.
            wxString freqString;            
            if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
            {
                freqString = wxNumberFormatter::ToString(newFreq / 1000.0, 3, wxNumberFormatter::Style_None);
            }
            else
            {
                freqString = wxNumberFormatter::ToString(newFreq / 1000000.0, 6, wxNumberFormatter::Style_None);
            }
            
            // Set internal reporting frequency to ensure we don't immediately request
            // a frequency change from the radio (i.e. if rapidly changing frequency
            // on the radio side). Note that this also causes reporting to not fire 
            // by m_cboReportFrequency's change handler, so we should fire off reporting
            // here.
            const uint64_t oldFreq = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency;
            if (oldRadioMode != IRigFrequencyController::UNKNOWN && oldFreq && oldFreq != newFreq)
            {
                previousFrequency_ = oldFreq;
                previousRadioMode_ = oldRadioMode;
            }
            wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency = newFreq;
            if (oldFreq != newFreq)
            {
                for (auto& ptr : wxGetApp().m_reporters)
                {
                    ptr->freqChange(wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency);
                }
            }
            
            if (!frequencyEntryEdited_ && !m_cboReportFrequency->IsPopupShown())
                m_cboReportFrequency->ChangeValue(freqString);
        }
        m_txtModeStatus->Refresh();

        // Auto-save outgoing band levels, then load the new band's levels
        auto newBandEnum = FreeDVReporterDialog::getFilterForFrequency_(newFreq);
        if (!staleFrequency && newBandEnum != BAND_OTHER && newBandEnum != lastBand_)
        {
            autoSaveCurrentBandLevels_();
            lastBand_ = newBandEnum;
            loadTxAttenForBand_(newBandEnum);
            loadTuneAttenForBand_(newBandEnum);
            applyTxLevel(); // apply both loaded values in one call
        }
    });
}

void MainFrame::onRadioConnected_(IRigController* controller)
{
    CallAfter([this, controller]() {
        const auto& activeRig = wxGetApp().rigFrequencyController;
        if (activeRig.get() != controller) return;

        // Connection observes the live dial. Only an operator action can tune it.
        if (!horizonLogCatEndpoint_.empty())
            SetStatusText(_("Horizon LOG CAT via ") + horizonLogCatEndpoint_);
    });
}

void MainFrame::onRadioDisconnected_(IRigController* controller)
{
    CallAfter([this, controller]() {
        if (wxGetApp().rigFrequencyController.get() != controller) return;
        actualCatFrequency_ = 0;
        actualRadioMode_ = IRigFrequencyController::UNKNOWN;
        updateEscherRadioGuard_();
        if (requestedCatFrequency_) catTuningUnconfirmed_ = true;
        m_txtModeStatus->SetLabel(_("unk"));
        m_txtModeStatus->Enable(false);
        if (m_txtModeStatus->GetToolTip()) m_txtModeStatus->UnsetToolTip();
        if (m_bannerRadio->GetToolTip()) m_bannerRadio->UnsetToolTip();
    });
}

//-------------------------------------------------------------------------
// onRigPttChange_(): called (from the rig control thread) once the radio
// has acknowledged a PTT change.
//-------------------------------------------------------------------------
void MainFrame::onRigPttChange_(bool pttState)
{
    if (pttState)
    {
        return;
    }
    
    // The radio is back in RX. If we're still waiting for that after TX,
    // resume RX once audio captured while it was transmitting has made it
    // through the input device.
    auto now = std::chrono::steady_clock::now();
    auto nowInNanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
    if (g_rxMutedUntilNs.load(std::memory_order_acquire) > nowInNanoseconds)
    {
        auto resumeAt = now + std::chrono::microseconds(g_rxInputLatencyUs.load(std::memory_order_acquire));
        g_rxMutedUntilNs.store(
            std::chrono::duration_cast<std::chrono::nanoseconds>(resumeAt.time_since_epoch()).count(),
            std::memory_order_release);
        log_info("Radio confirmed PTT off, resuming RX in %d us", (int)g_rxInputLatencyUs.load(std::memory_order_acquire));
    }
}

// Attempt to talk to rig using Hamlib

bool MainFrame::OpenHamlibRig() {
    const bool shared = !horizonLogCatEndpoint_.empty();
    const bool useHamlibPtt = wxGetApp().appConfiguration.rigControlConfiguration.hamlibUseForPTT;
    if (!shared && !useHamlibPtt)
        return false;
    int rig = shared ? HamlibRigController::RigModelToIndex(2) : wxGetApp().m_intHamlibRig;    
    if (rig == -1)
    {
        CallAfter([&]() {
            wxMessageBox(_("The radio's model is empty. This is likely due to changes in Hamlib between FreeDV releases. Please click Stop Modem, double-check your CAT settings and push Start Modem again."), _("Error"), wxOK | wxICON_ERROR, this);
        });
        return false;
    }
    
    wxString port = shared ? horizonLogCatEndpoint_ : wxGetApp().appConfiguration.rigControlConfiguration.hamlibSerialPort.get();
    wxString pttPort = wxGetApp().appConfiguration.rigControlConfiguration.hamlibPttSerialPort;
    const auto pttType = useHamlibPtt
        ? static_cast<HamlibRigController::PttType>(wxGetApp().appConfiguration.rigControlConfiguration.hamlibPTTType.get())
        : HamlibRigController::PTT_VIA_NONE;
    
    int serial_rate = shared ? 0 : wxGetApp().appConfiguration.rigControlConfiguration.hamlibSerialRate.get();
    if (wxGetApp().CanAccessSerialPort((const char*)port.ToUTF8()) && (
        pttType == HamlibRigController::PTT_VIA_CAT || pttType == HamlibRigController::PTT_VIA_NONE || wxGetApp().CanAccessSerialPort((const char*)pttPort.ToUTF8())))
    {
        auto tmp = std::make_shared<HamlibRigController>(
            rig, (const char*)port.mb_str(wxConvUTF8), serial_rate, shared ? 0 : wxGetApp().appConfiguration.rigControlConfiguration.hamlibIcomCIVAddress.get(),
            pttType, pttType == HamlibRigController::PTT_VIA_CAT || pttType == HamlibRigController::PTT_VIA_NONE ? (const char*)port.mb_str(wxConvUTF8) : (const char*)pttPort.mb_str(wxConvUTF8),
            false, // Tuning is changed only by an explicit operator action.
            wxGetApp().appConfiguration.rigControlConfiguration.hamlibEnableFreqChangesOnly,
            !shared && wxGetApp().appConfiguration.rigControlConfiguration.hamlibForceRTSOn,
            !shared && wxGetApp().appConfiguration.rigControlConfiguration.hamlibForceDTROn,
            shared);

        wxGetApp().rigFrequencyController = tmp;
        
        wxGetApp().rigFrequencyController->onRigError += [this](IRigController*, std::string const& err)
        {
            CallAfter([&, err]() {
                // TRANSLATORS: %s is the error message returned by Hamlib.
                lastCatError_ = wxString::FromUTF8(err.c_str());
                if (!m_RxRunning.load(std::memory_order_acquire) && !modemTransition_)
                    SetStatusText(lastCatError_);
                else
                    wxMessageBox(lastCatError_, _("Hamlib CAT"), wxOK | wxICON_ERROR, this);
            });
        };

        tmp->onTxMeter += [this](HamlibRigController* controller,
            HamlibRigController::TxMeter meter, float value, bool watts, bool supported)
        {
            CallAfter([this, controller, meter, value, watts, supported]() {
                if (wxGetApp().rigFrequencyController.get() != controller || !IsRadioTransmitting() ||
                    endingTx.load(std::memory_order_acquire)) return;

                wxString text = wxS("\u2014");
                if (std::isfinite(value))
                {
                    switch (meter)
                    {
                        case HamlibRigController::TxMeter::Swr:
                            if (value >= 1) text = wxString::Format("%.1f", value);
                            break;
                        case HamlibRigController::TxMeter::Power:
                            text = watts ? wxString::Format("%.0f W", value) : wxString::Format("%.0f%%", 100.0 * value);
                            break;
                        case HamlibRigController::TxMeter::Alc:
                            text = wxString::Format("%.0f%%", 100.0 * value);
                            break;
                    }
                }

                auto* label = m_txMeterValues[static_cast<unsigned>(meter)];
                if (label->GetLabel() != text) label->SetLabel(text);
                const auto tip = !supported ? _("The radio does not provide this measurement via CAT.") :
                    text == wxS("\u2014") ? _("No reading returned by CAT.") : text;
                if (label->GetToolTipText() != tip) label->SetToolTip(tip);
            });
        };

        tmp->onFreqModeReadError += [this](IRigFrequencyController* controller, const std::string& error)
        {
            CallAfter([this, controller, error]() {
                if (wxGetApp().rigFrequencyController.get() != controller) return;

                const auto detail = wxString::FromUTF8(error.c_str());
                lastCatError_ = detail;
                m_txtModeStatus->SetLabel(_("CAT retrying"));
                m_txtModeStatus->SetForegroundColour(wxColour(*wxRED));
                m_txtModeStatus->Enable(true);
                m_txtModeStatus->SetToolTip(detail);
                m_bannerRadio->SetToolTip(detail);
            });
        };

        wxGetApp().rigFrequencyController->onRigConnected += [&](IRigController* ptr) {
            onRadioConnected_(ptr);
        };

        wxGetApp().rigFrequencyController->onRigDisconnected += [&](IRigController* ptr) {
            onRadioDisconnected_(ptr);
        };

        wxGetApp().rigFrequencyController->onFreqModeChange += [&](IRigFrequencyController* ptr, uint64_t freq, IRigFrequencyController::Mode mode) {
            onFrequencyModeChange_(ptr, freq, mode);
        };
        
        if (useHamlibPtt)
            tmp->onPttChange += [this](IRigPttController*, bool state) {
                onRigPttChange_(state);
            };
        wxGetApp().rigFrequencyController->connect();
        return true;
    }
    else
    {
        return false;
    }
}

#if defined(WIN32)
// TBD -- a lot of this can be combined with the Hamlib logic above.
void MainFrame::OpenOmniRig() 
{
    auto tmp = std::make_shared<OmniRigController>(
        wxGetApp().appConfiguration.rigControlConfiguration.omniRigRigId,
        false, // Tuning is changed only by an explicit operator action.
        wxGetApp().appConfiguration.rigControlConfiguration.hamlibEnableFreqChangesOnly);

    // OmniRig also controls PTT.
    wxGetApp().rigFrequencyController = tmp;
    tmp->onPttChange += [this](IRigPttController*, bool state) {
        onRigPttChange_(state);
    };

    wxGetApp().rigFrequencyController->onRigError += [this](IRigController*, std::string err)
    {
        CallAfter([&, err]() {
            // TRANSLATORS: %s is the error message returned by OmniRig.
            wxString fullErr = wxString::Format(_("Couldn't connect to Radio with OmniRig: %s"), wxString::FromUTF8(err.c_str()));
            lastCatError_ = fullErr;
            if (!m_RxRunning.load(std::memory_order_acquire) && !modemTransition_)
                SetStatusText(fullErr);
            else
                wxMessageBox(fullErr, _("Error"), wxOK | wxICON_ERROR, this);
        });
    };

    wxGetApp().rigFrequencyController->onRigConnected += [&](IRigController* ptr) {
        onRadioConnected_(ptr);
    };

    wxGetApp().rigFrequencyController->onRigDisconnected += [&](IRigController* ptr) {
        onRadioDisconnected_(ptr);
    };

    wxGetApp().rigFrequencyController->onFreqModeChange += [&](IRigFrequencyController* ptr, uint64_t freq, IRigFrequencyController::Mode mode) {
        onFrequencyModeChange_(ptr, freq, mode);
    };

    wxGetApp().rigFrequencyController->connect();
}
#endif // defined(WIN32)

//-------------------------------------------------------------------------
// OnTop()
//-------------------------------------------------------------------------
void MainFrame::OnTop(wxCommandEvent& event)
{
    auto style = GetWindowStyle();

    // Clear wxSTAY_ON_TOP first if it's already set.
    style &= ~wxSTAY_ON_TOP;
    
    // (Re)set wxSTAY_ON_TOP depending on whether the menu option is checked.
    if (event.IsChecked())
    {
        style |= wxSTAY_ON_TOP;
    }

    SetWindowStyle(style);
}

//-------------------------------------------------------------------------
// OnDeleteConfig()
//-------------------------------------------------------------------------
void MainFrame::OnDeleteConfig(wxCommandEvent&)
{
    wxMessageDialog messageDialog(
        this, _("Would you like to restore configuration to defaults?"), _("Restore Defaults"),
        wxYES_NO | wxICON_QUESTION | wxCENTRE);

    auto answer = ShowMessageDialog(messageDialog);
    if (answer == wxID_YES)
    {
        if(pConfig->DeleteAll())
        {
            if (wxGetApp().m_sharedReporterObject)
            {
                wxGetApp().m_sharedReporterObject = nullptr;
            }

            DestroyReporterPane();
            
            // Resets all configuration to defaults.
            loadConfiguration_();

            wxMessageBox(_("Config file/registry key successfully deleted."), _("Restore Defaults"), wxOK | wxICON_INFORMATION, this);
        }
        else
        {
            wxMessageBox(_("Deleting config file/registry key failed."), _("Restore Defaults"), wxOK | wxICON_ERROR, this);
        }
    }
}

//-------------------------------------------------------------------------
// OnDeleteConfigUI()
//-------------------------------------------------------------------------
void MainFrame::OnDeleteConfigUI( wxUpdateUIEvent& event )
{
    event.Enable(!m_RxRunning.load(std::memory_order_acquire));
}

//-------------------------------------------------------------------------
// bandNameForFilter() - maps FilterFrequency enum to config key string
//-------------------------------------------------------------------------
static wxString bandNameForFilter(FilterFrequency band)
{
    switch (band)
    {
        case BAND_160M:    return "160m";
        case BAND_80M:     return "80m";
        case BAND_60M:     return "60m";
        case BAND_40M:     return "40m";
        case BAND_30M:     return "30m";
        case BAND_20M:     return "20m";
        case BAND_17M:     return "17m";
        case BAND_15M:     return "15m";
        case BAND_12M:     return "12m";
        case BAND_10M:     return "10m";
        case BAND_VHF_UHF: return "vhfuhf";
        default:           return "";
    }
}

// autoSaveCurrentBandLevels_() - if the current band has saved per-band
// values, update them with the current live levels.
//-------------------------------------------------------------------------
void MainFrame::autoSaveCurrentBandLevels_(bool writeConfig)
{
    // Use lastBand_ (not the current reporting frequency) so that on a band
    // change we save the *outgoing* band's levels before loading the new one.
    wxString bandName = bandNameForFilter(lastBand_);
    if (bandName.IsEmpty())
        return;
    bool changed = false;
    auto& txAtten = wxGetApp().appConfiguration.txAttenByBand;
    if (txAtten->find(bandName) != txAtten->end())
    {
        txAtten->insert_or_assign(bandName, g_txLevel);
        changed = true;
    }
    auto& tuneAtten = wxGetApp().appConfiguration.tuneAttenByBand;
    if (tuneAtten->find(bandName) != tuneAtten->end())
    {
        tuneAtten->insert_or_assign(bandName, g_tuneLevel);
        changed = true;
    }
    if (changed && writeConfig)
        wxGetApp().appConfiguration.save(pConfig);
}

// loadTxAttenForBand_() - load saved TX attenuation for the given band
//-------------------------------------------------------------------------
void MainFrame::loadTxAttenForBand_(FilterFrequency band)
{
    wxString bandName = bandNameForFilter(band);
    auto& atten = wxGetApp().appConfiguration.txAttenByBand;
    auto it = atten->find(bandName);
    g_txLevel = (it != atten->end()) ? it->second : (int)wxGetApp().appConfiguration.transmitLevel;
    txLoadedLevel_ = g_txLevel; // snapshot for Restore
    // Caller is responsible for calling applyTxLevel() after all band values are loaded.
}

// loadTuneAttenForBand_() - load saved tune attenuation for the given band
//-------------------------------------------------------------------------
void MainFrame::loadTuneAttenForBand_(FilterFrequency band)
{
    wxString bandName = bandNameForFilter(band);
    auto& atten = wxGetApp().appConfiguration.tuneAttenByBand;
    auto it = atten->find(bandName);
    g_tuneLevel = (it != atten->end()) ? it->second : (int)wxGetApp().appConfiguration.tuneLevel;
    tuneLoadedLevel_ = g_tuneLevel; // snapshot for Restore
    // Caller is responsible for calling applyTxLevel() after all band values are loaded.
}

void MainFrame::syncTxDriveControls_()
{
    int level = m_btnTogTune->GetValue() ? g_tuneLevel : g_txLevel;
    m_sliderTxDrive->SetValue(level);
    auto label = wxString::Format(MIC_SPKR_LEVEL_FORMAT_STR,
        wxNumberFormatter::ToString(level / 10.0, 1), DECIBEL_STR);
    m_txtTxLevelNum->SetLabel(label);
    m_textAlcDrive->SetLabel(label);
}

// applyTxLevel() - shared helper to apply g_txLevel and update the UI
//-------------------------------------------------------------------------
void MainFrame::applyTxLevel()
{
    bool isTuning = m_btnTogTune->GetValue();

    if (g_txLevel < TX_ATTENUATION_MIN) g_txLevel = TX_ATTENUATION_MIN;
    if (g_txLevel > TX_ATTENUATION_MAX) g_txLevel = TX_ATTENUATION_MAX;
    g_txLevelScale.store(exp(g_txLevel / 10.0 / 20.0 * log(10.0)), std::memory_order_release);

    if (g_tuneLevel < TX_ATTENUATION_MIN) g_tuneLevel = TX_ATTENUATION_MIN;
    if (g_tuneLevel > TX_ATTENUATION_MAX) g_tuneLevel = TX_ATTENUATION_MAX;
    g_tuneLevelScale.store(exp(g_tuneLevel / 10.0 / 20.0 * log(10.0)), std::memory_order_release);

    syncTxDriveControls_();

    // Only update the global defaults when the current band has no per-band
    // override, so that per-band values don't contaminate the global default.
    // Use the current reporting frequency directly rather than lastBand_ to
    // avoid stale state before the first band-change event fires.
    wxString bandName = bandNameForFilter(FreeDVReporterDialog::getFilterForFrequency_(
        wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency));
    if (isTuning)
    {
        if (bandName.IsEmpty() || wxGetApp().appConfiguration.tuneAttenByBand->find(bandName) == wxGetApp().appConfiguration.tuneAttenByBand->end())
            wxGetApp().appConfiguration.tuneLevel = g_tuneLevel;
    }
    else
    {
        if (bandName.IsEmpty() || wxGetApp().appConfiguration.txAttenByBand->find(bandName) == wxGetApp().appConfiguration.txAttenByBand->end())
            wxGetApp().appConfiguration.transmitLevel = g_txLevel;
    }
}

void MainFrame::OnTxLevelDecrBig( wxCommandEvent& ) { if (m_btnTogTune->GetValue()) g_tuneLevel -= TX_ATTENUATION_LARGE_STEP; else g_txLevel -= TX_ATTENUATION_LARGE_STEP; applyTxLevel(); }
void MainFrame::OnTxLevelDecr( wxCommandEvent& )    { if (m_btnTogTune->GetValue()) g_tuneLevel -= TX_ATTENUATION_SMALL_STEP;  else g_txLevel -= TX_ATTENUATION_SMALL_STEP;  applyTxLevel(); }
void MainFrame::OnTxLevelIncr( wxCommandEvent& )    { if (m_btnTogTune->GetValue()) g_tuneLevel += TX_ATTENUATION_SMALL_STEP;  else g_txLevel += TX_ATTENUATION_SMALL_STEP;  applyTxLevel(); }
void MainFrame::OnTxLevelIncrBig( wxCommandEvent& ) { if (m_btnTogTune->GetValue()) g_tuneLevel += TX_ATTENUATION_LARGE_STEP; else g_txLevel += TX_ATTENUATION_LARGE_STEP; applyTxLevel(); }

void MainFrame::OnTxLevelMouseWheel( wxMouseEvent& event )
{
    int delta = (event.GetWheelRotation() > 0) ? TX_ATTENUATION_SMALL_STEP : -TX_ATTENUATION_SMALL_STEP;
    if (m_btnTogTune->GetValue()) g_tuneLevel += delta; else g_txLevel += delta;
    applyTxLevel();
}

void MainFrame::OnTxLevelContextMenu( wxContextMenuEvent& )
{
    uint64_t freq = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency;
    FilterFrequency bandEnum = FreeDVReporterDialog::getFilterForFrequency_(freq);
    wxString bandName = bandNameForFilter(bandEnum); // string used for display labels and map keys

    if (bandName.IsEmpty())
        return;

    auto& atten = wxGetApp().appConfiguration.txAttenByBand;
    bool hasSaved = (atten->find(bandName) != atten->end());

    wxMenu menu;
    wxString toggleLabel = hasSaved
        ? wxString::Format(_("Disable auto-save of TX atten for %s"), bandName)
        : wxString::Format(_("Enable auto-save of TX atten for %s"),  bandName);
    auto toggleItem  = menu.Append(wxID_ANY, toggleLabel);
    auto restoreItem = menu.Append(wxID_ANY, wxString::Format(_("Restore TX atten level for %s"), bandName));
    restoreItem->Enable(hasSaved);

    // Toggle: Enable saves the current level and opts the band into auto-save;
    // Disable removes the entry so the band reverts to the global default.
    menu.Bind(wxEVT_MENU, [this, bandName, hasSaved](wxCommandEvent&) {
        if (hasSaved)
            wxGetApp().appConfiguration.txAttenByBand->erase(bandName);
        else
        {
            txLoadedLevel_ = g_txLevel; // record restore point at Enable time
            wxGetApp().appConfiguration.txAttenByBand->insert_or_assign(bandName, g_txLevel);
        }
        wxGetApp().appConfiguration.save(pConfig);
    }, toggleItem->GetId());
    // Restore reverts to txLoadedLevel_: the value active when this band was
    // entered or when Enable was last clicked, whichever is more recent.
    // Using a snapshot avoids the case where auto-save on band departure has
    // already overwritten the map entry with the adjusted value.
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        g_txLevel = txLoadedLevel_;
        applyTxLevel();
    }, restoreItem->GetId());

    ShowPopupMenu(this, &menu);
}

void MainFrame::OnTuneAttenContextMenu( wxContextMenuEvent& )
{
    wxMenu menu;

    auto minItem = menu.Append(wxID_ANY,
        wxString::Format(_("Set tune output to minimum (%d dB)"), TX_ATTENUATION_MIN / 10));
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        g_tuneLevel = TX_ATTENUATION_MIN;
        applyTxLevel();
    }, minItem->GetId());

    uint64_t freq = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency;
    FilterFrequency bandEnum = FreeDVReporterDialog::getFilterForFrequency_(freq);
    wxString bandName = bandNameForFilter(bandEnum);

    if (!bandName.IsEmpty())
    {
        menu.AppendSeparator();
        auto& atten = wxGetApp().appConfiguration.tuneAttenByBand;
        bool hasSaved = (atten->find(bandName) != atten->end());

        wxString toggleLabel = hasSaved
            ? wxString::Format(_("Disable auto-save of tune atten for %s"), bandName)
            : wxString::Format(_("Enable auto-save of tune atten for %s"),  bandName);
        auto toggleItem  = menu.Append(wxID_ANY, toggleLabel);
        auto restoreItem = menu.Append(wxID_ANY, wxString::Format(_("Restore tune atten level for %s"), bandName));
        restoreItem->Enable(hasSaved);

        menu.Bind(wxEVT_MENU, [this, bandName, hasSaved](wxCommandEvent&) {
            if (hasSaved)
                wxGetApp().appConfiguration.tuneAttenByBand->erase(bandName);
            else
            {
                tuneLoadedLevel_ = g_tuneLevel;
                wxGetApp().appConfiguration.tuneAttenByBand->insert_or_assign(bandName, g_tuneLevel);
            }
            wxGetApp().appConfiguration.save(pConfig);
        }, toggleItem->GetId());
        menu.Bind(wxEVT_MENU, [this](wxCommandEvent&) {
            g_tuneLevel = tuneLoadedLevel_;
            applyTxLevel();
        }, restoreItem->GetId());
    }

    ShowPopupMenu(this, &menu);
}

//-------------------------------------------------------------------------
// OnChangeMicSpkrLevel()
//-------------------------------------------------------------------------
void MainFrame::OnChangeMicSpkrLevel( wxScrollEvent& )
{
    auto sliderLevel = (double)m_sliderMicSpkrLevel->GetValue() / 10.0;
    wxGetApp().appConfiguration.filterConfiguration.spkOutChannel.volInDB = sliderLevel;
    m_newSpkOutFilter.store(true, std::memory_order_release);
    
    wxString fmtString = wxString::Format(MIC_SPKR_LEVEL_FORMAT_STR, wxNumberFormatter::ToString((double)sliderLevel, 1), DECIBEL_STR);
    m_txtMicSpkrLevelNum->SetLabel(fmtString);
}

void MainFrame::syncSpeakerLevelWithConfiguration()
{
    double sliderVal = wxGetApp().appConfiguration.filterConfiguration.spkOutChannel.volInDB;

    if ((sliderVal * 10) != m_sliderMicSpkrLevel->GetValue())
    {
        m_sliderMicSpkrLevel->SetValue(sliderVal * 10);
        m_sliderMicSpkrLevel->Refresh();
        wxString fmt = wxString::Format(MIC_SPKR_LEVEL_FORMAT_STR, wxNumberFormatter::ToString(sliderVal, 1), DECIBEL_STR);
        m_txtMicSpkrLevelNum->SetLabel(fmt);
    }
}

void MainFrame::setsnrBeta(bool snrSlow)
{
    if(snrSlow)
    {
        m_snrBeta = 0.95; // make this closer to 1.0 to smooth SNR est further
    }
    else
    {
        m_snrBeta = 0.0; // no smoothing of SNR estimate from demodulator
    }
}

//-------------------------------------------------------------------------
// OnCheckSQClick()
//-------------------------------------------------------------------------
void MainFrame::OnCheckSNRClick(wxCommandEvent&)
{
    wxGetApp().appConfiguration.snrSlow = m_ckboxSNR->GetValue();
    setsnrBeta(wxGetApp().appConfiguration.snrSlow);
}

static bool PttKeyDown_ = false;
static bool MomentaryPttKeyOwnsTx_ = false;
int MainApp::FilterEvent(wxEvent& event)
{
    if (!frame) return Event_Skip;
    if ((event.GetEventType() == wxEVT_KEY_DOWN) &&
        (((wxKeyEvent&)event).GetKeyCode() == wxGetApp().appConfiguration.pttKeyCode))
        {
            bool pttKeyChanging = !PttKeyDown_;
            PttKeyDown_ = true;

            // only use space to toggle PTT if we are running and no modal dialogs (like options) up
            bool mainWindowActive = frame->IsActive();
            const bool editingText = dynamic_cast<wxTextEntry*>(wxWindow::FindFocus()) ||
                dynamic_cast<wxTextEntry*>(event.GetEventObject()) ||
                (frame->m_reporterDialog && frame->m_reporterDialog->isTextMessageFieldInFocus());
            if (editingText) return Event_Skip;
#ifdef HORIZON_NBTV
            if (freedvInterface.voiceImagePhotoOnly()) return Event_Processed;
#endif
            bool totWarningActive = frame->m_totWarningDialog_ != nullptr && frame->m_totWarningDialog_->IsActive();
            bool tuneActive = frame->m_btnTogTune->GetValue();

            // m_pttKeyRequireRelease_ blocks a key held through a forced TX stop
            // (e.g. TOT) from immediately restarting TX -- see main.h.
            if (frame->m_RxRunning.load(std::memory_order_acquire) && !tuneActive && !frame->m_pttKeyRequireRelease_ &&
                (mainWindowActive || totWarningActive) &&
                wxGetApp().appConfiguration.enableSpaceBarForPTT && !frame->isReceiveOnly()) {

                // space bar controls tx/rx if keyer not running
                if (frame->vk_state == VK_IDLE) {
                    if (wxGetApp().appConfiguration.pttMomentaryMode) {
                        // Momentary mode: start TX only on the initial key press (not repeated events).
                        if (pttKeyChanging && !g_tx.load(std::memory_order_acquire)) {
                            MomentaryPttKeyOwnsTx_ = true;
                            frame->m_btnTogPTT->SetValue(true);
                            frame->m_btnTogPTT->SetBackgroundColour(HorizonPalette::LiveTx);
                            frame->togglePTT();
                        }
                    } else if (pttKeyChanging) {
                        // Latching mode: toggle TX state on each key press.
                        if (frame->m_btnTogPTT->GetValue())
                            frame->m_btnTogPTT->SetValue(false);
                        else
                            frame->m_btnTogPTT->SetValue(true);

                        frame->togglePTT();
                    }
                }
                else // space bar stops keyer
                    frame->VoiceKeyerProcessEvent(VK_SPACE_BAR);

                return Event_Processed; // absorb key so we don't toggle control with focus (e.g. Start)

            }
        }

    // In momentary mode, stop TX when the PTT key is released.
    if ((event.GetEventType() == wxEVT_KEY_UP) &&
        (((wxKeyEvent&)event).GetKeyCode() == wxGetApp().appConfiguration.pttKeyCode))
        {
            PttKeyDown_ = false;

            if (std::exchange(MomentaryPttKeyOwnsTx_, false) && frame->m_RxRunning.load(std::memory_order_acquire)) {

                if (frame->vk_state == VK_IDLE) {
                    if (g_tx.load(std::memory_order_acquire)) {
                        frame->m_btnTogPTT->SetValue(false);
                        frame->m_btnTogPTT->SetBackgroundColour(HorizonPalette::Waiting);
                        frame->togglePTT();
                    } else if (frame->m_btnTogPTT->GetValue()) {
                        // Key released before g_tx caught up -- likely still inside
                        // togglePTT()'s TX/RX delay loop for the start that's in
                        // progress. Calling togglePTT() here would no-op against its
                        // re-entrancy guard, so remember the release and let
                        // togglePTT() action it once the start finishes -- see
                        // m_momentaryKeyReleasedDuringChangeover_ in main.h.
                        log_info("PTT key released mid-changeover -- deferring momentary stop");
                        frame->m_momentaryKeyReleasedDuringChangeover_ = true;
                    }
                }
                return Event_Processed;
            }
        }

    return Event_Skip;
}

void MainFrame::OnSetMonitorTxAudio( wxCommandEvent& event )
{
    wxGetApp().appConfiguration.monitorTxAudio = event.IsChecked();
    g_monitorTxAudio.store(wxGetApp().appConfiguration.monitorTxAudio, std::memory_order_release);
    adjustMonitorPttVolMenuItem_->Enable(wxGetApp().appConfiguration.monitorTxAudio);
}

void MainFrame::OnSetMonitorTxAudioVol( wxCommandEvent& )
{
    auto popup = new MonitorVolumeAdjPopup(this, wxGetApp().appConfiguration.monitorTxAudioVol, g_monitorTxAudioVol);
    popup->Popup();
}

//-------------------------------------------------------------------------
// OnTogBtnPTTRightClick(): show right-click menu for PTT button
//-------------------------------------------------------------------------
void MainFrame::OnTogBtnPTTRightClick( wxContextMenuEvent& )
{
    ShowPopupMenu(m_btnTogPTT, pttPopupMenu_, LeftOffsetContextMenuPosition(m_btnTogPTT));
}

//-------------------------------------------------------------------------
// OnTogBtnPTTMouseDown()
// Set TX colour immediately on mouse press when going RX->TX, avoiding a GTK
// blue-flash during the TX delay before togglePTT() sets it on release.
// Only fires when the pipeline is genuinely in RX (g_tx false); during the
// TX->RX drain g_tx is still true, so clicks there are correctly ignored.
// NOTE for upstream: this is a simple cosmetic fix. A fuller alternative would
// be to start TX here on press and suppress the togglePTT() call on release.
//-------------------------------------------------------------------------
void MainFrame::OnTogBtnPTTMouseDown(wxMouseEvent& event)
{
    if (txChangeoverOccurring_) return;
    event.Skip();
}

//-------------------------------------------------------------------------
// OnTogBtnPTTMouseLeave()
// Reset premature TX colour if mouse leaves button before release and TX
// has not actually started, preventing a stuck-red button.
//-------------------------------------------------------------------------
void MainFrame::OnTogBtnPTTMouseLeave(wxMouseEvent& event)
{
    if (!m_btnTogPTT->GetValue() && !g_tx.load(std::memory_order_acquire))
    {
        m_btnTogPTT->SetBackgroundColour(HorizonPalette::Waiting);
#if !defined(__APPLE__)
        // macOS limitations prevent the foreground color of toggle buttons from being 
        // reliably set, so don't mess with it in the first place.
        m_btnTogPTT->SetForegroundColour(*wxBLACK);
#endif // !defined(__APPLE__)
        m_btnTogPTT->Refresh();
    }
    event.Skip();
}

//-------------------------------------------------------------------------
// OnTogBtnPTT ()
//-------------------------------------------------------------------------
void MainFrame::StartHeldPtt()
{
    if (requestedCatFrequency_ || holdingPtt_ || txChangeoverOccurring_ || !m_btnTogPTT->IsEnabled() ||
        !m_RxRunning.load(std::memory_order_acquire) || isReceiveOnly() ||
        g_tx.load(std::memory_order_acquire) || vk_state == VK_TX || m_btnTogTune->GetValue())
        return;

    holdingPtt_ = true;
    m_btnHoldPTT->CaptureMouse();
    m_btnHoldPTT->SetBackgroundColour(HorizonPalette::LiveTx);
    togglePTT();
}

void MainFrame::ReleaseHeldPtt()
{
    if (!holdingPtt_)
        return;
    holdingPtt_ = false;
    if (m_btnHoldPTT->HasCapture())
        m_btnHoldPTT->ReleaseMouse();
    m_btnHoldPTT->SetBackgroundColour(HorizonPalette::Waiting);
    if (txChangeoverOccurring_)
        m_momentaryKeyReleasedDuringChangeover_ = true;
    else if (g_tx.load(std::memory_order_acquire))
        togglePTT();
}

#if defined(WIN32)
void MainFrame::StartBluetoothPtt()
{
    auto& config = wxGetApp().appConfiguration.rigControlConfiguration;
    if (!config.useBluetoothPTT.get()) return;
    const int widths[] = { -2, -1 };
    m_statusBar1->SetFieldsCount(2, widths);
    bluetoothPttToken_ = config.bluetoothPTTDevice.get();
    if (!BluetoothPttProcess::validToken(bluetoothPttToken_) ||
        !wxFileName::FileExists(BluetoothPttProcess::helperPath()))
    {
        SetStatusText(_("BLE PTT: check settings / installation"), 1);
        return;
    }
    bluetoothPttGate_.lost();
    bluetoothPttStartedTx_ = false;
    bluetoothPttRetry_ = BluetoothPttGate::Clock::now();
    SetStatusText(_("BLE PTT: connecting"), 1);
    bluetoothPttTimer_.Start(30);
}

void MainFrame::StopBluetoothPtt()
{
    bluetoothPttTimer_.Stop();
    bluetoothPttProcess_.stop();
    bluetoothPttGate_.lost();
    ReconcileBluetoothPtt();
    if (m_statusBar1->GetFieldsCount() > 1)
    {
        SetStatusText(wxEmptyString, 1);
        m_statusBar1->SetFieldsCount(1);
    }
}

bool MainFrame::CanStartBluetoothPtt()
{
    if (terminating_ || modemTransition_ || txChangeoverOccurring_ || requestedCatFrequency_ ||
        holdingPtt_ || !m_RxRunning.load(std::memory_order_acquire) ||
        !m_btnTogPTT->IsEnabled() || m_btnTogPTT->GetValue() ||
        g_tx.load(std::memory_order_acquire) || isReceiveOnly() || vk_state != VK_IDLE ||
        m_btnTogTune->GetValue())
        return false;
#ifdef HORIZON_NBTV
    if (IsNbtvTransmissionActive()) return false;
#endif
    // The BLE input also works in the background, but must never start TX
    // while a modal setup or confirmation window is open.
    for (auto node = wxTopLevelWindows.GetFirst(); node; node = node->GetNext())
    {
        auto dialog = wxDynamicCast(node->GetData(), wxDialog);
        if (dialog && dialog->IsModal()) return false;
    }
    return true;
}

void MainFrame::ReconcileBluetoothPtt()
{
    if (!bluetoothPttGate_.wantsTx() && bluetoothPttStartedTx_)
    {
        bluetoothPttStartedTx_ = false;
        if (txChangeoverOccurring_)
            m_momentaryKeyReleasedDuringChangeover_ = true;
        else if (g_tx.load(std::memory_order_acquire))
            togglePTT();
    }
    else if (bluetoothPttGate_.wantsTx() && !bluetoothPttStartedTx_)
    {
        if (CanStartBluetoothPtt())
        {
            // Mark the attempt before togglePTT yields so a re-entrant release
            // can still stop it. Clear ownership if TX never actually started.
            bluetoothPttStartedTx_ = true;
            togglePTT();
            if (!g_tx.load(std::memory_order_acquire))
            {
                bluetoothPttStartedTx_ = false;
                bluetoothPttGate_.forceStop();
            }
        }
        else
            bluetoothPttGate_.forceStop();
    }
}

void MainFrame::OnBluetoothPttTimer(wxTimerEvent&)
{
    auto now = BluetoothPttGate::Clock::now();
    if (bluetoothPttGate_.expire(now) ||
        (bluetoothPttProcess_.running() && now - bluetoothPttLastMessage_ >= std::chrono::seconds(45)))
    {
        bluetoothPttGate_.lost();
        bluetoothPttProcess_.stop();
        bluetoothPttRetry_ = now + std::chrono::seconds(2);
    }
    if (!bluetoothPttProcess_.running())
    {
        bluetoothPttGate_.lost();
        bluetoothPttProcess_.stop();
        SetStatusText(_("BLE PTT: reconnecting"), 1);
        if (now >= bluetoothPttRetry_)
        {
            if (!bluetoothPttProcess_.start(bluetoothPttToken_))
                SetStatusText(_("BLE PTT: helper unavailable"), 1);
            bluetoothPttLastMessage_ = now;
            bluetoothPttRetry_ = now + std::chrono::seconds(3);
        }
    }
    else
    {
        // Process a whole batch before toggling TX. A press/release that both
        // happened before the next timer tick must not leave the radio keyed.
        for (const auto& line : bluetoothPttProcess_.lines())
        {
            if (line == "READY" || line == "LOST" || line == "HEARTBEAT")
                bluetoothPttLastMessage_ = now;
            bluetoothPttGate_.message(line, CanStartBluetoothPtt(), now);
        }
        if (!bluetoothPttProcess_.running())
            bluetoothPttGate_.lost();
        SetStatusText(bluetoothPttGate_.ready() ? _("BLE PTT: connected") : _("BLE PTT: connecting"), 1);
    }
    ReconcileBluetoothPtt();
}
#endif

void MainFrame::OnTogBtnPTT (wxCommandEvent&)
{
#ifdef HORIZON_NBTV
    if (freedvInterface.voiceImagePhotoOnly())
    {
        m_btnTogPTT->SetValue(IsRadioTransmitting());
        return;
    }
    if (IsNbtvTransmissionActive())
    {
        if (IsStoppingNbtvTransmission())
            m_btnTogPTT->SetValue(IsRadioTransmitting());
        else
            StopNbtvTransmission();
        return;
    }
#endif
    if (holdingPtt_)
    {
        ReleaseHeldPtt();
        return;
    }

    if (vk_state == VK_TX)
    {
        // Disable TX via VK code to prevent state inconsistencies.
        VoiceKeyerProcessEvent(VK_SPACE_BAR);
    }
    else 
    {
        togglePTT();
    }
}

void MainFrame::playTotBeep_()
{
    log_info("Playing TOT beep");

    if (g_totBeepActive.load(std::memory_order_acquire))
        return;

    g_totBeepActive.store(true, std::memory_order_release);
}

void MainFrame::stopTotBeep_()
{
    log_info("Stopping TOT beep");
    m_totLastBeepTime_ = {};
    if (!g_totBeepActive.load(std::memory_order_acquire))
        return;

    g_totBeepActive.store(false, std::memory_order_release);
}

//-------------------------------------------------------------------------
// OnTOTTimer()
// Time-Out Timer handler: fires when the configured TX time limit expires.
//-------------------------------------------------------------------------
void MainFrame::OnTOTTimer(wxTimerEvent&)
{
    if (!g_tx.load(std::memory_order_acquire))
        return;

    log_info("Time-Out Timer (TOT) expired — stopping transmit");
    m_voiceImageDrainMs = 0;
    RadioText::modem.clear();

    if (m_totWarningTimer.IsRunning())
        m_totWarningTimer.Stop();

    if (m_totWarningDialog_)
    {
        auto dlg = m_totWarningDialog_;
        m_totWarningDialog_ = nullptr;
        dlg->Destroy();
    }
    m_totCurrentDurationMs = 0;
    stopTotBeep_();

    if (vk_state == VK_TX)
    {
        VoiceKeyerProcessEvent(VK_SPACE_BAR);
    }
    else
    {
        m_btnTogPTT->SetValue(false);
        endingTx.store(true, std::memory_order_release);
        togglePTT();

        // If the spacebar PTT key is still physically held down (e.g. something
        // resting on the keyboard), holding it through the timeout must not be
        // able to immediately re-key the rig -- that would defeat the whole
        // point of the TOT. wxEVT_KEY_UP/DOWN aren't reliable for detecting
        // "still held" here: on some platforms, a held key generates real
        // key-up/key-down event pairs at the OS repeat rate rather than a
        // single sustained key-down, so we poll the actual OS key state
        // instead and keep the spacebar disabled until it genuinely goes up.
        if (wxGetApp().appConfiguration.pttMomentaryMode &&
            PttKeyDown_)
        {
            log_info("TOT fired while PTT key still held -- blocking restart until key is released");
            m_pttKeyRequireRelease_ = true;
            m_pttKeyPollTimer.Start(30, wxTIMER_CONTINUOUS);
        }
    }
}

void MainFrame::OnPttKeyPollTimer(wxTimerEvent&)
{
    if (!PttKeyDown_)
    {
        log_info("PTT key released -- spacebar PTT re-armed");
        m_pttKeyRequireRelease_ = false;
        m_pttKeyPollTimer.Stop();
    }
}

void MainFrame::OnTOTWarningTimer(wxTimerEvent&)
{
    if (!g_tx.load(std::memory_order_acquire) || m_totCurrentDurationMs <= 0)
        return;

    auto now = std::chrono::high_resolution_clock::now();
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_totTxStartTime).count();
    int remaining = m_totCurrentDurationMs - (int)elapsed;

    if (remaining > 0 && remaining <= 15000)
    {
        // Beep once when the window pops up.
        bool firstBeep = (m_totLastBeepTime_ == decltype(m_totLastBeepTime_){});
        if (firstBeep) {
            playTotBeep_();
            m_totLastBeepTime_ = now;
        }

        if (!m_totWarningDialog_)
        {
            m_totWarningDialog_ = new TotWarningDialog(
                this, remaining,
                [this]() {
                    m_totWarningDialog_->Destroy();
                    m_totWarningDialog_ = nullptr;
                    
                    if (!g_tx.load(std::memory_order_acquire) || m_totCurrentDurationMs <= 0)
                        return;

                    m_totCurrentDurationMs = wxGetApp().appConfiguration.rigControlConfiguration.totTimerSecs * 1000;
                    m_totTxStartTime = std::chrono::high_resolution_clock::now();
                    m_totTimer.Start(m_totCurrentDurationMs, wxTIMER_ONE_SHOT);
                    m_totLastBeepTime_ = decltype(m_totLastBeepTime_){};
                    log_info("Time-Out Timer (TOT) extended — %d ms remaining", m_totCurrentDurationMs);
                }
            );
            m_totWarningDialog_->Show();
            m_totWarningDialog_->Iconize(false); // undo minimize if required
            m_totWarningDialog_->Raise(); // brings from background to foreground if required
        }
        else
        {
            m_totWarningDialog_->updateRemainingTime(remaining);
        }
    }
    else if (remaining > 15000 && m_totWarningDialog_)
    {
        auto dlg = m_totWarningDialog_;
        m_totWarningDialog_ = nullptr;
        dlg->Destroy();
        m_totLastBeepTime_ = decltype(m_totLastBeepTime_){};
    }
}

// Returns the notebook page index that should be restored once we're done showing
// "Frm Mic" (e.g. on RX, or after voice keyer recording finishes).
//
// GetSelection() isn't the right choice here since more than one tab group can be
// visible at the same time once tabs have been split (e.g. via a saved custom tab
// layout) - see https://forums.wxwidgets.org/viewtopic.php?t=14721. Instead, ask the
// specific tab group that "Frm Mic" lives in what's actually active there.
int MainFrame::captureCurrentMicGroupTab_()
{
    auto savedTab = m_auiNbookCtrl->GetSelection();

#if wxCHECK_VERSION(3,1,4)
    wxAuiTabCtrl* fromMicTabControl = nullptr;
    int fromMicTabIndex = 0;
    if (m_panelSpeechIn != nullptr &&
        m_auiNbookCtrl->FindTab(m_panelSpeechIn, &fromMicTabControl, &fromMicTabIndex))
    {
        int localActiveIdx = fromMicTabControl->GetActivePage();
        if (localActiveIdx >= 0 && localActiveIdx < (int)fromMicTabControl->GetPageCount())
        {
            wxWindow* activeWindow = fromMicTabControl->GetWindowFromIdx(localActiveIdx);
            savedTab = m_auiNbookCtrl->GetPageIndex(activeWindow);
        }
    }
#endif // wxCHECK_VERSION(3,1,4)

    return savedTab;
}

bool MainFrame::CanQueueRadioText()
{
    return m_RxRunning.load(std::memory_order_acquire) && freedvInterface.radioTextMode() &&
        !g_analog.load(std::memory_order_acquire) && !isReceiveOnly() &&
        !txChangeoverOccurring_ && !endingTx.load(std::memory_order_acquire) && !m_btnTogTune->GetValue() &&
        !g_voice_keyer_tx.load(std::memory_order_acquire);
}

#ifdef HORIZON_NBTV
bool MainFrame::CanSendVoiceImage()
{
    return !requestedCatFrequency_ && m_RxRunning.load(std::memory_order_acquire) && freedvInterface.voiceImageMode() &&
        !g_analog.load(std::memory_order_acquire) && m_btnTogPTT->IsEnabled() && !isReceiveOnly() &&
        !txChangeoverOccurring_ && !endingTx.load(std::memory_order_acquire) &&
        !g_voice_keyer_tx.load(std::memory_order_acquire) && !m_btnTogTune->GetValue();
}

bool MainFrame::BeginVoiceImageTransmit(int pictureMilliseconds)
{
    if (!CanSendVoiceImage()) return false;
    m_voiceImageDrainMs = pictureMilliseconds + 1500;
    if (g_tx.load(std::memory_order_acquire)) return true;

    freedvInterface.setVoiceImagePhotoOnly(true);
    m_btnTogPTT->Disable();
    togglePTT();
    if (!g_tx.load(std::memory_order_acquire))
    {
        freedvInterface.setVoiceImagePhotoOnly(false);
        m_btnTogPTT->Enable(!isReceiveOnly() &&
            !wxGetApp().appConfiguration.reportingConfiguration.freedvReporterForceReceiveOnly);
        m_voiceImageDrainMs = 0;
        return false;
    }
    // Allow for the input FIFO startup before the prepared image starts.
    // The normal end-of-over drain still finishes any remaining samples.
    if (m_nbtvStopRequested) return true;
    if (m_voiceImageTimer.StartOnce(pictureMilliseconds + 450)) return true;
    StopNbtvTransmission();
    return false;
}

bool MainFrame::IsNbtvTransmissionActive() const
{
    return freedvInterface.voiceImagePhotoOnly() ||
        (freedvInterface.voiceImageMode() && IsRadioTransmitting() && !m_btnTogTune->GetValue());
}

bool MainFrame::IsStoppingNbtvTransmission() const
{
    return m_nbtvStopRequested || (IsNbtvTransmissionActive() && endingTx.load(std::memory_order_acquire));
}

void MainFrame::StopNbtvTransmission()
{
    if (!IsNbtvTransmissionActive()) return;
    m_nbtvStopRequested = true;
    VoiceImage::cancelTransmission();
    m_voiceImageDrainMs = 0;
    m_voiceImageTimer.Stop();
    // The normal PTT path yields during changeover. If the user stops while
    // keying, finish that transition first, then use the standard RX path.
    if (txChangeoverOccurring_) return;
    if (vk_state == VK_TX)
        VoiceKeyerProcessEvent(VK_SPACE_BAR);
    else
        togglePTT();
}
#endif

void MainFrame::togglePTT(void) {
    if (!g_tx.load(std::memory_order_acquire) &&
        (modemTransition_ || requestedCatFrequency_ || isReceiveOnly() ||
         !m_RxRunning.load(std::memory_order_acquire) || rejectEscherTx_()))
    {
        m_btnTogPTT->SetValue(false);
        return;
    }
    // Guard against re-entrant calls during the TX drain (Yield() processes events).
    // This is necessary because we are not disabling the button during the changeover,
    // as doing so causes the text on the button to be unreadable.
    if (txChangeoverOccurring_) 
    {
        return;
    }
    txChangeoverOccurring_ = true;

    // If we're playing a RX file, we want to stop it before TX.
    if (g_playFileFromRadio.load(std::memory_order_acquire))
    {
        StopPlaybackFileFromRadio();
    }

    std::chrono::high_resolution_clock highResClock;

    // Record direction now; button value may be toggled by a stray click during
    // the drain loops below, which would corrupt newTx at the end if not checked.
    const bool wasInTx = g_tx.load(std::memory_order_acquire);

    // Change tabbed page in centre panel depending on PTT state

    if (wasInTx)
    {
#ifdef HORIZON_NBTV
        m_voiceImageTimer.Stop();
#endif
#if defined(WIN32)
        // If a different PTT control or the TOT ended Bluetooth-owned TX,
        // keeping the wireless button down must not restart TX.
        bluetoothPttGate_.forceStop();
        bluetoothPttStartedTx_ = false;
#endif
        // A timeout, serial PTT or another control can end a held transmission.
        if (holdingPtt_)
        {
            holdingPtt_ = false;
            if (m_btnHoldPTT->HasCapture())
                m_btnHoldPTT->ReleaseMouse();
            m_btnHoldPTT->SetBackgroundColour(HorizonPalette::Waiting);
        }
        // The label distinguishes the drain state. Keep black text readable
        // on amber even when a theme changes colours for inactive windows.
        m_btnTogPTT->SetBackgroundColour(HorizonPalette::PttAmber);
#if !defined(__APPLE__)
        // macOS limitations prevent the foreground color of toggle buttons from being 
        // reliably set, so don't mess with it in the first place.
        m_btnTogPTT->SetForegroundColour(*wxBLACK);
#endif // !defined(__APPLE__)
        m_btnTogPTT->SetLabel(_("TX Ending"));
        m_btnTogPTT->Refresh();

        // Stop Time-Out Timer on TX->RX transition (user stopped, VK finished, or TOT fired).
        if (m_totTimer.IsRunning())
            m_totTimer.Stop();
        if (m_totWarningTimer.IsRunning())
            m_totWarningTimer.Stop();
        if (m_totWarningDialog_)
        {
            auto dlg = m_totWarningDialog_;
            m_totWarningDialog_ = nullptr;
            dlg->Destroy();
        }
        m_totCurrentDurationMs = 0;
        stopTotBeep_();

        // If PTT input is enabled, suspend further changes until after EOO is sent.
        if (wxGetApp().m_pttInSerialPort)
        {
            wxGetApp().m_pttInSerialPort->suspendChanges(true);
        }
        
        // Sleep for long enough that we get the remaining [blocksize] ms of audio.
        int msSleep = (1000 * freedvInterface.getTxNumSpeechSamples()) / freedvInterface.getTxSpeechSampleRate();
        log_debug("Sleeping for %d ms prior to ending TX", msSleep);

        auto before = highResClock.now();

        while(true)
        {
            auto diff = highResClock.now() - before;
            if (diff >= std::chrono::milliseconds(msSleep))
            {
                break;
            }

            wxThread::Sleep(1);
            wxGetApp().Yield(true);
        }
        
        // Trigger end of TX processing. This causes us to wait for the remaining samples
        // to flow through the system before toggling PTT.  Note that there is a 1000ms 
        // timeout as backup.
        log_info("Waiting for EOO to be queued");
        endingTx.store(true, std::memory_order_release);
            
        const int textDrainMs = freedvInterface.radioTextMode() && RadioText::modem.pending()
            ? RadioText::MaxDrainMilliseconds : 0;
        // These modems can append a station ID across multiple audio blocks.
        const int modemDrainMs = freedvInterface.neuralMode() ? 4000 : 2000;
        auto beginTime = std::chrono::high_resolution_clock::now();
        while(true)
        {
            if (g_eoo_enqueued.load(std::memory_order_acquire))
            {
                log_info("Detected that EOO has been enqueued");
                break;
            }
 
            wxThread::Sleep(1);
            wxGetApp().Yield(true);

            auto endTime = std::chrono::high_resolution_clock::now();
            if ((endTime - beginTime) >= std::chrono::milliseconds(std::max({modemDrainMs, m_voiceImageDrainMs, textDrainMs})))
            {
                log_warn("Timed out waiting for EOO to be enqueued");
                break;
            }
        }

        int sample = g_outfifo1_empty.load(std::memory_order_relaxed);
        before = highResClock.now();
        while(true)
        {
            auto diff = highResClock.now() - before;
            auto tmp = g_outfifo1_empty.load(std::memory_order_relaxed);
            if (diff >= std::chrono::milliseconds(1000) || (tmp != sample))
            {
                log_info("All TX finished (diff = %d ms, fifo_empty = %d, sample = %d), going out of PTT", (int)std::chrono::duration_cast<std::chrono::milliseconds>(diff).count(), tmp, sample);
                break;
            }

            wxThread::Sleep(1);

            // Yield() used to avoid lack of UI responsiveness during delay.
            wxGetApp().Yield(true);
        }
        
        // Wait for a minimum amount of time before stopping TX to ensure that
        // remaining audio gets piped to the radio from the operating system.
        int latency = (int)GetPlausibleLatencyUs_(txOutSoundDevice, "TX output");

        log_info(
            "Pausing for a minimum of %d us before TX->RX to allow remaining audio to go out", 
            latency);
        before = highResClock.now();
        while(true)
        {
            auto diff = highResClock.now() - before;
            if (diff >= std::chrono::microseconds(latency))
            {
                break;
            }

            wxThread::Sleep(1);

            // Yield() used to avoid lack of UI responsiveness during delay.
            wxGetApp().Yield(true);
        }
                
        // Wait an additional configured timeframe before actually clearing PTT (below)
        if (wxGetApp().appConfiguration.txRxDelayMilliseconds > 0)
        {
            // Delay outbound TX audio if going into TX.
            // Yield() used to avoid lack of UI responsiveness during delay.
            before = highResClock.now();
            while(true)
            {
                auto diff = highResClock.now() - before;
                if (diff >= std::chrono::milliseconds(wxGetApp().appConfiguration.txRxDelayMilliseconds.get()))
                {
                    break;
                }

                wxThread::Sleep(1);
                wxGetApp().Yield(true);
            }
        }
        // The radio keeps transmitting until it has processed the PTT-off
        // request below, so keep RX muted until it confirms (see
        // onRigPttChange_()). If it never does, give up after a timeout.
        if (wxGetApp().rigPttController != nullptr && wxGetApp().rigPttController->isConnected())
        {
            g_rxInputLatencyUs.store(GetPlausibleLatencyUs_(rxInSoundDevice, "RX input"), std::memory_order_release);
            g_rxMutedUntilNs.store(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    (std::chrono::steady_clock::now() + RX_MUTE_MAX_WAIT_FOR_RADIO).time_since_epoch()).count(),
                std::memory_order_release);
        }
        
        g_tx.store(false, std::memory_order_release);
        RadioText::modem.endOver();
        m_voiceImageDrainMs = 0;
#ifdef HORIZON_NBTV
        m_nbtvStopRequested = false;
        if (freedvInterface.voiceImagePhotoOnly())
            m_btnTogPTT->Enable(!isReceiveOnly() &&
                !wxGetApp().appConfiguration.reportingConfiguration.freedvReporterForceReceiveOnly);
#endif
        freedvInterface.setVoiceImagePhotoOnly(false);
        endingTx.store(false, std::memory_order_release);
        
        if (wxGetApp().m_pttInSerialPort)
        {
            wxGetApp().m_pttInSerialPort->suspendChanges(false);
        }
        
        // tx-> rx transition, swap to the page we were on for last rx
        m_auiNbookCtrl->ChangeSelection(wxGetApp().appConfiguration.currentNotebookTab);
        for (size_t index = 0; index < m_auiNbookCtrl->GetPageCount(); index++)
        {
            auto page = m_auiNbookCtrl->GetPage(index);
            page->Refresh();
        }

        // enable sync text

        m_textSync->Enable();
        m_textCurrentDecodeMode->Enable();
        
        // Re-enable buttons.
        m_togBtnOnOff->Enable(true);
        m_togBtnAnalog->Enable(true);
    }
    else
    {
        // Highlight the active PTT control as the transmitter starts.
        m_btnTogPTT->SetBackgroundColour(holdingPtt_ ? HorizonPalette::Waiting : HorizonPalette::LiveTx);
#if !defined(__APPLE__)
        // macOS limitations prevent the foreground color of toggle buttons from being 
        // reliably set, so don't mess with it in the first place.
        m_btnTogPTT->SetForegroundColour(*wxBLACK);
#endif // !defined(__APPLE__)
        wxGetApp().Yield(true);

        // If PTT input is enabled, suspend further changes until we actually start TX.
        if (wxGetApp().m_pttInSerialPort)
        {
            wxGetApp().m_pttInSerialPort->suspendChanges(true);
        }
        
        // rx-> tx transition, swap to Mic In page to monitor speech

        // Save currently visible plot so we can go back to it on RX.
        wxGetApp().appConfiguration.currentNotebookTab = captureCurrentMicGroupTab_();

        // Note: GetPageIndex sometimes returns the incorrect results, so iterating and finding
        // the current page ourselves is a better bet.
        size_t index = 0;
        for (; index < m_auiNbookCtrl->GetPageCount(); index++)
        {
            auto page = m_auiNbookCtrl->GetPage(index);
            if (page != nullptr && page == (wxWindow *)m_panelSpeechIn)
            {
                m_auiNbookCtrl->ChangeSelection(index);
                page->Refresh();
                break;
            }
        }

        // disable sync text


        // Disable On/Off button.
        m_togBtnOnOff->Enable(false);
    }

    // Use wasInTx to determine direction: don't let a stray click during the drain
    // flip newTx and leave the radio keyed with the pipeline in the wrong state.
    auto newTx = !wasInTx;
    if (wxGetApp().rigPttController != nullptr && wxGetApp().rigPttController->isConnected())
    {
        wxGetApp().rigPttController->ptt(newTx);
    }

    // reset level gauge

    m_maxLevel = 0;
    m_maxLevelDbTx = -LEVEL_GAUGE_MIN_DB;
    m_gaugeLevel->Reset();
    m_gaugeLevel->SetZoneColours(newTx);
    
    // Report TX change to registered reporters
    for (auto& obj : wxGetApp().m_reporters)
    {
        obj->transmit(freedvInterface.getCurrentTxModeStr(), newTx);
    }
    
    // If we're recording, switch to/from modulator and radio.
    if (g_sfRecFile.load(std::memory_order_acquire) != nullptr)
    {
        if (!newTx)
        {
            g_recFileFromModulator = false;
            g_recFileFromRadio.store(true, std::memory_order_release);
        }
        else
        {
            g_recFileFromRadio.store(false, std::memory_order_release);
            g_recFileFromModulator = true;
        }
    }

    if (newTx)
    {
        endingTx.store(false, std::memory_order_release);
            
        if (wxGetApp().appConfiguration.txRxDelayMilliseconds > 0)
        {
            // Delay outbound TX audio if going into TX.
            // Note: Yield() used here to avoid lack of UI responsiveness during delay.
            auto before = highResClock.now();
            while(true)
            {
                auto diff = highResClock.now() - before;
                if (diff >= std::chrono::milliseconds(wxGetApp().appConfiguration.txRxDelayMilliseconds.get()))
                {
                    break;
                }

                wxThread::Sleep(1);
                wxGetApp().Yield(true);
            }
        }

        // g_tx governs when audio actually goes out during TX, so don't set to true until
        // after the delay occurs.
        g_tx.store(true, std::memory_order_release);

        // Start Time-Out Timer if enabled.
        if (wxGetApp().appConfiguration.rigControlConfiguration.totTimerEnabled &&
            wxGetApp().appConfiguration.rigControlConfiguration.totTimerSecs > 0)
        {
            int totMs = wxGetApp().appConfiguration.rigControlConfiguration.totTimerSecs * 1000;
            log_info("Starting Time-Out Timer (%d seconds)", wxGetApp().appConfiguration.rigControlConfiguration.totTimerSecs.get());
            m_totTimer.Start(totMs, wxTIMER_ONE_SHOT);

            m_totTxStartTime = std::chrono::high_resolution_clock::now();
            m_totCurrentDurationMs = totMs;
            m_totWarningTimer.Start(500, wxTIMER_CONTINUOUS);
        }

        if (wxGetApp().m_pttInSerialPort)
        {
            wxGetApp().m_pttInSerialPort->suspendChanges(false);
        }
    }
    
    // wxWidgets should already be doing the below logic,
    // but for some reason this intermittently doesn't happen
    // on Windows. Just to be sure, we force the correct state
    // here (similar to what's already done for ending TX while
    // using the voice keyer).
    m_btnTogPTT->SetValue(newTx);
    m_btnTogPTT->SetLabel(newTx && !holdingPtt_ ? _("TX ON") : _("PTT Lock"));
    m_btnHoldPTT->SetLabel(newTx && holdingPtt_ ? _("TX HOLD") : _("PTT Hold"));
    m_btnTogPTT->SetBackgroundColour(newTx && !holdingPtt_ ? HorizonPalette::PttAmber : HorizonPalette::Waiting);
    m_btnHoldPTT->SetBackgroundColour(newTx && holdingPtt_ ? HorizonPalette::PttAmber : HorizonPalette::Waiting);
    m_btnTogPTT->Refresh();
    m_btnHoldPTT->Refresh();
#if !defined(__APPLE__)
    // macOS limitations prevent the foreground color of toggle buttons from being 
    // reliably set, so don't mess with it in the first place.
    m_btnTogPTT->SetForegroundColour(*wxBLACK);
#endif // !defined(__APPLE__)
    
    if (!newTx && freedvInterface.escherMode()) freedvInterface.requestNeuralRxReset();
    updateHamDvReporting_();

    // The Report Frequency drop-down should not be modifiable during TX.
    // Additionally, tuning during normal TX is verboten.
    m_cboReportFrequency->Enable(!newTx);
    m_btnTogTune->Enable(!newTx);

    CallAfter([this]() {
        txChangeoverOccurring_ = false;
#ifdef HORIZON_NBTV
        if (m_nbtvStopRequested && IsRadioTransmitting())
            StopNbtvTransmission();
#endif
    });

    if (newTx && m_momentaryKeyReleasedDuringChangeover_)
    {
        // The momentary PTT key was released while this start was still in
        // progress (see the wxEVT_KEY_UP handler in FilterEvent). Queued
        // after the CallAfter() above so it runs once txChangeoverOccurring_
        // has cleared, rather than no-opping against it.
        m_momentaryKeyReleasedDuringChangeover_ = false;
        log_info("Momentary PTT key was released while TX was starting -- stopping now");
        CallAfter([this]() {
            m_btnTogPTT->SetValue(false);
            m_btnTogPTT->SetBackgroundColour(HorizonPalette::Waiting);
            togglePTT();
        });
    }
}

void MainFrame::OnTogBtnTune(wxCommandEvent&)
{
    // Ensure background is correct for button.
    bool newTx = m_btnTogTune->GetValue();
    if (newTx && (modemTransition_ || requestedCatFrequency_ || rejectEscherTx_()))
    {
        m_btnTogTune->SetValue(false);
        return;
    }
    m_btnTogTune->SetLabel(newTx ? _("Tune TX ON") : _("Tune"));
    m_btnTogTune->SetBackgroundColour(newTx ? *wxRED : wxNullColour);

    // Update PTT state
    if (wxGetApp().rigPttController != nullptr && wxGetApp().rigPttController->isConnected()) 
    {
        wxGetApp().rigPttController->ptt(newTx);
    }

    // Disable actual TX controls if needed
    m_btnTogPTT->Enable(!newTx);
    m_cboReportFrequency->Enable(!newTx);

    // Enable tuning carrier
    g_rxUserdata->tuneSineWaveSampleNumber.store(0, std::memory_order_release);
    g_rxUserdata->isTuning.store(newTx, std::memory_order_release);

    m_txLevelBox->SetLabel(newTx ? _("Tune &Attenuation") : _("TX &Attenuation"));
    syncTxDriveControls_();

    // Make sure focus on Tune button is actually cleared once tune state is switched.
    // Seems to be a common problem on some Linux systems for some reason.
    m_auiNbookCtrl->SetFocus();
}

//-------------------------------------------------------------------------
// OnTogBtnAnalogClick()
//-------------------------------------------------------------------------
void MainFrame::OnTogBtnAnalogClick (wxCommandEvent& event)
{
    if (g_analog.load(std::memory_order_relaxed) == 0) {
        g_analog.store(1, std::memory_order_relaxed);
        m_panelSpectrum->setFreqScale(MODEM_STATS_NSPEC*((float)MAX_F_HZ/(FS/2)));
        m_panelWaterfall->setFs(FS);
        
        m_togBtnAnalog->SetLabel(_("Switch to Di&gital"));
    }
    else {
        g_analog.store(0, std::memory_order_relaxed);
        m_panelSpectrum->setFreqScale(MODEM_STATS_NSPEC*((float)MAX_F_HZ/(FS/2)));
        m_panelWaterfall->setFs(FS);
        
        m_togBtnAnalog->SetLabel(_("Switch to A&nalog"));
    }

    SetModemControlColors(m_RxRunning.load(std::memory_order_acquire),
        g_analog.load(std::memory_order_relaxed) != 0);

    // Report analog change to registered reporters
    for (auto& obj : wxGetApp().m_reporters)
    {
        obj->inAnalogMode(g_analog.load(std::memory_order_relaxed));
    }
    
    g_State.store(0, std::memory_order_release);
    g_prev_State.store(0, std::memory_order_release);;
    if (freedvInterface.isRunning())
        freedvInterface.getCurrentRxModemStats()->snr_est = 0;

    event.Skip();
}

void MainFrame::OnCallSignReset(wxCommandEvent&)
{
    m_pcallsign = m_callsign;
    memset(m_callsign, 0, MAX_CALLSIGN);
    wxString s;
    s.Printf("%s", m_callsign);
    m_txtCtrlCallSign->SetValue(s);
    
    m_lastReportedCallsignListView->DeleteAllItems();
    m_cboLastReportedCallsigns->SetText(wxT(""));
}

void MainFrame::OnLogQSO(wxCommandEvent&)
{
    wxString dxCall;
    wxString dxGrid;
    wxString dxFreq;
    wxString logTime;
    wxString snrString;
    wxDateTime logTimeObj = wxDateTime::Now();
    double dxFreqDouble = 0;
    uint64_t dxFreqHz = 0;
    double snr = ILogger::UNKNOWN_SNR;
    
    auto selected = m_lastReportedCallsignListView->GetFirstSelected();
    if (wxGetApp().lastSelectedLoggingRow == MainApp::MAIN_WINDOW && selected != -1)
    {        
        // Get callsign and RX frequency
        dxCall = m_lastReportedCallsignListView->GetItemText(selected, 0);
        dxFreq = m_lastReportedCallsignListView->GetItemText(selected, 1);
        logTime = m_lastReportedCallsignListView->GetItemText(selected, 2);
        snrString = m_lastReportedCallsignListView->GetItemText(selected, 3);
        
        wxNumberFormatter::FromString(dxFreq, &dxFreqDouble);
        wxNumberFormatter::FromString(snrString, &snr);
        
        wxString::const_iterator end;
        logTimeObj.ParseDateTime(logTime, &end);

        if (wxGetApp().appConfiguration.reportingConfiguration.useUTCForReporting)
        {
            // String was stored in UTC; ParseDateTime assumes local — reinterpret as UTC.
            logTimeObj.MakeFromTimezone(wxDateTime::UTC);
        }
        
        if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
        {
            dxFreqDouble *= 1000;
        }
        else
        {
            dxFreqDouble *= 1000000;
        }
        
        // If connected to FreeDV Reporter, get DX grid
        if (m_reporterDialog != nullptr && dxFreq != "")
        {
            dxGrid = m_reporterDialog->getGridSquareForCallsign(dxCall);
        }
        
        dxFreqHz = (uint64_t)dxFreqDouble;
        
        log_info("Logging %s/%s at %" PRIu64 " Hz from main window drop-down list", (const char*)dxCall.ToUTF8(), (const char*)dxGrid.ToUTF8(), dxFreqHz);
    }
    else if (
        m_reporterDialog != nullptr && 
        wxGetApp().lastSelectedLoggingRow == MainApp::FREEDV_REPORTER &&
        m_reporterDialog->getSelectedCallsignInfo(dxCall, dxGrid, dxFreqHz))
    {
        if (lastAirContact_.callsign.CmpNoCase(dxCall) == 0 && lastAirContact_.frequency > 0 &&
            std::llabs(static_cast<int64_t>(lastAirContact_.frequency) - static_cast<int64_t>(dxFreqHz)) < 50)
            snr = lastAirContact_.snr.value_or(ILogger::UNKNOWN_SNR);
        log_info("Logging %s/%s at %" PRIu64 " Hz from FreeDV Reporter", (const char*)dxCall.ToUTF8(), (const char*)dxGrid.ToUTF8(), dxFreqHz);
    }
    else if (!lastAirContact_.callsign.empty() &&
             lastAirContact_.frequency == wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get())
    {
        dxCall = lastAirContact_.callsign;
        dxFreqHz = lastAirContact_.frequency;
        snr = lastAirContact_.snr.value_or(ILogger::UNKNOWN_SNR);
        if (m_reporterDialog)
            dxGrid = m_reporterDialog->getGridSquareForCallsign(dxCall);
    }
    else
    {
        dxFreq = m_cboReportFrequency->GetValue();
        wxNumberFormatter::FromString(dxFreq, &dxFreqDouble);
        
        if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
        {
            dxFreqDouble *= 1000;
        }
        else
        {
            dxFreqDouble *= 1000000;
        }
        
        dxFreqHz = (uint64_t)dxFreqDouble;
        
        log_info("No rows selected, defaulting logging to %" PRIu64 " Hz", dxFreqHz);
    }

    // Show log contact dialog 
    auto logDialog = new LogEntryDialog(this);
    const auto ownCall = wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign.get();
    const int remoteSnr = m_reporterDialog
        ? m_reporterDialog->ReportReceivedFrom(dxCall, ownCall, dxFreqHz) : ILogger::UNKNOWN_SNR;
    logDialog->ShowDialog(dxCall, dxGrid, logTimeObj, dxFreqHz, static_cast<int>(snr), remoteSnr);
    logDialog->Destroy();
}

// Deselects item on right-click
void MainFrame::OnRightClickCallsignList(wxMouseEvent&)
{
    auto index = m_lastReportedCallsignListView->GetFirstSelected();
    while (index != -1)
    {
        wxGetApp().lastSelectedLoggingRow = MainApp::UNSELECTED;
        m_lastReportedCallsignListView->Select(index, false);
        index = m_lastReportedCallsignListView->GetFirstSelected();
    }
    // Deselect only -- leave the displayed callsign text alone, consistent
    // with how the FreeDV Reporter list's right-click-to-deselect behaves.
    // See OnCloseCallsignList() for why this is deferred and followed by a
    // forced repaint.
    CallAfter([this]() {
        m_BtnCallSignReset->SetFocus();
        m_cboLastReportedCallsigns->Refresh();
        m_cboLastReportedCallsigns->Update();
    });
}

void MainFrame::OnOpenCallsignList( wxCommandEvent& event )
{
    wxGetApp().lastSelectedLoggingRow = MainApp::MAIN_WINDOW;
    event.Skip();
}

void MainFrame::OnCloseCallsignList( wxCommandEvent& event )
{
    auto index = m_lastReportedCallsignListView->GetFirstSelected();
    if (index == -1)
    {
        // Make sure we're not selected if no callsigns selected.
        wxGetApp().lastSelectedLoggingRow = MainApp::UNSELECTED;

        // Deferred via CallAfter so it runs once the popup's own dismissal
        // processing has fully finished.
        CallAfter([this]() {
            m_BtnCallSignReset->SetFocus();

            // The popup window overlaps the combo's own value area while
            // open; on dismiss GTK doesn't always damage/repaint that
            // region, so the combo can be left showing its stale
            // "focused/selected" look from before the popup covered it.
            // Force a fresh, synchronous repaint.
            m_cboLastReportedCallsigns->Refresh();
            m_cboLastReportedCallsigns->Update();
        });
    }
    event.Skip();
}

void MainFrame::resetStats_()
{
    if (m_RxRunning.load(std::memory_order_acquire))  {
        g_resyncs.store(0, std::memory_order_relaxed);
        int i;
        for(i=0; i<2*g_Nc; i++) {
            g_error_hist[i] = 0;
            g_error_histn[i] = 0;
        }
    }
}

void MainFrame::OnBerReset(wxCommandEvent&)
{
    resetStats_();
}

void MainFrame::ManageAudioProfiles()
{
    if (m_RxRunning.load(std::memory_order_acquire))
    {
        wxMessageBox(_("Stop the modem before changing an audio profile."), _("Audio profiles"), wxOK, this);
        return;
    }
    const wxString actions[] = {_("Load profile"), _("Save current profile"), _("Save audio and radio profile")};
    wxSingleChoiceDialog choose(this, _("Choose a profile action."), _("Station profiles"), 3, actions);
    if (choose.ShowModal() != wxID_OK) return;
    const bool save = choose.GetSelection() != 0;
    const bool includeRadio = choose.GetSelection() == 2;
    wxFileDialog file(this, actions[choose.GetSelection()], wxEmptyString, wxEmptyString,
        _("Horizon audio profile (*.ini)|*.ini"),
        save ? wxFD_SAVE | wxFD_OVERWRITE_PROMPT : wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (file.ShowModal() != wxID_OK) return;
    wxFileConfig profile("Horizon audio profile", "", file.GetPath(), "", wxCONFIG_USE_LOCAL_FILE);
    auto& config = wxGetApp().appConfiguration;
    if (save)
    {
        profile.Write("/Profile/Version", includeRadio ? 2L : 1L);
        config.audioConfiguration.save(&profile);
        config.filterConfiguration.save(&profile);
        if (includeRadio) config.rigControlConfiguration.save(&profile);
        profile.Write("/Profile/MicGain", long(config.micInputGainDb.get()));
        profile.Write("/Profile/TxAttenuation", long(g_txLevel));
        if (!profile.Flush())
            wxMessageBox(_("The audio profile could not be saved."), _("Audio profiles"), wxOK | wxICON_ERROR, this);
        return;
    }
    const auto version = profile.ReadLong("/Profile/Version", 0L);
    if (version != 1 && version != 2)
    {
        wxMessageBox(_("This file is not a Horizon audio profile."), _("Audio profiles"), wxOK | wxICON_ERROR, this);
        return;
    }
    config.audioConfiguration.load(&profile);
    config.filterConfiguration.load(&profile);
    if (version == 2)
    {
        config.rigControlConfiguration.load(&profile);
        connectCatReadout_(true);
    }
    m_togBtnOnOff->SetToolTip(_("Station profile: ") + wxFileName(file.GetPath()).GetName());
    setMicInputGain_(std::clamp(static_cast<int>(profile.ReadLong("/Profile/MicGain", 0)), -20, 20));
    config.transmitLevel = std::clamp(static_cast<int>(profile.ReadLong("/Profile/TxAttenuation", TX_ATTENUATION_DEFAULT)),
        TX_ATTENUATION_MIN, TX_ATTENUATION_MAX);
    g_txLevel = config.transmitLevel;
    txLoadedLevel_ = g_txLevel;
    applyTxLevel();
    m_newMicInFilter.store(true, std::memory_order_release);
    m_newSpkOutFilter.store(true, std::memory_order_release);
    config.save(pConfig);
    auto& audio = config.audioConfiguration;
    auto valid = [](auto& device) { return !device.deviceName.get().empty() && device.deviceName.get() != "none"; };
    const int cards = valid(audio.soundCard1In) && valid(audio.soundCard1Out)
        ? (valid(audio.soundCard2In) && valid(audio.soundCard2Out) ? 2 : 1) : 0;
    g_nSoundCards.store(cards, std::memory_order_release);
}

void MainFrame::CopyRadioDiagnostic()
{
    auto& app = wxGetApp();
    auto& audio = app.appConfiguration.audioConfiguration;
    const auto cfg = [](auto& device) {
        return device.deviceName.get() + wxString::Format(" (%d Hz)", device.sampleRate.get());
    };
    const wxString summary = GetBaseWindowTitle() + "\n" + m_bannerFrequency->GetLabel() + "  " +
        wxString::FromAscii(SelectedModemMode()) + "\n" +
        _("CAT") + "  " + m_bannerRadio->GetLabel() + "\n" +
        _("RX input") + "  " + cfg(audio.soundCard1In) + "\n" +
        _("Output 1") + "  " + cfg(audio.soundCard1Out) + "\n" +
        _("TX microphone") + "  " + cfg(audio.soundCard2In) + "\n" +
        _("Output 2") + "  " + cfg(audio.soundCard2Out) + "\n" +
        _("SNR") + "  " + m_textSNR->GetLabel() + "\n" +
        _("Last CAT error") + "  " + (lastCatError_.empty() ? _("None in this session") : lastCatError_);
    if (wxTheClipboard->Open())
    {
        wxTheClipboard->SetData(new wxTextDataObject(summary));
        wxTheClipboard->Close();
        SetStatusText(_("Radio diagnostic copied."));
    }
}

void MainFrame::ShowCatReadback()
{
    auto& app = wxGetApp();
    const auto rig = app.rigFrequencyController;
    auto& config = app.appConfiguration.rigControlConfiguration;
    const auto backend = !horizonLogCatEndpoint_.empty() ? wxString("Horizon LOG / rigctld") :
        config.useOmniRig.get() ? wxString("OmniRig") : wxString("Hamlib");
    const bool connected = rig && rig->isConnected();
    wxString info = connected ? _("CAT connected") : _("CAT currently disconnected");
    if (rig) info += "\n" + backend;
    if (!horizonLogRigModel_.empty()) info += "\n" + horizonLogRigModel_;
    if (connected && actualCatFrequency_)
        info += "\n" + wxString::Format(_("%llu Hz"), actualCatFrequency_) + "  " + m_txtModeStatus->GetLabel();
    if (requestedCatFrequency_) info += "\n" + _("CAT tune unconfirmed");
    if (!lastCatError_.empty()) info += "\n" + lastCatError_;
    wxMessageBox(info, _("CAT readback"), wxOK | wxICON_INFORMATION, this);
}

void MainFrame::ShowStationsHeard()
{
    const auto path = wxGetApp().appConfiguration.reportingConfiguration.csvLogFilePath.get();
    std::ifstream file{std::filesystem::path(path.ToStdWstring())};
    std::string header;
    if (!std::getline(file, header))
    {
        wxMessageBox(_("No stations have been recorded in the RX log."), _("Stations heard"), wxOK, this);
        return;
    }
    std::deque<wxString> records;
    for (std::string line; std::getline(file, line);)
    {
        if (line.empty()) continue;
        if (records.size() == 2000) records.pop_front();
        records.push_back(wxString::FromUTF8(line));
    }

    wxDialog dialog(this, wxID_ANY, _("Stations heard"), wxDefaultPosition,
        FromDIP(wxSize(720, 440)), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* filter = new wxTextCtrl(&dialog, wxID_ANY);
    filter->SetHint(_("Search callsign, mode, frequency in Hz, date or SNR"));
    auto* content = new wxTextCtrl(&dialog, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
        wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP);
    auto* save = new wxButton(&dialog, wxID_ANY, _("Export filtered CSV..."));
    auto refresh = [&] {
        const auto query = filter->GetValue().Trim(true).Trim(false).Upper();
        wxString rows = wxString::FromUTF8(header) + "\n";
        for (auto row = records.rbegin(); row != records.rend(); ++row)
            if (query.empty() || row->Upper().Contains(query)) rows += *row + "\n";
        content->ChangeValue(rows);
    };
    filter->Bind(wxEVT_TEXT, [&](wxCommandEvent&) { refresh(); });
    save->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) {
        wxFileDialog output(&dialog, _("Export filtered CSV..."), wxEmptyString, "Horizon-Stations-Heard.csv",
            _("CSV files (*.csv)|*.csv"), wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (output.ShowModal() != wxID_OK) return;
        const auto text = content->GetValue().utf8_string();
        wxTempFile csv(output.GetPath());
        if (!csv.IsOpened() || !csv.Write(text.data(), text.size()) || !csv.Commit())
            wxMessageBox(_("The CSV file could not be saved."), _("Stations heard"), wxOK | wxICON_ERROR, &dialog);
    });
    layout->Add(filter, 0, wxEXPAND | wxALL, FromDIP(8));
    layout->Add(content, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(8));
    layout->Add(save, 0, wxALL, FromDIP(8));
    layout->Add(dialog.CreateStdDialogButtonSizer(wxOK), 0, wxEXPAND | wxALL, FromDIP(8));
    dialog.SetSizer(layout);
    refresh();
    dialog.CentreOnParent();
    dialog.ShowModal();
}

bool MainFrame::canTuneCat_() const
{
    auto& app = wxGetApp();
    auto& config = app.appConfiguration.rigControlConfiguration;
    return app.rigFrequencyController && app.rigFrequencyController->isConnected() &&
        (config.hamlibEnableFreqModeChanges || config.hamlibEnableFreqChangesOnly) &&
        !modemTransition_ && !g_tx.load(std::memory_order_acquire) &&
        !txChangeoverOccurring_ && !m_btnTogTune->GetValue();
}

bool MainFrame::TuneReporterFrequency(uint64_t frequency, IRigFrequencyController::Mode mode)
{
    if (!frequency || !canTuneCat_()) return false;

    const bool khz = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz;
    m_cboReportFrequency->ChangeValue(wxNumberFormatter::ToString(
        frequency / (khz ? 1000.0 : 1000000.0), khz ? 3 : 6, wxNumberFormatter::Style_None));
    frequencyEntryEdited_ = false;
    applyDialFrequency_(frequency, mode);
    return true;
}

bool MainFrame::TuneReporterStation(uint64_t frequency, const char* modem)
{
    if (!frequency || !canTuneCat_() || !CanChangeModemMode())
    {
        SetStatusText(_("Reporter tuning requires connected CAT, frequency control and RX."));
        return false;
    }

    const auto* target = modem ? modem : SelectedModemMode();
    if (std::strcmp(target, NeuralModem::Escher) == 0 &&
        (frequency < EscherMinimumFrequencyHz ||
         (!wxGetApp().appConfiguration.rigControlConfiguration.hamlibEnableFreqModeChanges &&
          actualRadioMode_ != IRigFrequencyController::FM)))
    {
        SetStatusText(_("Escher requires CAT-confirmed FM at or above 25 MHz."));
        return false;
    }

    if (modem && g_analog.load(std::memory_order_acquire))
    {
        wxCommandEvent event;
        OnTogBtnAnalogClick(event);
    }
    if (modem && std::strcmp(modem, SelectedModemMode()) != 0)
    {
        if (IsModemRunning())
        {
            pendingReporterFrequency_ = frequency;
            SelectModemMode(modem);
            return true;
        }
        SelectModemMode(modem);
        if (std::strcmp(modem, SelectedModemMode()) != 0) return false;
    }
    return TuneReporterFrequency(frequency);
}

bool MainFrame::escherCatReady_() const
{
    const auto rig = wxGetApp().rigFrequencyController;
    return rig && rig->isConnected() && !requestedCatFrequency_ &&
        IsEscherRadioModeValid(actualCatFrequency_, actualRadioMode_) &&
        // Hamlib deliberately stops polling while keyed.
        (IsRadioTransmitting() || m_btnTogTune->GetValue() || txChangeoverOccurring_ ||
         std::chrono::steady_clock::now() - lastCatUpdate_ <= std::chrono::seconds(5));
}

void MainFrame::updateEscherRadioGuard_()
{
    const bool allowed = escherCatReady_();
    freedvInterface.setEscherRadioAllowed(allowed);
    if (allowed || std::strcmp(SelectedModemMode(), NeuralModem::Escher) != 0)
        return;

    if (IsRadioTransmitting() && !txChangeoverOccurring_)
    {
        if (auto ptt = wxGetApp().rigPttController; ptt && ptt->isConnected())
            ptt->ptt(false);
        togglePTT();
    }
    else if (m_btnTogTune->GetValue() && g_rxUserdata->isTuning.load(std::memory_order_acquire))
    {
        m_btnTogTune->SetValue(false);
        wxCommandEvent event;
        OnTogBtnTune(event);
    }
}

bool MainFrame::rejectEscherTx_()
{
    if (std::strcmp(SelectedModemMode(), NeuralModem::Escher) != 0)
        return false;
    // Recheck freshness before keying, including before the Tune flag becomes active.
    const bool allowed = escherCatReady_() &&
        std::chrono::steady_clock::now() - lastCatUpdate_ <= std::chrono::seconds(5);
    freedvInterface.setEscherRadioAllowed(allowed);
    if (!allowed)
        SetStatusText(_("Escher requires CAT-confirmed FM at or above 25 MHz."));
    return !allowed;
}

bool MainFrame::CanReturnFrequency() const
{
    auto rig = wxGetApp().rigFrequencyController;
    return previousFrequency_ && !modemTransition_ && !g_tx.load(std::memory_order_acquire) &&
        !txChangeoverOccurring_ && !m_btnTogTune->GetValue() && (!rig || canTuneCat_());
}

void MainFrame::ReturnFrequency()
{
    if (!CanReturnFrequency()) return;
    const auto mode = previousRadioMode_;
    auto& app = wxGetApp();
    if (TuneReporterFrequency(previousFrequency_, mode)) return;
    if (app.rigFrequencyController) return;
    const bool khz = app.appConfiguration.reportingConfiguration.reportingFrequencyAsKhz;
    m_cboReportFrequency->ChangeValue(wxNumberFormatter::ToString(
        previousFrequency_ / (khz ? 1000.0 : 1000000.0), khz ? 3 : 6, wxNumberFormatter::Style_None));
    applyDialFrequency_(previousFrequency_);
}

void MainFrame::OnChangeReportFrequencyVerify(wxCommandEvent& event)
{
    frequencyEntryEdited_ = true;
    if (!wxGetApp().rigFrequencyController)
        OnChangeReportFrequency(event);
}

void MainFrame::OnChangeReportFrequency(wxCommandEvent&)
{
    auto& app = wxGetApp();
    auto value = m_cboReportFrequency->GetValue().Trim(true).Trim(false).BeforeFirst(' ');
    value.Replace(",", ".");
    double frequency = 0;
    if (!value.empty() && (value.find_first_not_of("0123456789.") != wxString::npos ||
        !value.ToCDouble(&frequency) ||
        !std::isfinite(frequency) || frequency < 0 || frequency > 1e9))
        return;
    const bool khz = app.appConfiguration.reportingConfiguration.reportingFrequencyAsKhz;
    const auto hz = static_cast<uint64_t>(std::llround(frequency * (khz ? 1000.0 : 1000000.0)));
    if (app.rigFrequencyController && (!hz || !canTuneCat_()))
    {
        if (actualCatFrequency_)
            m_cboReportFrequency->ChangeValue(wxNumberFormatter::ToString(
                actualCatFrequency_ / (khz ? 1000.0 : 1000000.0), khz ? 3 : 6, wxNumberFormatter::Style_None));
        SetStatusText(_("CAT tuning requires RX and frequency control in Settings."));
        frequencyEntryEdited_ = false;
        return;
    }
    frequencyEntryEdited_ = false;
    applyDialFrequency_(hz);
}

void MainFrame::applyDialFrequency_(uint64_t frequency, IRigFrequencyController::Mode mode)
{
    auto& app = wxGetApp();
    auto& reporting = app.appConfiguration.reportingConfiguration;
    const auto old = actualCatFrequency_ ? actualCatFrequency_ : reporting.reportingFrequency.get();
    const auto reported = reporting.reportingFrequency.get();
    m_cboReportFrequency->SetForegroundColour(
        frequency ? wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT) : wxColour(*wxRED));

    if (frequency && canTuneCat_())
    {
        auto& config = app.appConfiguration.rigControlConfiguration;
        const bool inAnalog = g_analog.load(std::memory_order_relaxed);
        const bool upperSideband = UsesUpperSidebandOnEveryBand(SelectedModemMode());
        const bool escher = std::strcmp(SelectedModemMode(), NeuralModem::Escher) == 0;
        const auto requested = !config.hamlibEnableFreqModeChanges ? IRigFrequencyController::UNKNOWN :
            mode != IRigFrequencyController::UNKNOWN && (inAnalog || (!upperSideband && !escher)) ? mode :
            GetModeForFrequency(frequency, config.hamlibUseAnalogModes, inAnalog, upperSideband, escher);
        const bool changeFrequency = frequency != actualCatFrequency_;
        const bool changeMode = requested != IRigFrequencyController::UNKNOWN && requested != actualRadioMode_;
        constexpr int dataPassbandHz = 3000;
        const bool dataMode = !inAnalog &&
            (requested == IRigFrequencyController::DIGU || requested == IRigFrequencyController::DIGL);
        const auto passband = app.rigFrequencyController->receivePassbandHz();
        const bool changePassband = dataMode && passband > 0 && passband != dataPassbandHz;
        if (changeFrequency || changeMode || changePassband || requestedCatFrequency_)
        {
            const bool supersedeFrequency = requestedCatFrequency_ && requestedCatFrequency_ != frequency;
            requestedCatFrequency_ = frequency;
            requestedCatMode_ = requested;
            catTuningDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(4);
            catTuningUnconfirmed_ = false;
            updateEscherRadioGuard_();
            // A new request supersedes any write that is still queued.
            if (changeFrequency || supersedeFrequency)
                app.rigFrequencyController->setFrequency(frequency);
            if (requested != IRigFrequencyController::UNKNOWN)
                app.rigFrequencyController->setMode(requested, dataMode ? dataPassbandHz : 0);
            app.rigFrequencyController->requestCurrentFrequencyMode();
        }
        if (!reporting.reportingEnabled || !reporting.manualFrequencyReporting)
            return; // Publish the radio readback, not the requested frequency.
    }

    if (old && old != frequency)
    {
        previousFrequency_ = old;
        previousRadioMode_ = actualRadioMode_;
    }
    reporting.reportingFrequency = frequency;
    if (frequency != reported)
    {
        for (auto& reporter : app.m_reporters)
            reporter->freqChange(frequency);
    }
    if (m_reporterDialog)
        m_reporterDialog->refreshQSYButtonState();
    const auto band = FreeDVReporterDialog::getFilterForFrequency_(frequency);
    if (band != BAND_OTHER && band != lastBand_)
    {
        autoSaveCurrentBandLevels_();
        lastBand_ = band;
        loadTxAttenForBand_(band);
        loadTuneAttenForBand_(band);
        applyTxLevel();
    }
}

void MainFrame::OnReportFrequencySetFocus(wxFocusEvent& event)
{
    TopFrame::OnReportFrequencySetFocus(event);
}

void MainFrame::OnReportFrequencyKillFocus(wxFocusEvent& event)
{
    // A CAT poll refreshes the display. Changing the combo's value here
    // can reset the highlighted item while its preset popup is closing.
    frequencyEntryEdited_ = false;
    TopFrame::OnReportFrequencyKillFocus(event);
}

void MainFrame::OnSystemColorChanged(wxSysColourChangedEvent& event)
{
    // Works around issues on wxWidgets with certain controls not changing colors
    // when the user switches between light and dark mode.
    if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency > 0)
    {
        m_cboReportFrequency->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
    }
    else
    {
        m_cboReportFrequency->SetForegroundColour(*wxRED);
    }
    TopFrame::OnSystemColorChanged(event);
}

void MainFrame::OnCenterRx(wxCommandEvent&)
{
    clickTune(FDMDV_FCENTRE);
}

// The frequency typed or shown in the box as the predefined list shows it
// (rounded to 100 Hz, as it's used), or empty if it isn't a frequency.
wxString MainFrame::reportFrequencyListString_(wxString const& text)
{
    double value = 0;
    if (!wxNumberFormatter::FromString(text, &value) || value <= 0)
    {
        return wxEmptyString;
    }

    bool asKhz = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz;
    uint64_t hz = round(value * (asKhz ? 1000.0 : 1000.0 * 1000.0));
    hz = (hz + 50) / 100 * 100;
    if (hz == 0)
    {
        return wxEmptyString;
    }
    return asKhz ? wxNumberFormatter::ToString(hz / 1000.0, 1, wxNumberFormatter::Style_None) :
        wxNumberFormatter::ToString(hz / 1000.0 / 1000.0, 4, wxNumberFormatter::Style_None);
}

// Adds a frequency (as reportFrequencyListString_() gives it) to the
// predefined list in its place in ascending order, and saves the list.
void MainFrame::addReportFrequencyToList_(wxString const& freq)
{
    double value = 0;
    wxNumberFormatter::FromString(freq, &value);

    auto list = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyList.get();
    if (std::find(list.begin(), list.end(), freq) != list.end())
    {
        return;
    }
    size_t index = ReportingConfiguration::SortedFrequencyIndex(list, value);
    list.insert(list.begin() + index, freq);
    wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyList = list;
    wxGetApp().appConfiguration.save(pConfig);

    m_reportFrequencyList->Insert(freq, index);
}

// Right-click on the frequency box: add what's in it to the predefined
// list. The entry's own menu is replaced, so its editing items are here too.
void MainFrame::OnReportFrequencyContextMenu(wxContextMenuEvent&)
{
    if (!m_cboReportFrequency->IsEnabled())
    {
        return;
    }

    wxString freq = reportFrequencyListString_(m_cboReportFrequency->GetValue());
    auto const& list = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyList.get();
    bool listed = std::find(list.begin(), list.end(), freq) != list.end();
    wxString units = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz ? _("kHz") : _("MHz");

    wxMenu menu;
    wxMenuItem* addItem = menu.Append(wxID_ANY,
        freq.IsEmpty() ? _("&Add frequency to list") : wxString::Format(_("&Add %s%s to list"), freq, units));
    addItem->Enable(!freq.IsEmpty() && !listed);
    menu.Bind(wxEVT_MENU, [this, freq](wxCommandEvent&) { addReportFrequencyToList_(freq); }, addItem->GetId());

    wxTextCtrl* text = m_cboReportFrequency->GetTextCtrl();
    menu.AppendSeparator();
    menu.Append(wxID_CUT, _("&Cut"))->Enable(text->CanCut());
    menu.Append(wxID_COPY, _("C&opy"))->Enable(text->CanCopy());
    menu.Append(wxID_PASTE, _("&Paste"))->Enable(text->CanPaste());
    menu.Bind(wxEVT_MENU, [text](wxCommandEvent&) { text->Cut(); }, wxID_CUT);
    menu.Bind(wxEVT_MENU, [text](wxCommandEvent&) { text->Copy(); }, wxID_COPY);
    menu.Bind(wxEVT_MENU, [text](wxCommandEvent&) { text->Paste(); }, wxID_PASTE);

    ShowPopupMenu(m_cboReportFrequency, &menu);
}

// Right-click on a frequency in the open list: delete it. The list closes
// for the menu, so open it again afterwards where it was, ready for the
// next one.
void MainFrame::OnReportFrequencyItemMenu(int item)
{
    if (item < 0 || (unsigned)item >= m_reportFrequencyList->GetCount())
    {
        return;
    }

    wxString units = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz ? _("kHz") : _("MHz");
#if wxCHECK_VERSION(3, 1, 0)
    int top = m_reportFrequencyList->GetTopItem();
#else
    // GetTopItem() needs wxWidgets 3.1+; without it the list reopens at the top.
    int top = wxNOT_FOUND;
#endif // wxCHECK_VERSION(3, 1, 0)

    wxMenu menu;
    wxMenuItem* deleteItem = menu.Append(wxID_ANY,
        wxString::Format(_("&Delete %s%s from list"), m_reportFrequencyList->GetString(item), units));
    menu.Bind(wxEVT_MENU, [this, item, top](wxCommandEvent&) {
        OnReportFrequencyItemDelete(item);
        CallAfter([this, top]() {
            if (m_reportFrequencyList->GetCount() == 0)
            {
                return;
            }
            m_cboReportFrequency->Popup();
            if (top != wxNOT_FOUND)
            {
                m_reportFrequencyList->SetFirstItem(std::min(top, (int)m_reportFrequencyList->GetCount() - 1));
            }
        });
    }, deleteItem->GetId());

    ShowPopupMenu(m_cboReportFrequency, &menu);
}

// Deletes a frequency from the predefined list (Del on it in the open list,
// or its right-click menu), and saves the list.
void MainFrame::OnReportFrequencyItemDelete(int item)
{
    if (item < 0 || (unsigned)item >= m_reportFrequencyList->GetCount())
    {
        return;
    }

    wxString freq = m_reportFrequencyList->GetString(item).BeforeFirst(' ');
    const bool radeV2 = std::strcmp(SelectedModemMode(), "RADEV2") == 0;
    const bool khz = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz;
    for (const auto& entry : HorizonPreferences::Frequencies)
    {
        double mhz = 0.0;
        const auto preset = entry.Frequency(radeV2);
        wxString::FromAscii(preset).ToCDouble(&mhz);
        if (freq != wxNumberFormatter::ToString(mhz * (khz ? 1000 : 1), khz ? 1 : 4, wxNumberFormatter::Style_None))
            continue;
        HorizonPreferences::SetFavorite(preset, false);
        if (radeV2 && entry.radeV2Frequency)
            return; // This built-in RADEV2 choice stays available in the list.
    }
    auto list = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyList.get();
    auto it = std::find(list.begin(), list.end(), freq);
    if (it != list.end())
    {
        list.erase(it);
        wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyList = list;
        wxGetApp().appConfiguration.save(pConfig);
    }

    m_reportFrequencyList->Delete(item);
}

void MainFrame::updateReportingFreqList_()
{
    uint64_t prevFreqInt = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency;

    double freq =  ((double)prevFreqInt)/1000.0;
    if (!wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
    {
        freq /= 1000.0;
    }

    wxString prevSelected;    
    if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
    {
        prevSelected = wxNumberFormatter::ToString(freq, 3, wxNumberFormatter::Style_None);
    }
    else
    {
        prevSelected = wxNumberFormatter::ToString(freq, 6, wxNumberFormatter::Style_None);
    }
    m_reportFrequencyList->Clear();

    const bool khz = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz;
    const bool radeV2 = std::strcmp(SelectedModemMode(), "RADEV2") == 0;
    wxArrayString presets;
    for (const auto& entry : HorizonPreferences::Frequencies)
    {
        const auto preset = entry.Frequency(radeV2);
        if (!(radeV2 && entry.radeV2Frequency) && !HorizonPreferences::Favorite(preset))
            continue;
        double mhz = 0.0;
        wxString::FromAscii(preset).ToCDouble(&mhz);
        const auto value = wxNumberFormatter::ToString(mhz * (khz ? 1000 : 1), khz ? 1 : 4, wxNumberFormatter::Style_None);
        presets.Add(value);
        m_reportFrequencyList->Append(value + "   " + wxString::FromAscii(entry.band) +
            "   " + wxString::FromAscii(entry.Sideband(UsesUpperSidebandOnEveryBand(SelectedModemMode()))));
    }
    for (const auto& item : wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyList.get())
        if (presets.Index(item) == wxNOT_FOUND)
            m_reportFrequencyList->Append(item);

    m_reportFrequencyList->SetStringValue(prevSelected);
    m_cboReportFrequency->ChangeValue(prevSelected);
    
    // Update associated label if the units have changed
    if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
    {
        m_freqBox->SetLabel(_("Radio Freq. (kHz)"));
    }
    else
    {
        m_freqBox->SetLabel(_("Radio Freq. (MHz)"));
    }
}

void MainFrame::OnResetMicSpkrLevel(wxMouseEvent&)
{
    auto sliderLevel = 0;
    wxGetApp().appConfiguration.filterConfiguration.spkOutChannel.volInDB = sliderLevel;
    m_newSpkOutFilter.store(true, std::memory_order_release);
    
    wxString fmtString = wxString::Format(MIC_SPKR_LEVEL_FORMAT_STR, wxNumberFormatter::ToString((double)sliderLevel, 1), DECIBEL_STR);
    m_txtMicSpkrLevelNum->SetLabel(fmtString);
    m_sliderMicSpkrLevel->SetValue(sliderLevel);
}

void MainFrame::OnToolsExportConfigUI(wxUpdateUIEvent& event)
{
    event.Enable(!m_RxRunning.load(std::memory_order_acquire));
}

void MainFrame::OnToolsImportConfigUI(wxUpdateUIEvent& event)
{
    event.Enable(!m_RxRunning.load(std::memory_order_acquire));
}

void MainFrame::OnToolsExportConfig(wxCommandEvent& event)
{
    wxUnusedVar(event);

    wxFileDialog saveFileDialog(
        this,
        _("Export FreeDV Configuration"),
        wxGetApp().defaultConfigFilePath,
        wxEmptyString,
        _("FreeDV configuration files (*.conf)") + wxT("|*.conf|") + _("All files (*.*)") + wxT("|*.*"),
        wxFD_SAVE | wxFD_OVERWRITE_PROMPT
    );

    wxString path;
    if (ShowPathDialog(saveFileDialog, path) == wxID_CANCEL)
        return;

    wxFileConfig* exportConfig = new wxFileConfig(wxT("FreeDV"), wxT("CODEC2-Project"), path, path, wxCONFIG_USE_LOCAL_FILE);
    exportConfiguration_(exportConfig);
    exportConfig->Flush();
    delete exportConfig;
}

void MainFrame::OnToolsImportConfig(wxCommandEvent& event)
{
    wxUnusedVar(event);

    wxFileDialog openFileDialog(
        this,
        _("Import FreeDV Configuration"),
        wxGetApp().defaultConfigFilePath,
        wxEmptyString,
        _("FreeDV configuration files (*.conf)") + wxT("|*.conf|") + _("All files (*.*)") + wxT("|*.*"),
        wxFD_OPEN | wxFD_FILE_MUST_EXIST
    );

    wxString path;
    if (ShowPathDialog(openFileDialog, path) == wxID_CANCEL)
        return;


    if (!wxFileExists(path))
    {
        wxMessageBox(_("The selected file does not exist."), _("Import Error"), wxOK | wxICON_ERROR, this);
        return;
    }

    wxFileConfig* importConfig = new wxFileConfig(wxT("FreeDV"), wxT("CODEC2-Project"), path, path, wxCONFIG_USE_LOCAL_FILE);

    if (importConfig->GetNumberOfGroups() == 0 && importConfig->GetNumberOfEntries() == 0)
    {
        delete importConfig;
        wxMessageBox(_("The selected file could not be parsed as a FreeDV configuration."), _("Import Error"), wxOK | wxICON_ERROR, this);
        return;
    }

    // On Linux/macOS, this replaces $HOME with "~" to shorten the title a bit.
    wxFileName fn(path);
    wxGetApp().customConfigFileName = fn.GetFullName();

    SetTitle(wxString::Format("%s (%s)", GetBaseWindowTitle(), wxGetApp().customConfigFileName));
#if defined(UNOFFICIAL_RELEASE)
    wxDateTime buildDate(wxInvalidDateTime);
    wxString::const_iterator iter;
    buildDate.ParseDate(FREEDV_BUILD_DATE, &iter);
    auto expireDate = buildDate + EXPIRES_AFTER_TIMEFRAME;
    SetTitle(GetTitle() + wxString::Format(_(" [Expires %s]"), expireDate.FormatDate()));
#endif // defined(UNOFFICIAL_RELEASE)
    setConfiguration_(importConfig);

    // Remember this file so it is automatically restored on the next startup.
    saveLastUsedConfigPath(path);
}

void MainFrame::OnToolsLoadDefaultConfigUI(wxUpdateUIEvent& event)
{
    event.Enable(!m_RxRunning.load(std::memory_order_acquire));
}

void MainFrame::OnToolsLoadDefaultConfig(wxCommandEvent& event)
{
    wxUnusedVar(event);

    wxMessageDialog messageDialog(
        this, _("This will load the default FreeDV configuration. Are you sure?"),
        _("Load Default Configuration"),
        wxYES_NO | wxICON_QUESTION | wxCENTRE);

    if (ShowMessageDialog(messageDialog) != wxID_YES)
        return;

    // The default configuration is platform-appropriate: on Windows it's in
    // the registry (wxRegConfig); on macOS/Linux, a file in the default
    // location (wxFileConfig). It becomes the active pConfig going forward.
    //
    // The default configuration is the one that was opened at startup, if
    // it was (see MainApp::OnCmdLineParsed()). Finding it again from here
    // isn't reliable: wxConfigBase::Create() just hands back whichever
    // configuration is in use and, with that out of the way, looks under the
    // application's name as it is now rather than as it was at startup.
    wxConfigBase* defaultConfig = wxGetApp().defaultConfig;
#if wxCHECK_VERSION(3,3,0) && defined(__linux__)
    if (defaultConfig == nullptr && !wxGetApp().defaultConfigFile.IsEmpty())
    {
        // Startup would have had to say where the default configuration is,
        // so the same goes here. That place was worked out then, as
        // wxWidgets gives a different answer once it's been set up to use it.
        wxString defaultLocation = wxGetApp().defaultConfigFile;
        defaultConfig = new wxFileConfig(wxT("FreeDV"), wxT("CODEC2-Project"), defaultLocation, defaultLocation, wxCONFIG_USE_LOCAL_FILE | wxCONFIG_USE_SUBDIR | wxCONFIG_USE_XDG);
    }
#endif // wxCHECK_VERSION(3,3,0) && defined(__linux__)
    if (defaultConfig == nullptr)
    {
        wxConfigBase::Set(nullptr);
        defaultConfig = wxConfigBase::Create();
    }
    wxGetApp().defaultConfig = defaultConfig;
    
    setConfiguration_(defaultConfig);

    // Remove the last-used config path so startup reverts to the default next time.
    clearLastUsedConfigPath();

    // Clear any custom config file indicator from the title bar.
    wxGetApp().customConfigFileName = wxEmptyString;
    SetTitle(GetBaseWindowTitle());
#if defined(UNOFFICIAL_RELEASE)
    wxDateTime buildDate(wxInvalidDateTime);
    wxString::const_iterator iter;
    buildDate.ParseDate(FREEDV_BUILD_DATE, &iter);
    auto expireDate = buildDate + EXPIRES_AFTER_TIMEFRAME;
    SetTitle(GetTitle() + wxString::Format(_(" [Expires %s]"), expireDate.FormatDate()));
#endif // defined(UNOFFICIAL_RELEASE)
}
