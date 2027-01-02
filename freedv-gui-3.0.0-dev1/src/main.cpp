//==========================================================================
// Name:            main.cpp
//
// Purpose:         FreeDV main()
// Created:         Apr. 9, 2012
// Authors:         David Rowe, David Witten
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

#ifdef _WIN32
#include <winsock2.h>
#include <iphlpapi.h>
#endif
#include <wx/display.h>
#include <csignal>
#include <algorithm>
#include <cmath>
#include <inttypes.h>
#include <time.h>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <vector>
#include <deque>
#include <random>
#include <chrono>
#include <climits>
#include <mutex>
#include <utility>
#include <wx/cmdline.h>
#include <wx/stdpaths.h>
#include <wx/uiaction.h>
#include <wx/translation.h>
#include <wx/filename.h>

#if wxCHECK_VERSION(3,2,0)
#include <wx/uilocale.h>
#endif // wxCHECK_VERSION(3,2,0)

#include "defines.h"
#include "git_version.h"
#include "build_date.h"
#include "gui/util/HorizonPalette.h"
#include "main.h"
#include <wx/wupdlock.h>
#include "RadioText.h"
#include "config/HorizonLogLink.h"
#include <wx/file.h>
#include "gui/dialogs/QrzPanel.h"
#include "gui/util/HorizonPreferences.h"
#include "gui/util/HorizonAssets.h"
#include <wx/dcbuffer.h>
#ifdef HORIZON_NBTV
#include "nbtv/VoiceImage.h"
#include <wx/image.h>
#endif
#include "os/os_interface.h"
#include "freedv_interface.h"
#if defined(ENABLE_TEST_AGENT)
#include "test_agent.h"
#endif // defined(ENABLE_TEST_AGENT)
#include "audio/AudioEngineFactory.h"
#include "pipeline/TxRxThread.h"
#include "reporting/pskreporter.h"
#include "reporting/FreeDVReporter.h"
#include "reporting/CsvReporter.h"
#include "reporting/UdpReporter.h"

#include "logging/WSJTXNetworkLogger.h"

#include "gui/dialogs/dlg_options.h"
#include "gui/dialogs/dlg_setup_wizard.h"
#include "gui/dialogs/dlg_filter.h"
#include "gui/dialogs/freedv_reporter.h"
#include "gui/util/WindowPositionRestore.h"
#include "gui/util/TabLayoutSerializer.h"

#include "util/logging/ulog.h"
#include "util/audio_spin_mutex.h"

#if defined(__WXGTK__) && defined(HAS_GTK3)
#include <gtk/gtk.h>
#endif // defined(__WXGTK__) && defined(HAS_GTK3)

#include "rade_api.h"

using namespace std::chrono_literals;
using namespace std::placeholders;

#define wxUSE_FILEDLG   1
#define wxUSE_LIBPNG    1
#define wxUSE_LIBJPEG   1
#define wxUSE_GIF       1
#define wxUSE_PCX       1
#define wxUSE_LIBTIFF   1

//-------------------------------------------------------------------
// Bunch of globals used for communication with sound card call
// back functions
// ------------------------------------------------------------------

// freedv states
int                 g_Nc;

FreeDVInterface     freedvInterface;
std::shared_ptr<TxRxThread> m_txThread;
std::shared_ptr<TxRxThread> m_rxThread;
float               g_pwr_scale;
int                 g_clip;
int                 g_freedv_verbose;

// test Frames
int                 g_testFrames;
int                 g_test_frame_sync_state;
int                 g_test_frame_count;
std::atomic<int>    g_resyncs;
float               g_sig_pwr_av = 0.0;
short              *g_error_hist, *g_error_histn;
std::atomic<float>    g_tone_phase;

// time averaged magnitude spectrum used for waterfall and spectrum display
GenericFIFO<float>  g_avmag(MODEM_STATS_NSPEC * 10 / DT); // 1s worth
float               g_avmag_waterfall[MODEM_STATS_NSPEC];
float               g_avmag_spectrum[MODEM_STATS_NSPEC];

// TX level for attenuation
int g_txLevel = 0;
std::atomic<float> g_txLevelScale;
std::atomic<float> g_micInputGainScale{1.0f};
int g_tuneLevel = 0;
std::atomic<float> g_tuneLevelScale;

// GUI controls that affect rx and tx processes
std::atomic<int>    g_analog;
std::atomic<bool>   g_tx;
float g_snr;
std::atomic<bool>  g_half_duplex;
std::atomic<bool>  g_voice_keyer_tx;
std::atomic<bool>  g_agcEnabled;
std::atomic<float> g_agcAppliedGainDb;

// In half duplex, RX (including the waterfall/spectrum) stays muted until this
// steady_clock time (in ns) after TX ends, so that we don't display or decode
// audio from the radio while it's still transmitting. See
// MainFrame::onRigPttChange_().
std::atomic<int64_t> g_rxMutedUntilNs(0);
std::atomic<int64_t> g_rxInputLatencyUs(0);

// Copies of configuration values read by the audio threads. The configuration
// elements themselves aren't thread-safe, so the UI thread must update these
// whenever the corresponding setting changes.
std::atomic<bool>  g_monitorTxAudio;
std::atomic<bool>  g_monitorVoiceKeyerAudio;
std::atomic<float> g_monitorTxAudioVol;
std::atomic<float> g_monitorVoiceKeyerAudioVol;
std::atomic<int>   g_noiseSNR;
std::atomic<bool>  g_noiseReductionEnabled;

std::atomic<bool>  g_bwExpandEnabled;

// tx/rx processing states
std::atomic<int>                 g_State, g_prev_State;
paCallBackData     *g_rxUserdata;
std::atomic<int>                 g_dump_timing;
std::atomic<int>                 g_dump_fifo_state;
time_t              g_sync_time;

// FIFOs used for plotting waveforms
constexpr int PLOT_BUF_MULTIPLIER=8;
GenericFIFO<short>  g_plotDemodInFifo(PLOT_BUF_MULTIPLIER*WAVEFORM_PLOT_BUF);
GenericFIFO<short>  g_plotSpeechOutFifo(PLOT_BUF_MULTIPLIER*WAVEFORM_PLOT_BUF);
GenericFIFO<short>  g_plotSpeechInFifoAfterAGC(PLOT_BUF_MULTIPLIER*WAVEFORM_PLOT_BUF);

// Raw mic samples for the TX level meter, written directly from the sound
// card callback (OnTxInAudioData_()) alongside the TX pipeline's own input.
GenericFIFO<short>  g_levelMeterTxRawFifo(8*LEVEL_METER_TX_RAW_BUF_MAX);
// The same for a file played in place of the mic (e.g. the voice keyer),
// written by the TX pipeline as the file is read.
GenericFIFO<short>  g_levelMeterTxVkFifo(8*LEVEL_METER_TX_RAW_BUF_MAX);

// Soundcard config
std::atomic<int>         g_nSoundCards;

// PortAudio over/underflow counters

std::atomic<int>    g_infifo1_full;
std::atomic<int>    g_outfifo1_empty;
std::atomic<int>    g_outfifo1_emptyWhileTransmitting; // ...the times that mattered
std::atomic<int>    g_infifo2_full;
std::atomic<int>    g_outfifo2_empty;
static std::atomic<bool> rxInputFrames{false};
static std::atomic<bool> rxInputSignal{false};
static std::atomic<bool> rxOutputFrames{false};
static std::atomic<bool> rxOutputSignal{false};

static void TrackRxSpeaker(const short* samples, size_t count) FREEDV_NONBLOCKING
{
    rxOutputFrames.store(true, std::memory_order_relaxed);
    for (size_t i = 0; i < count; ++i)
    {
        if (samples[i] == 0) continue;
        rxOutputSignal.store(true, std::memory_order_relaxed);
        break;
    }
}
std::atomic<int>         g_AEstatus1[4];
std::atomic<int>         g_AEstatus2[4];

// playing and recording from sound files

extern std::atomic<SNDFILE*> g_sfPlayFile;
extern std::unique_ptr<VoiceKeyerMemoryReader> g_sfPlayFileReader;
extern std::atomic<bool>                g_playFileToMicIn;
extern std::atomic<bool>   g_loopPlayFileToMicIn;
extern int                 g_playFileToMicInEventId;

extern std::atomic<SNDFILE*> g_sfRecFile;
extern std::atomic<bool>     g_recFileFromRadio;
extern std::atomic<unsigned int> g_recFromRadioSamples;
extern int                 g_recFileFromRadioEventId;
extern int                 g_recFileFromDecoderEventId;

extern std::atomic<SNDFILE*> g_sfPlayFileFromRadio;
extern std::atomic<bool>                g_playFileFromRadio;
extern std::atomic<int>    g_sfFs;
extern std::atomic<int>    g_sfTxFs;
extern std::atomic<bool>   g_loopPlayFileFromRadio;
extern int                 g_playFileFromRadioEventId;

extern std::atomic<SNDFILE*>            g_sfRecFileFromModulator;
extern std::atomic<bool>                g_recFileFromModulator;
extern int                 g_recFileFromModulatorEventId;

extern std::atomic<SNDFILE*> g_sfRecMicFile;
extern std::atomic<bool>   g_recFileFromMic;
extern std::atomic<bool>   g_recVoiceKeyerFile;

extern std::atomic<SNDFILE*> g_sfRecDecoderFile;
extern std::atomic<bool>     g_recFileFromDecoder;

wxWindow           *g_parent;

// Click to tune rx and tx frequency offset states
std::atomic<float>  g_RxFreqOffsetHz;
std::atomic<float>  g_TxFreqOffsetHz;

// experimental mutex to make sound card callbacks mutually exclusive
// TODO: review code and see if we need this any more, as fifos should
// now be thread safe

wxMutex g_mutexProtectingCallbackData(wxMUTEX_RECURSIVE);

// Protects the lifetime of the SNDFILE handles read by PlaybackStep
// (g_sfPlayFile and g_sfPlayFileFromRadio). Kept separate from
// g_mutexProtectingCallbackData so that slow file reads/decodes on the
// playback thread can't stall the UI thread. If both are needed, take
// g_mutexProtectingCallbackData first.
std::mutex g_mutexProtectingPlayFiles;

// End of TX state control
std::atomic<bool> endingTx;

// Running state
std::atomic<bool> isModemRunning;

// Option test file to log samples

FILE *ftest;

// Config file management
wxConfigBase *pConfig = NULL;

// Name used for the separate state-store config object (distinct from the main
// app config so the last-used path is readable regardless of which backend is
// active).  On Windows this becomes HKCU\Software\CODEC2-Project\FreeDV-State;
// on macOS/Linux it becomes a file in the per-user config directory.
static const wxChar* const FREEDV_STATE_APP_NAME    = wxT("FreeDV-State");
static const wxChar* const FREEDV_VENDOR_NAME = wxT("CODEC2-Project");
static const wxChar* const LAST_USED_CONFIG_KEY     = wxT("/LastUsedConfigFile");

#if defined(ENABLE_TEST_AGENT) && defined(__WXMSW__)
// GUI tests (test/gui) keep FreeDV away from the registry, where its default
// configuration and the state above otherwise go on Windows, by giving a
// folder for them to be files in instead (as they are on Linux and macOS).
static wxString TestConfigFile_(const wxString& name)
{
    wxString folder;
    if (!wxGetEnv("FREEDV_TEST_CONFIG_DIR", &folder) || folder.IsEmpty())
    {
        return wxEmptyString;
    }
    return wxFileName(folder, name).GetFullPath();
}
#endif // defined(ENABLE_TEST_AGENT) && defined(__WXMSW__)

// Opens the default configuration: the one used when FreeDV isn't told which
// to use.
[[maybe_unused]] static wxConfigBase* CreateDefaultConfig_()
{
#if defined(ENABLE_TEST_AGENT) && defined(__WXMSW__)
    wxString testFile = TestConfigFile_(wxT("FreeDV.ini"));
    if (!testFile.IsEmpty())
    {
        return new wxFileConfig(wxT("FreeDV"), FREEDV_VENDOR_NAME, testFile, testFile, wxCONFIG_USE_LOCAL_FILE);
    }
#endif // defined(ENABLE_TEST_AGENT) && defined(__WXMSW__)
    return wxConfigBase::Create();
}

static std::unique_ptr<wxConfigBase> OpenStateConfig_()
{
#if defined(ENABLE_TEST_AGENT) && defined(__WXMSW__)
    wxString testFile = TestConfigFile_(wxT("FreeDV-State.ini"));
    if (!testFile.IsEmpty())
    {
        return std::make_unique<wxFileConfig>(FREEDV_STATE_APP_NAME, FREEDV_VENDOR_NAME, testFile, testFile, wxCONFIG_USE_LOCAL_FILE);
    }
#endif // defined(ENABLE_TEST_AGENT) && defined(__WXMSW__)
    return std::make_unique<wxConfig>(FREEDV_STATE_APP_NAME, FREEDV_VENDOR_NAME);
}

wxString getLastUsedConfigPath()
{
    auto stateConfig = OpenStateConfig_();
    wxString path;
    stateConfig->Read(LAST_USED_CONFIG_KEY, &path, wxEmptyString);
    return path;
}

void saveLastUsedConfigPath(const wxString& path)
{
    auto stateConfig = OpenStateConfig_();
    stateConfig->Write(LAST_USED_CONFIG_KEY, path);
    stateConfig->Flush();
}

void clearLastUsedConfigPath()
{
    auto stateConfig = OpenStateConfig_();
    stateConfig->Write(LAST_USED_CONFIG_KEY, wxEmptyString);
    stateConfig->Flush();
}

// Unit test management
wxString testName;
wxString utFreeDVMode;
wxString utTxFile;
wxString utTxOutFile;
wxString utRxFile;
wxString utRxOutFile;
std::string utTxFeatureFile;
std::string utRxFeatureFile;
long utTxTimeSeconds;
long utTxAttempts;

// GUI test management
long guiTestPort = 0;

// WxWidgets - initialize the application

IMPLEMENT_APP(MainApp);

std::mutex logMutex;
static void LogLockFunction_(bool lock, void *)
{
    if (lock)
    {
        logMutex.lock();
    }
    else
    {
        logMutex.unlock();
    }
}

// wxWidgets' default log target collects log messages into a modal message
// dialog, which blocks the main loop while it's open -- including at exit,
// where a message queued while windows are being torn down can keep that
// dialog (and thus the process) up forever. FreeDV surfaces log messages in
// its own log instead, so send wxWidgets' log messages there as well.
class UlogLogTarget : public wxLog
{
    void DoLogRecord(wxLogLevel level, const wxString& msg, const wxLogRecordInfo& /* info */) override
    {
        auto utf8 = msg.ToUTF8();
        const char* text = utf8.data();
        switch (level)
        {
            case wxLOG_Error:
                log_error("%s", text);
                break;
            case wxLOG_Warning:
                log_warn("%s", text);
                break;
            case wxLOG_Info:
            case wxLOG_Message:
                log_info("%s", text);
                break;
            default:
                log_debug("%s", text);
                break;
        }
    }
};

#ifdef WIN32
namespace
{
bool accessRadioMonitor(const wxString& name, wxString& id, bool& enabled, const bool* desired = nullptr);
constexpr auto MonitorEndpointKey = "/Horizon/RadioMonitorEndpoint";
constexpr auto MonitorOriginalStateKey = "/Horizon/RadioMonitorOriginalState";
}
#endif

template<int soundCardId, bool isOut>
void MainFrame::handleAudioDeviceChange_(std::string const& newDeviceName)
{
    wxString devName = wxString::FromUTF8(newDeviceName.c_str());
    if (soundCardId == 1)
    {
        if (isOut)
        {
            wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName = devName;
        }
        else
        {
            wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName = devName;
        }
    }
    else if (soundCardId == 2)
    {
        if (isOut)
        {
            wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.deviceName = devName;
        }
        else
        {
            wxGetApp().appConfiguration.audioConfiguration.soundCard2In.deviceName = devName;
        }
    }
    wxGetApp().appConfiguration.save(pConfig);
}

void MainApp::UnitTest_()
{
    SetThreadName("UnitTest");

    // List audio devices
    auto engine = AudioEngineFactory::GetAudioEngine();
    engine->start();
    for (auto& dev : engine->getAudioDeviceList(IAudioEngine::AUDIO_ENGINE_IN))
    {
        log_info("Input audio device: %s (ID %d, sample rate %d, valid channels: %d-%d)", (const char*)dev.name.ToUTF8(), dev.deviceId,  dev.defaultSampleRate, dev.minChannels, dev.maxChannels);
    }
    for (auto& dev : engine->getAudioDeviceList(IAudioEngine::AUDIO_ENGINE_OUT))
    {
        log_info("Output audio device: %s (ID %d, sample rate %d, valid channels: %d-%d)", (const char*)dev.name.ToUTF8(), dev.deviceId,  dev.defaultSampleRate, dev.minChannels, dev.maxChannels);
    }
    engine->stop();

    // Bring window to the front
    CallAfter([this]() {
        frame->Iconize(false);
        frame->SetFocus();
        frame->Raise();
        frame->Show(true);
    });
    
    // Wait 100ms for FreeDV to come to foreground
    std::this_thread::sleep_for(100ms);
    
    // Fire event to start FreeDV
    log_info("Firing start");
    CallAfter([this]() {
        frame->m_togBtnOnOff->SetValue(true);
        wxCommandEvent* onEvent = new wxCommandEvent(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, frame->m_togBtnOnOff->GetId());
        onEvent->SetEventObject(frame->m_togBtnOnOff);
        frame->OnTogBtnOnOff(*onEvent);
        delete onEvent;
        //QueueEvent(onEvent);
    });
    /*sim.MouseMove(frame->m_togBtnOnOff->GetScreenPosition());
    sim.MouseClick();*/
    
    // Wait for FreeDV to start
    while (!isModemRunning.load(std::memory_order_acquire))
    {
        std::this_thread::sleep_for(20ms);
    }
    std::this_thread::sleep_for(2s);
    
    // The loops below wait against the clock rather than counting their
    // sleeps: a sleep can last well past what's asked for (several times
    // over on some CI machines), so counting them stretches the waits out.
    constexpr auto MAX_TIME = 20min;
    if (testName == "tx")
    {
        if (utTxOutFile != "")
        {
            SF_INFO recSf;
            recSf.format     = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
            recSf.channels   = 1;
            recSf.samplerate = RECORD_FILE_SAMPLE_RATE;

            g_sfRecFileFromModulator = sf_open((const char*)utTxOutFile.ToUTF8(), SFM_WRITE, &recSf);
            g_recFileFromModulator = true;
        }

        log_info("Transmitting %d times", utTxAttempts);
        for (int numTimes = 0; numTimes < utTxAttempts; numTimes++)
        {
            // Fire event to begin TX
            //sim.MouseMove(frame->m_btnTogPTT->GetScreenPosition());
            //sim.MouseClick();
            
            if (utTxFile != "")
            {
                log_info("Using audio from file %s", (const char*)utTxFile.ToUTF8());
                
                // Transmit until file has finished playing
                SF_INFO     sfInfo;
                sfInfo.format = 0;
                g_sfPlayFile.store(sf_open((const char*)utTxFile.ToUTF8(), SFM_READ, &sfInfo), std::memory_order_release);
                g_sfTxFs.store(sfInfo.samplerate, std::memory_order_release);
                g_loopPlayFileToMicIn.store(false, std::memory_order_relaxed);
                g_playFileToMicIn.store(true, std::memory_order_release);

                log_info("Firing PTT");
                CallAfter([this]() {
                    frame->m_btnTogPTT->SetValue(true);
                    wxCommandEvent* txEvent = new wxCommandEvent(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, frame->m_btnTogPTT->GetId());
                    txEvent->SetEventObject(frame->m_btnTogPTT);
                    //QueueEvent(txEvent);
                    frame->OnTogBtnPTT(*txEvent);
                    delete txEvent;
                });

                auto giveUpAt = std::chrono::steady_clock::now() + MAX_TIME;
                while (g_playFileToMicIn.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < giveUpAt)
                {
                    std::this_thread::sleep_for(100ms);
                } 
            }
            else
            {
                log_info("Firing PTT");
                CallAfter([this]() {
                    frame->m_btnTogPTT->SetValue(true);
                    wxCommandEvent* txEvent = new wxCommandEvent(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, frame->m_btnTogPTT->GetId());
                    txEvent->SetEventObject(frame->m_btnTogPTT);
                    //QueueEvent(txEvent);
                    frame->OnTogBtnPTT(*txEvent);
                    delete txEvent;
                });

                // Transmit for user given time period (default 60 seconds)
                log_info("Sleeping for %d seconds", utTxTimeSeconds);
                std::this_thread::sleep_for(std::chrono::seconds(utTxTimeSeconds));
            }
            
            // Stop transmitting
            log_info("Firing PTT");
            std::this_thread::sleep_for(1s);
            CallAfter([this]() {
                frame->m_btnTogPTT->SetValue(false);
                endingTx.store(true, std::memory_order_release);
                wxCommandEvent* rxEvent = new wxCommandEvent(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, frame->m_btnTogPTT->GetId());
                rxEvent->SetEventObject(frame->m_btnTogPTT);
                frame->OnTogBtnPTT(*rxEvent);
                delete rxEvent;
                //QueueEvent(rxEvent);
            });
            /*sim.MouseMove(frame->m_btnTogPTT->GetScreenPosition());
            sim.MouseClick();*/
            
            // Wait 5 seconds for FreeDV to stop. Add up to 500ms of additional
            // random delay to avoid mpp test failures.
            std::random_device rd;
            std::mt19937 gen(rd());
            std::uniform_int_distribution<> distrib(0, 500);
            std::this_thread::sleep_for(5s + std::chrono::milliseconds(distrib(gen)));
        }

        if (g_sfRecFileFromModulator)
        {
            g_recFileFromModulator = false;
            sf_close(g_sfRecFileFromModulator);
        }
    }
    else
    {
        if (utRxOutFile != "")
        {
            SF_INFO recSf;
            recSf.format     = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
            recSf.channels   = 1;
            recSf.samplerate = RECORD_FILE_SAMPLE_RATE;

            g_sfRecDecoderFile.store(sf_open((const char*)utRxOutFile.ToUTF8(), SFM_WRITE, &recSf), std::memory_order_release);
            g_recFileFromDecoder.store(true, std::memory_order_release);
        }

        if (utRxFile != "")
        {
            // Receive until file has finished playing
            SF_INFO     sfInfo;
            sfInfo.format = 0;
            g_sfPlayFileFromRadio.store(sf_open((const char*)utRxFile.ToUTF8(), SFM_READ, &sfInfo), std::memory_order_release);
            g_sfFs.store(sfInfo.samplerate, std::memory_order_release);
            g_loopPlayFileFromRadio.store(false, std::memory_order_relaxed);
            g_playFileFromRadio.store(true, std::memory_order_release);

            auto sync = 0;
            auto giveUpAt = std::chrono::steady_clock::now() + MAX_TIME;
            while (g_playFileFromRadio.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < giveUpAt)
            {
                std::this_thread::sleep_for(100ms);
                auto newSync = freedvInterface.getSync();
                if (newSync != sync)
                {
                    log_info("Sync changed from %d to %d", sync, newSync);
                    sync = newSync;
                }
            }
        }
        else
        {
            // Receive for txtime seconds
            auto sync = 0;
            auto stopAt = std::chrono::steady_clock::now() + std::chrono::seconds(utTxTimeSeconds);
            while (std::chrono::steady_clock::now() < stopAt)
            {
                std::this_thread::sleep_for(100ms);
                auto newSync = freedvInterface.getSync();
                if (newSync != sync)
                {
                    log_info("Sync changed from %d to %d", sync, newSync);
                    sync = newSync;
                }
            } 
        }

        if (g_recFileFromDecoder.load(std::memory_order_acquire))
        {
            g_recFileFromDecoder.store(false, std::memory_order_release);
            sf_close(g_sfRecDecoderFile.load(std::memory_order_acquire));
        }
    }
    
    // Wait a second to make sure we're not doing any more processing
    std::this_thread::sleep_for(1000ms);

    // What the sound cards went through, for telling a failure that started
    // there from one that didn't. (Only the radio's output going short while
    // transmitting is of any account: otherwise there's nothing to send it.
    // Likewise the microphone's input overflowing while receiving, when
    // nothing's taking it.)
    log_info(
        "Sound card FIFOs: radio out short %d times while transmitting, radio in overflowed %d times, "
        "mic in overflowed %d times, speaker out short %d times",
        g_outfifo1_emptyWhileTransmitting.load(std::memory_order_relaxed), g_infifo1_full.load(std::memory_order_relaxed),
        g_infifo2_full.load(std::memory_order_relaxed), g_outfifo2_empty.load(std::memory_order_relaxed));

    // Fire event to stop FreeDV
    log_info("Firing stop");
    CallAfter([this]() {
        wxCommandEvent* offEvent = new wxCommandEvent(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, frame->m_togBtnOnOff->GetId());
        offEvent->SetEventObject(frame->m_togBtnOnOff);
        frame->m_togBtnOnOff->SetValue(false);
        //QueueEvent(offEvent);
        frame->OnTogBtnOnOff(*offEvent);
        delete offEvent;
    });
    //sim.MouseMove(frame->m_togBtnOnOff->GetScreenPosition());
    //sim.MouseClick();
    
    // Wait 5 seconds for FreeDV to stop
    std::this_thread::sleep_for(5s);
    
    if (frame->m_reporterDialog)
    {
        // Force deletion of FreeDV Reporter linkage to avoid spurious asan errors.
        CallAfter([this]() {
            frame->m_reporterDialog->setReporter(nullptr);
            wxGetApp().SafeYield(nullptr, false); // make sure we handle any remaining Reporter messages before dispose
        });
        
        std::this_thread::sleep_for(5s);
    }
    
    // Destroy main window to exit application. Must be done in UI thread to avoid problems.
    CallAfter([this]() {
        frame->Destroy();
    });
}

void MainApp::OnInitCmdLine(wxCmdLineParser& parser)
{
    wxApp::OnInitCmdLine(parser);
    parser.AddOption("f", "config", _("Use different configuration file instead of the default."));
    parser.AddOption("ut", "unit_test", "Execute FreeDV in unit test mode.");
    parser.AddOption("utmode", wxEmptyString, "Switch FreeDV to the given mode before UT execution.");
    parser.AddOption("rxfile", wxEmptyString, "In UT mode, pipes given WAV file through receive pipeline.");
    parser.AddOption("rxoutfile", wxEmptyString, "In UT mode, records RX output to the given WAV file.");
    parser.AddOption("txfile", wxEmptyString, "In UT mode, pipes given WAV file through transmit pipeline.");
    parser.AddOption("txoutfile", wxEmptyString, "In UT mode, records TX output to the given WAV file.");
    parser.AddOption("rxfeaturefile", wxEmptyString, "Capture RX features from RADE decoder into the provided file.");
    parser.AddOption("txfeaturefile", wxEmptyString, "Capture TX features from FARGAN encoder into the provided file.");
    parser.AddOption("txtime", "60", "In UT mode, the amount of time to transmit (default 60 seconds)", wxCMD_LINE_VAL_NUMBER);
    parser.AddOption("txattempts", "1", "In UT mode, the number of times to transmit (default 1)", wxCMD_LINE_VAL_NUMBER);
#if defined(ENABLE_TEST_AGENT)
    parser.AddOption("testport", wxEmptyString, "Take commands from the GUI test script listening on the given local port.", wxCMD_LINE_VAL_NUMBER);
#endif // defined(ENABLE_TEST_AGENT)
}

bool MainApp::OnCmdLineParsed(wxCmdLineParser& parser)
{
    ulog_set_lock(&LogLockFunction_, nullptr);
    ulog_set_prefix_fn([](ulog_Event *, char *prefix, size_t prefix_size) {
        static unsigned int counter = 0;
        snprintf(prefix, prefix_size, " [%u]", ++counter);
    });
        
    log_info("FreeDV version %s starting", GetFreeDVVersion().c_str());

    if (!wxApp::OnCmdLineParsed(parser))
    {
        return false;
    }

    wxString configPath;
    if (parser.Found("f", &configPath))
    {
        log_info("Loading configuration from %s", (const char*)configPath.ToUTF8());
        pConfig = new wxFileConfig(wxT("FreeDV"), FREEDV_VENDOR_NAME, configPath, configPath, wxCONFIG_USE_LOCAL_FILE);
        wxConfigBase::Set(pConfig);
        
        // On Linux/macOS, this replaces $HOME with "~" to shorten the title a bit.
        wxFileName fn(configPath);        
        customConfigFileName = fn.GetFullName();
        defaultConfigFilePath = fn.GetPath();

#if wxCHECK_VERSION(3,3,0) && defined(__linux__)
        // For Load Default Configuration (see below for why it's this).
        defaultConfigFile = wxFileConfig::GetLocalFile("freedv", wxCONFIG_USE_XDG | wxCONFIG_USE_SUBDIR).GetFullPath();
#else
        // Likewise: open the default configuration now, while wxWidgets
        // would find the same one as it does when FreeDV is started
        // without being given a configuration to use.
        wxConfigBase::Set(nullptr);
        defaultConfig = CreateDefaultConfig_();
        wxConfigBase::Set(pConfig);
#endif // wxCHECK_VERSION(3,3,0) && defined(__linux__)
    }
    else
    {
        wxString oldFileLocation = wxFileConfig::GetLocalFile("freedv", 0).GetFullPath();
        wxFileName tempOldFile(oldFileLocation);

#if wxCHECK_VERSION(3,3,0) && defined(__linux__)
        // Execute this early during the application startup, before the
        // global wxConfig object is created.
        bool migrateSuccess = true;
        wxString newFileLocation = wxFileConfig::GetLocalFile("freedv", wxCONFIG_USE_XDG | wxCONFIG_USE_SUBDIR).GetFullPath();
        wxString newFileDir = wxFileConfig::GetLocalFile("freedv", wxCONFIG_USE_XDG | wxCONFIG_USE_SUBDIR).GetPath();
        log_info("Determining if we need to migrate config file to standard location...");
        log_info("   Old location: %s", (const char*)oldFileLocation.ToUTF8());
        log_info("   New location: %s", (const char*)newFileLocation.ToUTF8());

        wxFileName tempNewFile(newFileLocation);
        if (!tempNewFile.IsFileReadable() && tempOldFile.IsFileReadable())
        {
            // Migration hasn't happened yet, try to copy to new location.
            // Note that the return value from Mkdir isn't reliable despite actually
            // creating the folder, so we should check for its existence separately.
            wxFileName::Mkdir(newFileDir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
            if (!wxDirExists(newFileDir))
            {
                log_warn("Could not create folder %s. Migration will not proceed.", (const char*)newFileDir.ToUTF8());
                migrateSuccess = false;
            }
            else
            {
                bool copyResult = wxCopyFile(oldFileLocation, newFileLocation);
                if (!copyResult)
                {
                    log_warn("Could not copy %s to %s. Migration will not proceed.", (const char*)oldFileLocation.ToUTF8(), (const char*)newFileLocation.ToUTF8());
                    migrateSuccess = false;
                }
            }
        }
 
        // Prefer doing it only after successfully calling MigrateLocalFile(),
        // otherwise, i.e. if it failed, the old config file wouldn't be used.
        if (migrateSuccess)
        {
            wxStandardPaths::Get().SetFileLayout(wxStandardPaths::FileLayout_XDG);

            // Need to explicitly create the wxFileConfig on Linux so that we can force wxWidgets
            // to load configuration files under a subdirectory. Otherwise, simply FileLayout_XDG
            // above will use ~/.config/freedv.conf.
            pConfig = new wxFileConfig(wxT("FreeDV"), FREEDV_VENDOR_NAME, newFileLocation, newFileLocation, wxCONFIG_USE_LOCAL_FILE | wxCONFIG_USE_SUBDIR | wxCONFIG_USE_XDG);

            wxConfigBase::Set(pConfig);
            defaultConfigFilePath = tempNewFile.GetPath();
            defaultConfigFile = newFileLocation;
        }
#else
        defaultConfigFilePath = tempOldFile.GetPath();
        wxConfigBase::Set(CreateDefaultConfig_());
#endif // wxCHECK_VERSION(3,3,0) && defined(__linux__)

        // Whichever it is, this is the default configuration.
        defaultConfig = wxConfigBase::Get();

        // If a config file was previously loaded via "Use Configuration...",
        // restore it now so the user's last session is preserved.
        wxString lastUsedPath = getLastUsedConfigPath();
        if (!lastUsedPath.IsEmpty())
        {
            if (wxFileExists(lastUsedPath))
            {
                log_info("Restoring last-used configuration from %s",
                         (const char*)lastUsedPath.ToUTF8());
                pConfig = new wxFileConfig(wxT("FreeDV"), FREEDV_VENDOR_NAME,
                                           lastUsedPath, lastUsedPath,
                                           wxCONFIG_USE_LOCAL_FILE);
                wxConfigBase::Set(pConfig);
                wxFileName fn(lastUsedPath);
                customConfigFileName = fn.GetFullName();
                defaultConfigFilePath = fn.GetPath();
            }
            else
            {
                log_warn("Last-used config file '%s' no longer exists; reverting to default.",
                         (const char*)lastUsedPath.ToUTF8());
                clearLastUsedConfigPath();
            }
        }
    }

    pConfig = wxConfigBase::Get();
    pConfig->SetRecordDefaults();
    
    if (parser.Found("ut", &testName))
    {
        log_info("Executing test %s", (const char*)testName.ToUTF8());
        if (parser.Found("utmode", &utFreeDVMode))
        {
            log_info("Using mode %s for tests", (const char*)utFreeDVMode.ToUTF8());
        }

        if (parser.Found("rxfile", &utRxFile))
        {
            log_info("Piping %s through RX pipeline", (const char*)utRxFile.ToUTF8());
        }
        
        if (parser.Found("rxoutfile", &utRxOutFile))
        {
            log_info("Recording RX output to %s", (const char*)utRxOutFile.ToUTF8());
        }

        if (parser.Found("txfile", &utTxFile))
        {
            log_info("Piping %s through TX pipeline", (const char*)utTxFile.ToUTF8());
        }

        if (parser.Found("txoutfile", &utTxOutFile))
        {
            log_info("Recording TX output to %s", (const char*)utTxOutFile.ToUTF8());
        }

        if (parser.Found("txtime", &utTxTimeSeconds))
        {
            log_info("Will transmit for %d seconds", utTxTimeSeconds);
        }
        else
        {
            utTxTimeSeconds = 60;
        }

        if (parser.Found("txattempts", &utTxAttempts))
        {
            log_info("Will transmit %d time(s)", utTxAttempts);
        }
        else
        {
            utTxAttempts = 1;
        }
    }
    
#if defined(ENABLE_TEST_AGENT)
    if (parser.Found("testport", &guiTestPort))
    {
        log_info("Taking commands from GUI test script on port %d", (int)guiTestPort);
    }
#endif // defined(ENABLE_TEST_AGENT)

    wxString utRxFeatureFileTmp; 
    if (parser.Found("rxfeaturefile", &utRxFeatureFileTmp))
    {
        utRxFeatureFile = utRxFeatureFileTmp.ToUTF8();
        log_info("Capturing RADE RX features into file %s", utRxFeatureFile.c_str());
    }
   
    wxString utTxFeatureFileTmp; 
    if (parser.Found("txfeaturefile", &utTxFeatureFileTmp))
    {
        utTxFeatureFile = utTxFeatureFileTmp.ToUTF8();
        log_info("Capturing RADE TX features into file %s", utTxFeatureFile.c_str());
    }
    
    return true;
}

//-------------------------------------------------------------------------
#if defined(__WXGTK__) && defined(HAS_GTK3)
// Suppress the GTK theme :active (button-press) colour flash app-wide.
// Queries the theme's normal button background and installs a screen-level
// CSS rule so button:active renders identically to the resting state.
// Fails gracefully if the named colour variables are absent (non-Breeze themes).
static bool TryLookupThemeColour_(const char* name, GdkRGBA& out)
{
    GtkWidget* tmpButton = gtk_button_new();
    GtkWidget* tmpWindow = gtk_offscreen_window_new();
    gtk_container_add(GTK_CONTAINER(tmpWindow), tmpButton);
    gtk_widget_show_all(tmpWindow);
    GtkStyleContext* ctx = gtk_widget_get_style_context(tmpButton);
    bool found = gtk_style_context_lookup_color(ctx, name, &out);
    gtk_widget_destroy(tmpWindow);
    return found;
}

static void SuppressButtonPressFlicker_()
{
    GdkRGBA bg;
    bool found = false;
    // theme_button_background_normal is Breeze-specific; theme_bg_color is
    // a broader fallback. theme_base_color is deliberately excluded — it
    // resolves to the text-field background (white in light themes).
    const char* names[] = { "theme_button_background_normal", "theme_bg_color", nullptr };
    for (int i = 0; names[i] && !found; i++)
        found = TryLookupThemeColour_(names[i], bg);
    if (!found)
        return;

    gchar* cssColour = gdk_rgba_to_string(&bg);
    gchar* css = g_strdup_printf(
        "button:active {"
        "  background-color: %s;"
        "  background-image: none;"
        "  box-shadow: none;"
        "}", cssColour);
    GtkCssProvider* provider = gtk_css_provider_new();
    gtk_css_provider_load_from_data(provider, css, -1, nullptr);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(),
        GTK_STYLE_PROVIDER(provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_free(css);
    g_free(cssColour);
    g_object_unref(provider);
}

#endif // defined(__WXGTK__) && defined(HAS_GTK3)

// OnInit()
//-------------------------------------------------------------------------
bool MainApp::OnInit()
{
    // The donation QR and other assets use the PNG and JPEG codecs.
    wxInitAllImageHandlers();
#if !defined(_WIN32)
    // Writing to a socket whose peer has closed raises SIGPIPE, which by
    // default kills the process. That can happen whenever a server (e.g. FreeDV
    // Reporter) closes a connection just as we send to it, including inside
    // TLS library writes we can't flag individually. Ignore it so the write
    // fails with EPIPE and the connection code handles it as a disconnect.
    signal(SIGPIPE, SIG_IGN);
#endif // !defined(_WIN32)

#if wxCHECK_VERSION(3,3,0) && defined(__WXMSW__)
   // Opt into dark mode on Windows.
   // Note: This has an effect on macOS despite documentation indicating that it doesn't,
   // which is why we also have to limit this code to Windows.
   SetAppearance(Appearance::System);
#endif // wxCHECK_VERSION(3,3,0)

#if wxCHECK_VERSION(3,1,6) && defined(__WXGTK__)
    // Suppress spurious GTK logging.
    GTKSuppressDiagnostics();
#endif // wxCHECK_VERSION(3,1,6) && defined(__WXGTK__)

    // Route wxWidgets' own log messages (and any that GTK queues on its
    // behalf) through ulog rather than wxLogGui's message dialogs.
    wxLog::SetActiveTarget(new UlogLogTarget());

    // Initialize locale. Note that wxWidgets takes ownership of the wxTranslations
    // object, but clang-analyzer can't see that and reports a leak further down.
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
#ifdef __WXMSW__
    const auto language = HorizonAssets::Language() == "ja" ? wxLANGUAGE_JAPANESE : wxLANGUAGE_ENGLISH_US;
#endif
#if wxCHECK_VERSION(3,2,0)
#ifdef __WXMSW__
    wxUILocale::UseLocaleName(language == wxLANGUAGE_JAPANESE ? "ja-JP" : "en-US");
#else
    wxUILocale::UseDefault();
#endif
    wxTranslations::Set(new wxTranslations());
#else
#ifdef __WXMSW__
    m_locale.Init(language);
#else
    m_locale.Init(); // also creates wxTranslations and loads wxWidgets' own catalog
#endif
#endif // wxCHECK_VERSION(3,2,0)

    // Load translations for the user's preferred language(s). On macOS these are
    // found automatically in the app bundle; elsewhere they're installed in
    // <prefix>/share/locale, relative to the executable's location in <prefix>/bin
    // (this also works when running directly from the build directory).
#if !defined(__WXOSX__)
    wxFileName localeDir(wxStandardPaths::Get().GetExecutablePath());
    localeDir.RemoveLastDir();
    localeDir.AppendDir("share");
    localeDir.AppendDir("locale");
    wxFileTranslationsLoader::AddCatalogLookupPathPrefix(localeDir.GetPath());
#endif // !defined(__WXOSX__)

    wxTranslations* translations = wxTranslations::Get();
    if (translations != nullptr)
    {
#ifdef __WXMSW__
        translations->SetLanguage(language);
#endif
#if wxCHECK_VERSION(3,2,0)
        translations->AddStdCatalog();
#endif // wxCHECK_VERSION(3,2,0)
        translations->AddCatalog("freedv");
    }
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

    lastSelectedLoggingRow = LastSelectedRow::UNSELECTED;
    m_reporters.clear();
    m_reportCounter = 0;
    
    if(!wxApp::OnInit())
    {
        return false;
    }
#if defined(__WXGTK__) && defined(HAS_GTK3)
    SuppressButtonPressFlicker_();
#endif // defined(__WXGTK__) && defined(HAS_GTK3)
    SetVendorName(FREEDV_VENDOR_NAME);
    SetAppName(wxT("FreeDV"));      // not needed, it's the default value
    
#if defined(UNOFFICIAL_RELEASE)
    // Terminate the application if the current date > expiration date
    wxDateTime buildDate(wxInvalidDateTime); // silence UBSan error on some platforms
    wxString::const_iterator iter;
    buildDate.ParseDate(FREEDV_BUILD_DATE, &iter);
    
    auto expireDate = buildDate + EXPIRES_AFTER_TIMEFRAME;
    auto currentDate = wxDateTime::Now();
    
    if (currentDate > expireDate)
    {
        wxMessageBox(_("This version of FreeDV has expired. Please download a new version from freedv.org."), _("Application Expired"));
        return false;
    }
#endif // UNOFFICIAL_RELEASE
    
    // Initialize RADE.
    rade_initialize();
 
    m_rTopWindow = wxRect(0, 0, 0, 0);

     // Create the main application window

    frame = new MainFrame(NULL);
    SetTopWindow(frame);

    frame->Layout();    
    frame->Show();
    g_parent = frame;

    // Begin test execution
    if (testName != "")
    {
        std::thread utThread(std::bind(&MainApp::UnitTest_, this));
        utThread.detach();
    }

#if defined(ENABLE_TEST_AGENT)
    if (guiTestPort > 0)
    {
        testAgent_ = std::make_shared<TestAgent>((int)guiTestPort);
    }
#endif // defined(ENABLE_TEST_AGENT)
    
    return true;
}

//-------------------------------------------------------------------------
// OnExit()
//-------------------------------------------------------------------------
int MainApp::OnExit()
{
    testAgent_ = nullptr;
    return 0;
}

//-------------------------------------------------------------------------
void MainFrame::setMicInputGain_(int gainDb)
{
    gainDb = std::clamp(gainDb, m_sliderMicInputGain->GetMin(), m_sliderMicInputGain->GetMax());
    wxGetApp().appConfiguration.micInputGainDb = gainDb;
    g_micInputGainScale.store(std::pow(10.0f, gainDb / 20.0f), std::memory_order_release);
    m_sliderMicInputGain->SetValue(gainDb);
    m_textMicInputGain->SetLabel(wxString::Format(gainDb > 0 ? "+%d %s" : "%d %s", gainDb, DECIBEL_STR));
}

// loadConfiguration_(): Loads or sets default configuration options.
//-------------------------------------------------------------------------
bool MainFrame::canLogQso_()
{
    return QsoLogDestination().second != 0 || actualCatFrequency_ ||
        wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get();
}

std::pair<std::string, int> MainFrame::QsoLogDestination() const
{
    auto& reporting = wxGetApp().appConfiguration.reportingConfiguration;
    if (reporting.udpReportingEnabled)
        return {reporting.udpReportingHostname.get().Trim(true).Trim(false).ToStdString(),
            reporting.udpReportingPort.get()};

    const auto port = horizonLogUdpPort_.load();
    if (port > 0) return {"127.0.0.1", port};
    return {};
}

std::pair<std::string, int> MainFrame::StationSelectionDestination() const
{
    const auto port = horizonLogUdpPort_.load();
    if (port > 0) return {"127.0.0.1", port};
    return QsoLogDestination();
}

#ifdef __WXMSW__
namespace
{
wxString HorizonLogSettingsDirectory()
{
    wxString root;
    if (!wxGetEnv("LOCALAPPDATA", &root) || root.empty()) return {};
    return root + "\\Horizon Log\\";
}

std::string ReadHorizonLogSettings(const wxString& path)
{
    wxLogNull suppress;
    wxFile file;
    if (!file.Open(path, wxFile::read)) return {};
    const auto length = file.Length();
    if (length <= 0 || length > 1024 * 1024) return {};
    std::string content(static_cast<size_t>(length), '\0');
    return file.Read(content.data(), content.size()) == length ? content : std::string();
}
}
#endif

void MainFrame::ImportHorizonLogSettings()
{
#ifdef __WXMSW__
    RefreshHorizonLogConnection();
    if (!pConfig->ReadBool("/Horizon/LinkHorizonLog", wxGetApp().customConfigFileName.empty())) return;
    const auto root = HorizonLogSettingsDirectory();
    if (root.empty()) return;
    const auto catFile = ReadHorizonLogSettings(root + "cat.json");
    const auto cat = HorizonLogLink::Json::Parse(catFile);
    if (catFile.empty() || cat.Get("Backend").Integer() != 0) return;
    const bool local = cat.Get("StartLocal").Boolean();
    const int port = cat.Get("Port").Integer();
    auto host = local ? std::string("127.0.0.1") : cat.Get("Host").String();
    if (host == "localhost") host = "127.0.0.1";
    if ((!local && !cat.Get("AutoConnect").Boolean()) ||
        !HorizonLogLink::ValidPort(port) || host.empty() ||
        host.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-:") != host.npos)
        return;
    if (host.find(':') != host.npos) host = "[" + host + "]";
    const auto model = HamlibRigController::RigModelToIndex(cat.Get("Model").Integer());
    const auto device = cat.Get("Device").String();
    if (local && model >= 0 && !device.empty())
    {
        horizonLogRigModel_ = wxString::FromUTF8(HamlibRigController::RigIndexToName(model));
        horizonLogSerialDevice_ = wxString::FromUTF8(device);
    }
    horizonLogCatEndpoint_ = wxString::Format("%s:%d", wxString::FromUTF8(host), port);
#endif
}

#ifdef __WXMSW__
namespace
{
std::vector<DWORD> LocalUdpOwners()
{
    DWORD bytes = 0;
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        std::vector<DWORD> buffer((bytes + sizeof(DWORD) - 1) / sizeof(DWORD));
        const auto result = GetExtendedUdpTable(buffer.empty() ? nullptr : buffer.data(),
            &bytes, FALSE, AF_INET, UDP_TABLE_OWNER_PID, 0);
        if (result == ERROR_INSUFFICIENT_BUFFER) continue;
        if (result == NO_ERROR) return buffer;
        break;
    }
    return {};
}

bool IsHorizonLogListener(const std::vector<DWORD>& owners, int port)
{
    if (owners.empty()) return false;
    const auto* table = reinterpret_cast<const MIB_UDPTABLE_OWNER_PID*>(owners.data());
    bool found = false;
    for (DWORD i = 0; i < table->dwNumEntries; ++i)
    {
        const auto& entry = table->table[i];
        if (ntohs(static_cast<u_short>(entry.dwLocalPort)) != port ||
            (entry.dwLocalAddr != INADDR_ANY && entry.dwLocalAddr != htonl(INADDR_LOOPBACK))) continue;
        const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.dwOwningPid);
        if (!process) return false;
        wchar_t path[32768];
        DWORD size = static_cast<DWORD>(std::size(path));
        const auto queried = QueryFullProcessImageNameW(process, 0, path, &size);
        CloseHandle(process);
        if (!queried) return false;
        const auto name = wxFileName(wxString(path, size)).GetFullName();
        if (name.CmpNoCase("Horizon Log.exe") && name.CmpNoCase("HorizonLog.exe")) return false;
        found = true;
    }
    return found;
}
}
#endif

void MainFrame::RefreshHorizonLogConnection()
{
#ifdef __WXMSW__
    horizonLogLastCheck_ = std::chrono::steady_clock::now();
    horizonLogHasUdpInput_ = false;
    const auto root = HorizonLogSettingsDirectory();
    if (root.empty() || !pConfig->ReadBool("/Horizon/LinkHorizonLog", wxGetApp().customConfigFileName.empty()))
    {
        horizonLogUdpPort_ = 0;
        return;
    }

    std::vector<DWORD> owners;
    const auto listening = [&owners](int port) {
        if (owners.empty()) owners = LocalUdpOwners();
        return IsHorizonLogListener(owners, port);
    };
    const auto path = root + "connexions-udp.json";
    int port = 0;
    if (wxFileExists(path))
    {
        const auto data = ReadHorizonLogSettings(path);
        port = HorizonLogLink::UdpPort(HorizonLogLink::Json::Parse(data),
            wxGetApp().appConfiguration.reportingConfiguration.udpReportingPort,
            listening, horizonLogHasUdpInput_);
    }
    else
    {
        const auto data = ReadHorizonLogSettings(root + "journal.json");
        const auto journal = HorizonLogLink::Json::Parse(data);
        const auto candidate = journal.Get("UdpPort").Integer();
        horizonLogHasUdpInput_ = journal.Get("UdpEnabled").Boolean() &&
            !journal.Get("RawAdif").Boolean() && HorizonLogLink::ValidPort(candidate);
        if (horizonLogHasUdpInput_ && listening(candidate)) port = candidate;
    }
    horizonLogUdpPort_ = port;
#endif
}

void MainFrame::ShowHorizonLogStatus()
{
#ifdef __WXMSW__
    RefreshHorizonLogConnection();
    auto& app = wxGetApp();
    const auto rig = app.rigFrequencyController;
    const bool automatic = pConfig->ReadBool("/Horizon/LinkHorizonLog", app.customConfigFileName.empty());
    wxString status = automatic ? _("Automatic connection enabled") : _("Automatic connection disabled");
    const auto udpPort = horizonLogUdpPort_.load();
    if (udpPort > 0)
    {
        status += wxString::Format(_("\nHorizon LOG is listening at 127.0.0.1:%d"), udpPort);
        status += _("\nClick a station in FreeDV Reporter to fill an empty Radio Desk in Horizon LOG.");
        status += _("\nUse the same station callsign in both applications.");
    }
    else if (automatic)
    {
        status += horizonLogHasUdpInput_ ? _("\nWaiting for Horizon LOG to open its configured UDP listener.")
            : _("\nEnable a WSJT-X local input in Horizon LOG > Configuration > UDP Connections.");
    }
    if (horizonLogCatEndpoint_.empty())
        status += _("\nNo shared CAT endpoint imported");
    else
    {
        status += "\n" + _("Shared CAT endpoint") + "   " + horizonLogCatEndpoint_;
        status += rig && rig->isConnected() ? _("\nCAT connected") : _("\nCAT currently disconnected");
    }
    if (!horizonLogRigModel_.empty()) status += "\n" + _("Rig model") + "   " + horizonLogRigModel_;
    if (!horizonLogSerialDevice_.empty()) status += "\n" + _("Serial device") + "   " + horizonLogSerialDevice_;
    wxDialog dialog(this, wxID_ANY, _("Horizon LOG link"));
    auto* layout = new wxBoxSizer(wxVERTICAL);
    layout->Add(new wxStaticText(&dialog, wxID_ANY, status), 0, wxALL, FromDIP(14));
    layout->Add(dialog.CreateStdDialogButtonSizer(wxOK), 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(14));
    dialog.SetSizerAndFit(layout);
    dialog.CentreOnParent();
    dialog.ShowModal();
#endif
}

void MainFrame::setPlotLayout_(wxWindow* lowerPlot)
{
    auto* book = m_auiNbookCtrl;
    const wxWindowUpdateLocker lock(book);

    // Reuse the plot windows; their histories and tuning callbacks stay attached.
    // Restoring the original order keeps all plots discoverable in the single view.
    wxAuiTabCtrl* waterfallTabs = nullptr;
    int tabPosition = wxNOT_FOUND;
    book->FindTab(m_panelWaterfall, &waterfallTabs, &tabPosition);
    if (waterfallTabs && waterfallTabs->GetPageCount() != book->GetPageCount())
    {
#if wxCHECK_VERSION(3, 3, 4)
        book->UnsplitAll();
#else
        std::vector<std::pair<wxWindow*, wxString>> pages;
        for (size_t i = 0; i < book->GetPageCount(); ++i)
            pages.emplace_back(book->GetPage(i), book->GetPageText(i));
        for (size_t i = pages.size(); i > 0; --i)
            book->RemovePage(i - 1);
        for (const auto& [page, title] : pages)
            book->AddPage(page, title, false, wxNullBitmap);
#endif
    }

    if (lowerPlot)
    {
        const int lower = book->GetPageIndex(lowerPlot);
        if (lower != wxNOT_FOUND)
            book->Split(lower, wxBOTTOM);
    }
    const int upper = book->GetPageIndex(m_panelWaterfall);
    if (upper != wxNOT_FOUND)
        book->ChangeSelection(upper);
    book->Refresh();
}

void MainFrame::showPlotLayoutMenu_()
{
    wxMenu menu;
    auto addLayout = [this, &menu](const wxString& label, wxWindow* lowerPlot)
    {
        auto* item = menu.Append(wxID_ANY, label);
        menu.Bind(wxEVT_MENU, [this, lowerPlot](wxCommandEvent&)
        {
            setPlotLayout_(lowerPlot);
            pConfig->Write("/Horizon/LowerPlot", lowerPlot ? lowerPlot->GetName() : wxString("single"));
            pConfig->Flush();
        }, item->GetId());
    };

    addLayout(_("Single view"), nullptr);
    menu.AppendSeparator();
    for (size_t i = 0; i < m_auiNbookCtrl->GetPageCount(); ++i)
    {
        auto* plot = m_auiNbookCtrl->GetPage(i);
        if (plot != m_panelWaterfall)
            addLayout(wxString::Format(_("Waterfall + %s"), m_auiNbookCtrl->GetPageText(i)), plot);
    }
    ShowPopupMenu(m_plotLayoutButton, &menu, wxPoint(0, m_plotLayoutButton->GetSize().y));
}

void MainFrame::loadConfiguration_()
{
    wxGetApp().appConfiguration.load(pConfig);
    ImportHorizonLogSettings();
    
    // restore frame position and size
    int x = wxGetApp().appConfiguration.mainWindowLeft;
    int y = wxGetApp().appConfiguration.mainWindowTop;
    int w = wxGetApp().appConfiguration.mainWindowWidth;
    int h = wxGetApp().appConfiguration.mainWindowHeight;

    // sanitise frame position as a first pass at Win32 registry bug

    if (x < 0 || x > 2048) x = 20;
    if (y < 0 || y > 2048) y = 20;
    // (Nor anything too small to be of use: macOS, unlike Linux's window
    // managers, makes the window as small as it's asked to.) The default,
    // for when none has been saved, and that limit are scaled to suit the
    // display: on Windows, sizes are in the screen's own pixels, and 800 of
    // those at 200% are only as wide as 400 elsewhere, leaving no room for
    // the plots beside everything else. (wxWidgets 3.0, which only Linux
    // builds use, has no FromDIP(), and needs none there.)
#if wxCHECK_VERSION(3,1,0)
    wxSize defaultSize = FromDIP(wxSize(800, 780));
    wxSize smallestSize = FromDIP(wxSize(300, 200));
#else
    wxSize defaultSize(800, 780);
    wxSize smallestSize(300, 200);
#endif // wxCHECK_VERSION(3,1,0)
    if (w < smallestSize.GetWidth() || w > 2048) w = defaultSize.GetWidth();
    if (h < smallestSize.GetHeight() || h > 2048) h = defaultSize.GetHeight();
    
    wxSize size = GetMinSize();

    if (w < size.GetWidth()) w = size.GetWidth();
    if (h < size.GetHeight()) h = size.GetHeight();

    RestoreWindowPosition(this, x, y);

    // XXX - with really short windows, wxWidgets sometimes doesn't size
    // the components properly until the user resizes the window (even if only
    // by a pixel or two). As a really hacky workaround, we emulate this behavior
    // when restoring window sizing. These resize events also happen after configuration
    // is restored but I'm not sure this is necessary.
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
    
    // Load AGC state
    g_agcEnabled.store(wxGetApp().appConfiguration.filterConfiguration.agcEnabled, std::memory_order_release);
    if (wxGetApp().appConfiguration.filterConfiguration.agcEnabled)
    {
        // Mic level should be reset to 0 if AGC is enabled.
        wxGetApp().appConfiguration.filterConfiguration.micInChannel.volInDB = 0;
    }

    // Load noise reduction state
    g_noiseReductionEnabled.store(wxGetApp().appConfiguration.filterConfiguration.noiseReductionEnable, std::memory_order_release);
    
    // Load TX/VK monitor state
    g_monitorTxAudio.store(wxGetApp().appConfiguration.monitorTxAudio, std::memory_order_release);
    g_monitorVoiceKeyerAudio.store(wxGetApp().appConfiguration.monitorVoiceKeyerAudio, std::memory_order_release);
    g_monitorTxAudioVol.store(wxGetApp().appConfiguration.monitorTxAudioVol, std::memory_order_release);
    g_monitorVoiceKeyerAudioVol.store(wxGetApp().appConfiguration.monitorVoiceKeyerAudioVol, std::memory_order_release);
    
    // Load BW expander state
    g_bwExpandEnabled.store(wxGetApp().appConfiguration.filterConfiguration.bwExpandEnabled, std::memory_order_release);
    
    g_txLevel = std::clamp(wxGetApp().appConfiguration.transmitLevel.get(), TX_ATTENUATION_MIN, TX_ATTENUATION_MAX);
    float dbLoss = g_txLevel / 10.0;
    float scaleFactor = exp(dbLoss/20.0 * log(10.0));
    g_txLevelScale.store(scaleFactor, std::memory_order_release);
    setMicInputGain_(wxGetApp().appConfiguration.micInputGainDb.get());

    g_tuneLevel = std::clamp(wxGetApp().appConfiguration.tuneLevel.get(), TX_ATTENUATION_MIN, TX_ATTENUATION_MAX);
    dbLoss = g_tuneLevel / 10.0;
    scaleFactor = exp(dbLoss/20.0 * log(10.0));
    g_tuneLevelScale.store(scaleFactor, std::memory_order_release);
    syncTxDriveControls_();

#ifdef WIN32
    if (!radioMonitorButton_)
    {
        radioMonitorButton_ = new wxButton(micSpeakerBox, wxID_ANY, _("Radio monitor"), 
            wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        radioMonitorButton_->SetName("main.radioMonitor");
        radioMonitorButton_->SetToolTip(_("Toggle Windows Listen to this device for the configured radio input."));
        auto monitorFont = radioMonitorButton_->GetFont().Bold();
        monitorFont.SetPointSize(monitorFont.GetPointSize() + 1);
        radioMonitorButton_->SetFont(monitorFont);
        radioMonitorButton_->SetMinSize(FromDIP(wxSize(-1, 38)));
        micSpeakerBox->Content()->Add(radioMonitorButton_, 0, wxEXPAND | wxALL, FromDIP(1));
        radioMonitorButton_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { toggleRadioMonitor_(); });
        // A journal left by an interrupted session carries the exact endpoint and original state.
        radioMonitorRecoveryPending_ = !restoreRadioMonitor_();
        if (radioMonitorRecoveryPending_)
            log_warn("Windows radio monitor recovery is pending.");
        Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& event) {
            if (event.GetActive())
            {
                if (radioMonitorRecoveryPending_)
                    radioMonitorRecoveryPending_ = !restoreRadioMonitor_();
                updateRadioMonitor_();
            }
            event.Skip();
        });
    }
    updateRadioMonitor_();
#endif
    m_sliderMicSpkrLevel->SetValue(wxGetApp().appConfiguration.filterConfiguration.spkOutChannel.volInDB * 10);
    wxString fmtString = wxString::Format(MIC_SPKR_LEVEL_FORMAT_STR, wxNumberFormatter::ToString((double)wxGetApp().appConfiguration.filterConfiguration.spkOutChannel.volInDB, 1), DECIBEL_STR);
    m_txtMicSpkrLevelNum->SetLabel(fmtString);

    // Adjust frequency entry labels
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
    
    // PTT -------------------------------------------------------------------
    
    // Note: we're no longer using RigName but we need to bring over the old data
    // for backwards compatibility.    
    if (wxGetApp().appConfiguration.rigControlConfiguration.hamlibRigName == wxT(""))
    {
        wxGetApp().m_intHamlibRig = pConfig->ReadLong("/Hamlib/RigName", -1);
        if (wxGetApp().m_intHamlibRig >= 0)
        {
            wxGetApp().appConfiguration.rigControlConfiguration.hamlibRigName = HamlibRigController::RigIndexToName(wxGetApp().m_intHamlibRig);
        }
    }
    else
    {
        wxGetApp().m_intHamlibRig = HamlibRigController::RigNameToIndex(std::string(wxGetApp().appConfiguration.rigControlConfiguration.hamlibRigName->ToUTF8()));
    }
    
    // -----------------------------------------------------------------------
    if (wxGetApp().appConfiguration.debugVerbose)
    {
        ulog_set_level(LOG_TRACE);
    }
    else
    {
        ulog_set_level(LOG_INFO);
    }
    g_freedv_verbose = wxGetApp().appConfiguration.apiVerbose;

    wxGetApp().m_tone = 0;
    wxGetApp().m_tone_freq_hz = 1000;
    wxGetApp().m_tone_amplitude = 500;
    
    // General reporting parameters

    // wxString::Format() doesn't respect locale but C++ iomanip should. Use the latter instead.
    if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency > 0)
    {
        double freqFactor = 1000.0;
        
        if (!wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
        {
            freqFactor *= 1000.0;
        }
        
        double freq =  ((double)wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency) / freqFactor;

        wxString sVal;
        if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
        {
            sVal = wxNumberFormatter::ToString(freq, 3);
        }
        else
        {
            sVal = wxNumberFormatter::ToString(freq, 6);
        }
        m_cboReportFrequency->ChangeValue(sVal);
    }

    m_textBits->SetLabel(BITS_UNK_LABEL);
    m_textErrors->SetLabel(ERRS_UNK_LABEL);
    m_textBER->SetLabel(BER_UNK_LABEL);
    m_textFreqOffset->SetLabel(FRQ_OFF_UNK_LABEL);
    m_textSyncMetric->SetLabel(SYNC_UNK_LABEL);
    m_textCodec2Var->SetLabel(VAR_UNK_LABEL);
    m_textClockOffset->SetLabel(CLK_OFF_UNK_LABEL);
    
    pConfig->SetPath(wxT("/"));
    
    m_togBtnAnalog->Disable();
    m_btnTogPTT->Disable();

    // SNR settings

    m_ckboxSNR->SetValue(wxGetApp().appConfiguration.snrSlow);
    setsnrBeta(wxGetApp().appConfiguration.snrSlow);
    
    // Show/hide frequency box based on CAT control status
    m_freqBox->Show(isFrequencyControlEnabled_());

    restoreCallsignListFromCsv_();
    m_logQSO->Enable(canLogQso_());

    updateReceivedCallsignControls_();

    // Ensure that sound card count is correct. Otherwise the Audio Options won't show
    // the correct devices prior to start.
    bool hasSoundCard1InDevice = wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName != "none";
    bool hasSoundCard1OutDevice = wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName != "none";
    bool hasSoundCard2InDevice = wxGetApp().appConfiguration.audioConfiguration.soundCard2In.deviceName != "none";
    bool hasSoundCard2OutDevice = wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.deviceName != "none";
    
    g_nSoundCards.store(0, std::memory_order_release);
    if (hasSoundCard1InDevice && hasSoundCard1OutDevice) {
        g_nSoundCards.store(1, std::memory_order_release);
        if (hasSoundCard2InDevice && hasSoundCard2OutDevice)
            g_nSoundCards.store(2, std::memory_order_release);
    }
    
    // Update the reporting list as needed.
    updateReportingFreqList_();
    
    // Relayout window so that the changes can take effect.
    m_panel->Layout();
    
    // Load default voice keyer file as current.
    if (wxGetApp().appConfiguration.voiceKeyerWaveFile != "")
    {
        wxFileName fullVKPath(wxGetApp().appConfiguration.voiceKeyerWaveFilePath, wxGetApp().appConfiguration.voiceKeyerWaveFile);
        vkFileName_ = fullVKPath.GetFullPath().mb_str();
        vkFileCache_.preload(vkFileName_);
        
        
        wxString fileNameWithoutExt;
        wxFileName::SplitPath(wxGetApp().appConfiguration.voiceKeyerWaveFile, nullptr, &fileNameWithoutExt, nullptr);
    }
    else
    {
        vkFileName_ = "";
    }
    
    // Cache this now rather than re-reading the live config value at exit time: the
    // checkbox can be toggled mid-session without reloading/reapplying a layout (that
    // only happens here, at startup), so exit-time save must be gated on the same
    // flag value the load decision above used, not whatever it's since been changed to.
    tabLayoutPersistenceEnabledAtStartup_ = wxGetApp().appConfiguration.experimentalFeatures;
    if (tabLayoutPersistenceEnabledAtStartup_ && wxGetApp().appConfiguration.tabLayout != "")
    {
#if wxCHECK_VERSION(3, 3, 0)
        TabLayoutDeserializer deserializer(wxGetApp().appConfiguration.tabLayout);
        m_auiNbookCtrl->LoadLayout("notebook", deserializer);
#else
        ((TabFreeAuiNotebook*)m_auiNbookCtrl)->LoadPerspective(wxGetApp().appConfiguration.tabLayout);
#endif // wxCHECK_VERSION(3, 3, 0)
        const_cast<wxAuiManager&>(m_auiNbookCtrl->GetAuiManager()).Update();

        // Select previous active tab.
        const int selected = wxGetApp().appConfiguration.currentNotebookTab;
        if (selected >= 0 && static_cast<size_t>(selected) < m_auiNbookCtrl->GetPageCount())
            m_auiNbookCtrl->ChangeSelection(selected);
    }
    
    // Waiting for the restored window size gives the split its intended height.
    CallAfter([this]()
    {
        const auto lowerPlotName = pConfig->Read("/Horizon/LowerPlot", wxString());
        if (lowerPlotName == "single")
            setPlotLayout_(nullptr);
        else if (!lowerPlotName.empty())
        {
            for (size_t i = 0; i < m_auiNbookCtrl->GetPageCount(); ++i)
            {
                auto* plot = m_auiNbookCtrl->GetPage(i);
                if (plot != m_panelWaterfall && plot->GetName() == lowerPlotName)
                {
                    setPlotLayout_(plot);
                    break;
                }
            }
        }
    });

    statsPane->Show(wxGetApp().appConfiguration.showDecodeStats);

    // Initialize FreeDV Reporter as required
    CallAfter(&MainFrame::initializeFreeDVReporter_);
    
}

#ifdef WIN32
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>

namespace
{
struct ReleaseAudioCom
{
    void operator()(IUnknown* object) const { if (object) object->Release(); }
};

template<typename Interface>
using AudioComPtr = std::unique_ptr<Interface, ReleaseAudioCom>;

// Endpoint property used by the Windows Recording > Listen panel.
const PROPERTYKEY listenToDevice = {
    {0x24dbb0fc, 0x9311, 0x4b3d, {0x9c, 0xf0, 0x18, 0xff, 0x15, 0x56, 0x39, 0xd4}}, 1};

wxString monitorJournalPath()
{
    const auto& app = wxGetApp();
    if (!app.customConfigFileName.empty())
        return wxFileName(app.defaultConfigFilePath, app.customConfigFileName + ".monitor-recovery").GetFullPath();
    wxString local;
    if (!wxGetEnv("LOCALAPPDATA", &local) || local.empty()) return {};
    const auto dir = wxFileName::DirName(local + "\\Horizon FREEDV");
    if (!dir.DirExists() && !dir.Mkdir(wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) return {};
    return wxFileName(dir.GetPath(), "monitor-recovery.txt").GetFullPath();
}

struct MonitorRestoreState
{
    wxString id;
    bool enabled = false;
    bool valid = true;
};

MonitorRestoreState readMonitorJournal()
{
    const auto path = monitorJournalPath();
    if (path.empty()) return {{}, false, false};
    if (!wxFileExists(path))
        return {pConfig->Read(MonitorEndpointKey, wxString()),
            pConfig->ReadBool(MonitorOriginalStateKey, false)};
    wxFile file(path);
    wxString data;
    if (!file.IsOpened() || file.Length() < 3 || file.Length() > 2048 ||
        !file.ReadAll(&data, wxConvUTF8) || (data.Left(2) != "0\n" && data.Left(2) != "1\n"))
        return {{}, false, false};
    return {data.Mid(2), data[0] == '1'};
}

bool writeMonitorJournal(const wxString& id, bool enabled)
{
    const auto path = monitorJournalPath();
    if (path.empty()) return false;
    wxTempFile file(path);
    return file.IsOpened() && file.Write((enabled ? wxString("1\n") : wxString("0\n")) + id, wxConvUTF8)
        && file.Flush() && file.Commit();
}

bool clearMonitorJournal()
{
    // Retire the legacy marker before deleting the independent durable record.
    pConfig->DeleteEntry(MonitorEndpointKey);
    pConfig->DeleteEntry(MonitorOriginalStateKey);
    if (!pConfig->Flush()) return false;
    const auto path = monitorJournalPath();
    return !path.empty() && (!wxFileExists(path) || wxRemoveFile(path));
}

bool accessRadioMonitor(const wxString& name, wxString& id, bool& enabled, const bool* desired)
{
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com) && com != RPC_E_CHANGED_MODE)
        return false;
    struct Apartment
    {
        HRESULT result;
        ~Apartment() { if (SUCCEEDED(result)) CoUninitialize(); }
    } apartment{com};

    IMMDeviceEnumerator* rawEnumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&rawEnumerator))))
        return false;
    AudioComPtr<IMMDeviceEnumerator> enumerator(rawEnumerator);
    AudioComPtr<IMMDevice> device;

    if (!id.empty())
    {
        IMMDevice* rawDevice = nullptr;
        if (FAILED(enumerator->GetDevice(id.wc_str(), &rawDevice)))
            return false;
        device.reset(rawDevice);
    }
    else
    {
        IMMDeviceCollection* rawCollection = nullptr;
        if (FAILED(enumerator->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &rawCollection)))
            return false;
        AudioComPtr<IMMDeviceCollection> collection(rawCollection);
        UINT count = 0;
        if (FAILED(collection->GetCount(&count)))
            return false;
        for (UINT index = 0; index < count; ++index)
        {
            IMMDevice* rawDevice = nullptr;
            if (FAILED(collection->Item(index, &rawDevice))) continue;
            AudioComPtr<IMMDevice> candidate(rawDevice);
            IPropertyStore* rawProperties = nullptr;
            if (FAILED(candidate->OpenPropertyStore(STGM_READ, &rawProperties))) continue;
            AudioComPtr<IPropertyStore> properties(rawProperties);
            PROPVARIANT value{};
            const bool match = SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) &&
                value.vt == VT_LPWSTR && value.pwszVal && name.IsSameAs(wxString(value.pwszVal), false);
            PropVariantClear(&value);
            if (!match) continue;
            if (device) return false; // Identical names do not identify a unique input.
            device = std::move(candidate);
        }
        if (!device) return false;
    }

    IPropertyStore* rawProperties = nullptr;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &rawProperties)))
        return false;
    AudioComPtr<IPropertyStore> properties(rawProperties);
    PROPVARIANT previous{};
    const auto read = properties->GetValue(listenToDevice, &previous);
    const bool supported = SUCCEEDED(read) && (previous.vt == VT_BOOL || previous.vt == VT_EMPTY);
    enabled = previous.vt == VT_BOOL && previous.boolVal == VARIANT_TRUE;
    PropVariantClear(&previous);
    if (!supported) return false;
    LPWSTR rawId = nullptr;
    if (FAILED(device->GetId(&rawId))) return false;
    id = wxString(rawId);
    CoTaskMemFree(rawId);
    if (!desired || enabled == *desired)
        return true;

    rawProperties = nullptr;
    if (FAILED(device->OpenPropertyStore(STGM_READWRITE, &rawProperties)))
        return false;
    properties.reset(rawProperties);
    PROPVARIANT value{};
    value.vt = VT_BOOL;
    value.boolVal = *desired ? VARIANT_TRUE : VARIANT_FALSE;
    if (FAILED(properties->SetValue(listenToDevice, value)) || FAILED(properties->Commit()))
        return false;

    properties.reset();
    return accessRadioMonitor({}, id, enabled) && enabled == *desired;
}
}

bool MainFrame::restoreRadioMonitor_()
{
    auto saved = readMonitorJournal();
    if (!saved.valid) return false;
    if (saved.id.empty()) return true;

    bool enabled = false;
    return accessRadioMonitor({}, saved.id, enabled, &saved.enabled) && clearMonitorJournal();
}

void MainFrame::updateRadioMonitor_()
{
    const auto name = wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName.get();
    wxString id;
    bool enabled = false;
    const bool available = accessRadioMonitor(name, id, enabled);
    const auto label = radioMonitorRecoveryPending_ ? _("Monitor recovery pending") :
        !available ? _("Radio monitor unavailable") :
        enabled ? _("Radio monitor ON") : _("Radio monitor OFF");
    if (radioMonitorButton_->GetLabel() != label)
    {
        radioMonitorButton_->SetLabel(label);
        const bool stateKnown = available && !radioMonitorRecoveryPending_;
        radioMonitorButton_->SetBackgroundColour(!stateKnown ? HorizonPalette::Well :
            enabled ? HorizonPalette::ActiveControl : HorizonPalette::Selected);
        radioMonitorButton_->SetForegroundColour(stateKnown ? HorizonPalette::Banner : HorizonPalette::Waiting);
        radioMonitorButton_->Refresh();
        micSpeakerBox->Layout();
    }
}

void MainFrame::toggleRadioMonitor_()
{
    const auto name = wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName.get();
    wxString id;
    bool enabled = false;
    const bool found = accessRadioMonitor(name, id, enabled);
    const auto saved = readMonitorJournal();
    if (found && saved.valid && (saved.id.empty() || saved.id == id || restoreRadioMonitor_()))
    {
        const bool original = saved.id == id ? saved.enabled : enabled;
        const bool desired = !enabled;
        if (writeMonitorJournal(id, original) && accessRadioMonitor({}, id, enabled, &desired))
        {
            if (enabled == original) clearMonitorJournal();
            radioMonitorRecoveryPending_ = false;
            updateRadioMonitor_();
            return;
        }
    }
    updateRadioMonitor_();
    wxMessageBox(_("Windows could not change or recover monitoring for the configured radio input. Check Listen to this device in the Windows Sound control panel."),
        _("Radio monitor"), wxOK | wxICON_INFORMATION, this);
}
#endif

bool MainFrame::CanChangeModemMode() const
{
    return m_togBtnOnOff->IsEnabled() && !terminating_ && !modemTransition_ &&
        !IsRadioTransmitting() && !txChangeoverOccurring_ && !m_btnTogTune->GetValue();
}

const char* MainFrame::SelectedModemMode() const
{
    const auto& requested = wxGetApp().appConfiguration.modemMode.get();
#ifdef HORIZON_NBTV
    if (requested == wxString::FromAscii(VoiceImage::Mode) && VoiceImage::available())
        return VoiceImage::Mode;
#endif
    for (const auto* mode : FreeDVInterface::Modes)
        if (requested == wxString::FromAscii(mode))
            return mode;
    return FreeDVInterface::Modes[0];
}

void MainFrame::updateReceivedCallsignControls_()
{
    m_cboLastReportedCallsigns->Enable(m_lastReportedCallsignListView->GetItemCount() > 0);
}

void MainFrame::SelectModemMode(const char* mode)
{
    if (!CanChangeModemMode() || std::strcmp(mode, SelectedModemMode()) == 0)
        return;
    if (m_RxRunning.load(std::memory_order_acquire))
    {
        pendingModemMode_ = wxString::FromAscii(mode);
        wxCommandEvent event;
        OnTogBtnOnOff(event);
        return;
    }
#ifdef HORIZON_NBTV
    if (strcmp(mode, VoiceImage::Mode) == 0)
    {
        if (!VoiceImage::available()) return;
        if (g_analog.load(std::memory_order_acquire))
        {
            wxCommandEvent event;
            OnTogBtnAnalogClick(event);
        }
    }
    else
        VoiceImage::clear();
#endif
    auto& configuration = wxGetApp().appConfiguration;
    RadioText::modem.clear();
    bannerReceivedCallsign_.clear();
    const auto frequencyEntry = m_cboReportFrequency->GetValue();
    configuration.modemMode = wxString::FromAscii(mode);
    updateReportingFreqList_();
    m_reportFrequencyList->SetStringValue(frequencyEntry);
    m_cboReportFrequency->ChangeValue(frequencyEntry);
    configuration.save(pConfig);
    pConfig->Flush();
    m_textCurrentDecodeMode->SetLabel(wxString::Format(MODE_FORMAT_STR, mode));
    updateReceivedCallsignControls_();
    m_panel->Layout();
}

wxString MainFrame::GetBaseWindowTitle()
{
    return wxT("Horizon FREEDV " HORIZON_DISPLAY_VERSION);
}

//-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=--=-=-=-=
// Class MainFrame(wxFrame* pa->ent) : TopFrame(parent)
//-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=--=-=-=-=
MainFrame::MainFrame(wxWindow *parent) : TopFrame(parent, wxID_ANY, GetBaseWindowTitle()),

    // Create needed strings in advance so we don't need to continually 
    // reallocate memory every time through OnTimer() below. We prioritize
    // the strings that are used when RADE is selected as this mode is not
    // fully optimized for real-time use yet (i.e. it dynamically allocates
    // memory while processing audio).
    SNR_FORMAT_STR("%ddB"),
    // TRANSLATORS: %s is the name of the FreeDV mode (e.g. RADEV1, 700D).
    MODE_FORMAT_STR(_("Mode: %s")),
    MODE_RADE_FORMAT_STR(wxString::Format(MODE_FORMAT_STR, "RADEV1")),
    NO_SNR_LABEL("--"),
    EMPTY_STR(""),
    // TRANSLATORS: Shown in the Sync box on the main window.
    // TRANSLATORS: "unk" = unknown. The labels in the Stats box are abbreviated to save space.
    BITS_UNK_LABEL(_("Bits: unk")),
    ERRS_UNK_LABEL(_("Errs: unk")),
    BER_UNK_LABEL(_("BER: unk")),
    FRQ_OFF_UNK_LABEL(_("FrqOff: unk")),
    SYNC_UNK_LABEL(_("Sync: unk")),
    VAR_UNK_LABEL(_("Var: unk")),
    CLK_OFF_UNK_LABEL(_("ClkOff: unk")),
    MIC_SPKR_LEVEL_FORMAT_STR("%s%s"),
    DECIBEL_STR("dB"),
    CURRENT_TIME_FORMAT_STR("%s %s"),
    SNR_FORMAT_STR_NO_DB("%0.1f"),
    CALLSIGN_FORMAT_RGX("(([A-Za-z0-9]+/)?[A-Za-z0-9]{1,3}[0-9][A-Za-z0-9]*[A-Za-z](/[A-Za-z0-9]+)?)"),
    BITS_FMT(_("Bits: %d")),
    ERRS_FMT(_("Errs: %d")),
    BER_FMT(_("BER: %4.3f")),
    RESYNC_FMT(_("Resyncs: %d")),
    FRQ_OFF_FMT(_("FrqOff: %3.1f")),
    SYNC_FMT(_("Sync: %3.2f")),
    VAR_FMT(_("Var: %4.1f")),
    CLK_OFF_FMT(_("ClkOff: %+-d"))
{
    SetThreadName("GUI");

    terminating_ = false;
    closingReporterDialog_ = false;
    hamDvReportingEnabled_ = pConfig->ReadBool(HamDv::ReportKey, false);
    realigned_ = false;
    syncState_ = false;
    tabLayoutPersistenceEnabledAtStartup_ = false;
    txChangeoverOccurring_ = false;

    // Add config file name to title bar if provided at the command line.
    if (wxGetApp().customConfigFileName != "")
    {
        SetTitle(wxString::Format("%s (%s)", GetBaseWindowTitle(), wxGetApp().customConfigFileName));
    }
    
#if defined(UNOFFICIAL_RELEASE)
    wxDateTime buildDate(wxInvalidDateTime); // silence UBSan warning on some platforms
    wxString::const_iterator iter;
    buildDate.ParseDate(FREEDV_BUILD_DATE, &iter);
    
    auto expireDate = buildDate + EXPIRES_AFTER_TIMEFRAME;
    auto currentTitle = GetTitle();
    
    currentTitle += wxString::Format(_(" [Expires %s]"), expireDate.FormatDate());
    SetTitle(currentTitle);
#endif // defined(UNOFFICIAL_RELEASE)
    
    m_reporterDialog = nullptr;
    m_filterDialog = nullptr;
    optionsDlg = nullptr;

    // Initialize panel pointers to null before creation since "page changed" 
    // events fire as we're adding these (and we compare against these pointers
    // inside the handler).
    m_panelSpectrum = nullptr;
    m_panelWaterfall = nullptr;
    m_panelSpeechIn = nullptr;
    m_panelSpeechOut = nullptr;
    m_panelDemodIn = nullptr;
    m_panelSNR = nullptr;

    lastBand_ = BAND_OTHER;
    
    tools->AppendSeparator();
    wxMenuItem* m_menuItemToolsConfigDelete;
    m_menuItemToolsConfigDelete = new wxMenuItem(tools, wxID_ANY, wxString(_("&Restore defaults")) , _("Delete config file/keys and restore defaults"), wxITEM_NORMAL);
    this->Connect(m_menuItemToolsConfigDelete->GetId(), wxEVT_COMMAND_MENU_SELECTED, wxCommandEventHandler(MainFrame::OnDeleteConfig));
    this->Connect(m_menuItemToolsConfigDelete->GetId(), wxEVT_UPDATE_UI, wxUpdateUIEventHandler(MainFrame::OnDeleteConfigUI));

    tools->Append(m_menuItemToolsConfigDelete);
    auto* findCallsign = tools->Append(wxID_ANY, _("Find callsign\tCtrl+F"));
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (m_reporterDialog) m_reporterDialog->OpenCallsignSearch();
    }, findCallsign->GetId());
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& event) {
        if (m_reporterDialog && event.GetKeyCode() == WXK_ESCAPE &&
            m_reporterDialog->CloseCallsignSearch()) return;
        if (m_reporterDialog && event.ControlDown() && !event.AltDown() &&
            !event.ShiftDown() && event.GetKeyCode() == 'F')
        {
            m_reporterDialog->OpenCallsignSearch();
            return;
        }
        event.Skip();
    });
    auto* rxDiagnostic = tools->Append(wxID_ANY, _("RX diagnostics..."));
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        wxDialog dialog(this, wxID_ANY, _("RX diagnostics"));
        auto* sizer = new wxBoxSizer(wxVERTICAL);
        auto* status = new wxStaticText(&dialog, wxID_ANY, rxDiagnostic_, wxDefaultPosition,
            dialog.FromDIP(wxSize(470, 110)), wxST_NO_AUTORESIZE);
        sizer->Add(status, 1, wxEXPAND | wxALL, dialog.FromDIP(12));
        sizer->Add(dialog.CreateButtonSizer(wxOK), 0, wxEXPAND | wxALL, dialog.FromDIP(8));
        dialog.SetSizerAndFit(sizer);
        wxTimer timer(&dialog);
        dialog.Bind(wxEVT_TIMER, [this, status](wxTimerEvent&) {
            if (status->GetLabel() != rxDiagnostic_) status->SetLabel(rxDiagnostic_);
        }, timer.GetId());
        timer.Start(250);
        dialog.ShowModal();
    }, rxDiagnostic->GetId());
    
    // Add Waterfall Plot window
    m_panelWaterfall = new PlotWaterfall(m_auiNbookCtrl, g_avmag_waterfall, false, 0);
    m_panelWaterfall->SetToolTip(_("Double click to tune, middle click to re-center"));
    m_auiNbookCtrl->AddPage(m_panelWaterfall, _("Waterfall"), true, wxNullBitmap);

    // Add Spectrum Plot window
    m_panelSpectrum = new PlotSpectrum(m_auiNbookCtrl, g_avmag_spectrum,
                                       MODEM_STATS_NSPEC*((float)MAX_F_HZ/MODEM_STATS_MAX_F_HZ));
    m_panelSpectrum->SetToolTip(_("Double click to tune, middle click to re-center"));    
    m_auiNbookCtrl->AddPage(m_panelSpectrum, _("Spectrum"), false, wxNullBitmap);

    // Add Demod Input window
    m_panelDemodIn = new PlotScalar(m_auiNbookCtrl, WAVEFORM_PLOT_TIME, 1.0/WAVEFORM_PLOT_FS, -1, 1, 1, 0.2, "%2.1f", 0);
    m_auiNbookCtrl->AddPage(m_panelDemodIn, _("Frm Radio"), false, wxNullBitmap);

    // Add Speech Input window
    m_panelSpeechIn = new PlotScalar(m_auiNbookCtrl, WAVEFORM_PLOT_TIME, 1.0/WAVEFORM_PLOT_FS, -1, 1, 1, 0.2, "%2.1f", 0);
    m_auiNbookCtrl->AddPage(m_panelSpeechIn, _("Frm Mic"), false, wxNullBitmap);

    // Add Speech Output window
    m_panelSpeechOut = new PlotScalar(m_auiNbookCtrl, WAVEFORM_PLOT_TIME, 1.0/WAVEFORM_PLOT_FS, -1, 1, 1, 0.2, "%2.1f", 0);
    m_auiNbookCtrl->AddPage(m_panelSpeechOut, _("Frm Decoder"), false, wxNullBitmap);

    // Add SNR window
    m_panelSNR = new PlotScalar(m_auiNbookCtrl, SNR_PLOT_SECONDS, DT, NO_SNR_VAL, MAX_SNR_VAL, SNR_PLOT_SECONDS / SNR_PLOT_SECOND_SEGMENTS, 5, "%.0f", 0, "", true, NO_SNR_VAL, false);
    m_auiNbookCtrl->AddPage(m_panelSNR, _("SNR"), false, wxNullBitmap);

    // AGC gain plot -- evaluation aid only, see AGC_GAIN_PLOT_* in defines.h.
    m_panelAgcGain = new PlotScalar(m_auiNbookCtrl, AGC_GAIN_PLOT_SECONDS, LEVEL_METER_TX_REFRESH_PERIOD_SEC, MIN_AGC_GAIN_PLOT_VAL, MAX_AGC_GAIN_PLOT_VAL, AGC_GAIN_PLOT_SECONDS / AGC_GAIN_PLOT_SECOND_SEGMENTS, 3, "%.1f", 0, "", true, 0, false);
    m_panelAgcGain->setLineWidth(2); // easier to see on the dark background
    m_auiNbookCtrl->AddPage(m_panelAgcGain, _("AGC dB"), false, wxNullBitmap);

    // Names for automated GUI testing.
    m_panelWaterfall->SetName("main.plotWaterfall");
    m_panelSpectrum->SetName("main.plotSpectrum");
    m_panelDemodIn->SetName("main.plotFromRadio");
    m_panelSpeechIn->SetName("main.plotFromMic");
    m_panelSpeechOut->SetName("main.plotFromDecoder");
    m_panelSNR->SetName("main.plotSNR");
    m_panelAgcGain->SetName("main.plotAgcGain");

    m_togBtnOnOff->Connect(wxEVT_UPDATE_UI, wxUpdateUIEventHandler(MainFrame::OnTogBtnOnOffUI), NULL, this);
    m_togBtnAnalog->Connect(wxEVT_UPDATE_UI, wxUpdateUIEventHandler(MainFrame::OnTogBtnAnalogClickUI), NULL, this);
    m_btnTogPTT->Bind(wxEVT_LEFT_DOWN, &MainFrame::OnTogBtnPTTMouseDown, this);
    m_btnTogPTT->Bind(wxEVT_LEFT_DCLICK, &MainFrame::OnTogBtnPTTMouseDown, this);
    m_btnTogPTT->Bind(wxEVT_LEAVE_WINDOW, &MainFrame::OnTogBtnPTTMouseLeave, this);
    m_btnHoldPTT->Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) {
        event.Enable(holdingPtt_ || (m_btnTogPTT->IsEnabled() && !m_btnTogPTT->GetValue()));
    });
    m_btnHoldPTT->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) { StartHeldPtt(); });
    m_btnHoldPTT->Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) { StartHeldPtt(); });
    m_btnHoldPTT->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) { ReleaseHeldPtt(); });
    m_btnHoldPTT->Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { ReleaseHeldPtt(); });
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& event) {
        if (!event.GetActive()) ReleaseHeldPtt();
        event.Skip();
    });
    m_sliderMicInputGain->Bind(wxEVT_SLIDER, [this](wxCommandEvent& event)
    {
        setMicInputGain_(event.GetInt());
    });
    m_sliderTxDrive->Bind(wxEVT_SLIDER, [this](wxCommandEvent& event)
    {
        int& level = m_btnTogTune->GetValue() ? g_tuneLevel : g_txLevel;
        level = event.GetInt();
        applyTxLevel();
    });

    loadConfiguration_();
    m_textCurrentDecodeMode->SetLabel(wxString::Format(MODE_FORMAT_STR, SelectedModemMode()));
    m_plotLayoutButton->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { showPlotLayoutMenu_(); });
    m_waterfallContrast->Bind(wxEVT_SLIDER, [this](wxCommandEvent& event) {
        m_panelWaterfall->SetContrast(event.GetInt());
    });
    m_bannerState->Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent&) {
        auto update = [](wxStaticText* label, const wxString& value) {
            if (label->GetLabel() == value) return false;
            label->SetLabel(value);
            return true;
        };

        const auto freq = actualCatFrequency_ ? actualCatFrequency_ : wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get();
        const auto rig = wxGetApp().rigFrequencyController;
        const int width = rig ? rig->receivePassbandHz() : 0;
        auto radio = m_txtModeStatus->IsEnabled() ? m_txtModeStatus->GetLabel() : wxString();
        if (radio == "LSB-D") radio = "DATA-L";
        if (radio == "USB-D") radio = "DATA-U";
        wxString passband;
        if (radio.empty()) passband = _("CAT unavailable");
        else if (width > 0) passband = wxString::Format(_("%d Hz"), width);

        const bool running = m_RxRunning.load(std::memory_order_acquire);
        const bool tx = g_tx.load(std::memory_order_acquire) || m_btnTogTune->GetValue();
        const bool analog = g_analog.load(std::memory_order_relaxed) != 0;
        const bool synced = g_State.load(std::memory_order_acquire) != 0;
        const auto now = std::chrono::steady_clock::now();
        if (requestedCatFrequency_ && now >= catTuningDeadline_)
            catTuningUnconfirmed_ = true;
        if (requestedCatFrequency_)
            passband = catTuningUnconfirmed_ ? _("CAT tune unconfirmed") : _("CAT tuning");
        const auto noteActivity = [now, running](std::atomic<bool>& pending, auto& latest) {
            const bool active = pending.exchange(false, std::memory_order_relaxed);
            if (!running) latest = {};
            else if (active) latest = now;
            return running && now - latest < std::chrono::seconds(1);
        };
        const bool inputWorking = noteActivity(rxInputFrames, rxInputAt_);
        const bool inputSignal = noteActivity(rxInputSignal, rxSignalAt_);
        const bool outputWorking = noteActivity(rxOutputFrames, rxOutputAt_);
        const bool outputSignal = noteActivity(rxOutputSignal, rxOutputSignalAt_);
        const bool receiveSpeech = running && !analog && !tx && synced;
        const wxString rxState = std::strcmp(SelectedModemMode(), NeuralModem::Escher) == 0 &&
            !freedvInterface.escherRadioAllowed() ? _("Escher requires CAT-confirmed FM at or above 25 MHz.") :
            !inputWorking
            ? _("Audio input inactive") : !inputSignal ? _("Input silent")
            : _("Audio present, seeking sync");
        rxDiagnostic_ = _("Radio input") + wxString("  |  ") +
            (inputSignal ? _("Audio received") : inputWorking ? _("Input silent") : _("Audio input inactive"));
        rxDiagnostic_ += "\n" + _("Modem") + wxString("  |  ") +
            (!running ? _("Modem stopped") : tx ? _("Transmitting") :
            analog ? _("Analog RX") : receiveSpeech ? _("Synchronized") : rxState);
        rxDiagnostic_ += "\n" + _("Speaker output") + wxString("  |  ") +
            (!outputWorking ? _("Audio output inactive") :
            outputSignal ? _("Audio sent to output device") : _("Output stream silent"));
        const bool transmit = running && tx;
        if (lastAirContact_.frequency != freq)
            lastAirContact_ = {};
        if (!running || tx || analog || bannerReceivedFrequency_ != freq)
            bannerReceivedCallsign_.clear();
        else if (receiveSpeech && !bannerReceivedCallsign_.empty())
            bannerCallsignUntil_ = now + std::chrono::milliseconds(2500);
        else if (now >= bannerCallsignUntil_)
            bannerReceivedCallsign_.clear();

        if (receiveSpeech != passageRx_)
            m_panelWaterfall->MarkPassage(receiveSpeech, bannerReceivedCallsign_);
        if (receiveSpeech != passageRx_ || transmit != passageTx_)
        {
            passageRx_ = receiveSpeech;
            passageTx_ = transmit;
            passageStarted_ = now;
        }
        const auto spot = freq && m_reporterDialog ? m_reporterDialog->FindTransmission(freq,
            wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign.get())
            : FreeDVReporterDialog::Transmission{};
        auto reception = !running ? _("Modem stopped") : tx ? _("Transmitting") :
            analog ? _("Analog RX") : receiveSpeech ?
            (outputSignal ? _("Voice decoded") : _("Sync active, output silent")) :
            rxState;
        wxString pttReason;
        if (!running) pttReason = _("Start the modem to transmit.");
        else if (wxGetApp().appConfiguration.reportingConfiguration.freedvReporterForceReceiveOnly)
            pttReason = _("RX only: enabled in Settings");
        else if (isReceiveOnly()) pttReason = _("RX only: configure TX audio");
        else if (requestedCatFrequency_) pttReason = _("PTT waiting for CAT readback");
        else if (m_btnTogTune->GetValue()) pttReason = _("Stop Tune to use PTT.");
#ifdef HORIZON_NBTV
        else if (freedvInterface.voiceImagePhotoOnly()) pttReason = _("Use Stop TX in the NBeeTV photo panel.");
#endif
        const auto lockTip = pttReason.empty() ? _("Lock transmit. Click again to receive. Right-click for additional options.") : pttReason;
        const auto holdTip = pttReason.empty() ? _("Hold down to transmit. Release to receive.") : pttReason;
        if (m_btnTogPTT->GetToolTipText() != lockTip) m_btnTogPTT->SetToolTip(lockTip);
        if (m_btnHoldPTT->GetToolTipText() != holdTip) m_btnHoldPTT->SetToolTip(holdTip);
#ifdef HORIZON_NBTV
        if (tx && VoiceImage::busy()) reception = _("Transmitting photo");
#endif
        if (m_rxReception->GetLabel() != reception)
            m_rxReception->SetLabel(reception);
        wxString passage;
        if (receiveSpeech || transmit)
        {
            const auto secs = std::chrono::duration_cast<std::chrono::seconds>(now - passageStarted_).count();
            passage = wxString::Format("%02lld:%02lld", static_cast<long long>(secs / 60),
                static_cast<long long>(secs % 60));
            if (transmit && m_totTimer.IsRunning())
            {
                const auto used = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::high_resolution_clock::now() - m_totTxStartTime).count();
                const auto remaining = std::max<long long>(0, (m_totCurrentDurationMs - used + 999) / 1000);
                passage += wxString::Format("  /  %02lld:%02lld", remaining / 60, remaining % 60);
            }
        }
        if (m_passageClock->GetLabel() != passage)
            m_passageClock->SetLabel(passage);

        auto state = modemTransition_ ? (running ? _("Stopping") : _("Starting")) : _("Modem off");
        auto colour = HorizonPalette::Muted;
        auto background = HorizonPalette::Well;
        if (running && tx)
        {
            state = "TX";
            colour = HorizonPalette::Banner;
            background = HorizonPalette::PttAmber;
        }
        else if (running && (analog || synced))
        {
            state = analog ? _("RX Analog") : wxString("RX");
            colour = HorizonPalette::Selected;
            background = HorizonPalette::SelectionInk;
        }
        else if (running)
        {
            state = _("RX");
            colour = HorizonPalette::Waiting;
        }

        const auto syncLabel = receiveSpeech ? _("Synchronized") :
            running && !tx && !analog ? (inputSignal ? _("Seeking sync") : rxState) : state;
        if (update(m_textSync, syncLabel))
        {
            m_textSync->SetForegroundColour(colour);
            m_textSync->GetParent()->Layout();
            m_textSync->Refresh();
        }

        const bool decodedCall = !bannerReceivedCallsign_.empty();
        const wxString displayCall = decodedCall ? bannerReceivedCallsign_ :
            (!tx && !analog ? spot.callsign : wxString());
        bool changed = m_bannerCallsign->Show(!displayCall.empty());
        changed |= update(m_bannerCallsign, displayCall);
        if (!displayCall.empty())
        {
            const wxString source = decodedCall ? _("Callsign decoded from the received radio signal.") :
                _("FreeDV Reporter indicates this station is transmitting on the tuned frequency.");
            if (m_bannerCallsign->GetToolTipText() != source) m_bannerCallsign->SetToolTip(source);
        }
        changed |= update(m_bannerFrequency,
            freq ? wxString::Format("%.6f MHz", freq / 1e6) : _("Frequency unknown"));
        const bool busyFrequency = freq && ((running && tx) || spot.active);
        const auto frequencyColour = busyFrequency ? HorizonPalette::PttAmber : HorizonPalette::Waiting;
        if (m_bannerFrequency->GetForegroundColour() != frequencyColour)
        {
            m_bannerFrequency->SetForegroundColour(frequencyColour);
            m_bannerFrequency->Refresh();
        }
        changed |= m_bannerRadio->Show(!radio.empty());
        changed |= update(m_bannerRadio, radio);
        changed |= m_bannerPassband->Show(!passband.empty());
        changed |= update(m_bannerPassband, passband);
        changed |= update(m_bannerModem, analog && running ? _("Analog") : wxString::FromAscii(SelectedModemMode()));
        if (update(m_bannerState, state))
        {
            m_bannerState->SetForegroundColour(colour);
            m_bannerState->SetBackgroundColour(background);
            m_bannerState->GetParent()->SetBackgroundColour(background);
            m_bannerState->GetParent()->Layout();
            m_bannerState->GetParent()->Refresh();
            m_bannerState->Refresh();
            changed = true;
        }
        if (changed) m_bannerState->GetParent()->GetParent()->Layout();
    });
    m_publicReporting->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        publicReportingPaused_ = !publicReportingPaused_;
        refreshPublicReporting_(m_RxRunning.load(std::memory_order_acquire) && !modemTransition_);
        updateHamDvReporting_();
        updatePublicReportingButton_();
    });
    m_publicReporting->Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent&) {
        updatePublicReportingButton_();
    });
    m_logQSO->Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) {
        const bool enabled = canLogQso_();
        event.Enable(enabled);
        m_logQSO->GetParent()->SetToolTip(enabled ? _("Review the contact, send it to the log or save as ADIF.") :
            _("Select a station or enter a frequency to log the contact."));
    });

    auto bindCompactEq = [this](CompactEq& controls, auto& channel, std::atomic<bool>& changed, bool speaker) {
        auto refresh = [this, &changed, speaker]() {
            changed.store(true, std::memory_order_release);
            if (m_filterDialog != nullptr && m_filterDialog->IsShown())
                m_filterDialog->RefreshEqualiser(speaker);
        };
        controls.enabled->Bind(wxEVT_UPDATE_UI, [&channel](wxUpdateUIEvent& event) {
            event.Check(channel.eqEnable);
        });
        controls.enabled->Bind(wxEVT_CHECKBOX, [&channel, refresh](wxCommandEvent& event) {
            channel.eqEnable = event.IsChecked();
            refresh();
        });

        ConfigurationDataElement<float>* bands[] = {
            &channel.bassGaindB, &channel.midGainDB, &channel.trebleGaindB
        };
        using Gains = std::array<float, 3>;
        auto saved = std::make_shared<std::optional<Gains>>();
        const auto current = [bands = std::array{bands[0], bands[1], bands[2]}]() {
            return Gains{bands[0]->get(), bands[1]->get(), bands[2]->get()};
        };
        controls.compare->Bind(wxEVT_BUTTON,
            [saved, current, bands = std::array{bands[0], bands[1], bands[2]}, refresh, button = controls.compare](wxCommandEvent&) {
            auto previous = current();
            if (*saved)
                for (size_t i = 0; i < bands.size(); ++i) *bands[i] = (**saved)[i];
            *saved = previous;
            button->SetLabel(_("A/B"));
            refresh();
        });
        controls.curve->Bind(wxEVT_PAINT, [curve = controls.curve, current, saved](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(curve);
            const auto size = curve->GetClientSize();
            dc.SetBackground(wxBrush(HorizonPalette::Card));
            dc.Clear();
            dc.SetPen(wxPen(HorizonPalette::Border));
            dc.DrawLine(0, size.y / 2, size.x, size.y / 2);
            const auto plot = [&dc, size](const Gains& gains, const wxColour& colour) {
                dc.SetPen(wxPen(colour, 1));
                wxPoint points[3];
                for (int i = 0; i < 3; ++i)
                    points[i] = {size.x * (i * 2 + 1) / 6,
                        size.y / 2 - static_cast<int>(std::clamp(gains[i], -20.f, 20.f) * (size.y - 2) / 40)};
                dc.DrawLines(3, points);
            };
            if (*saved) plot(**saved, HorizonPalette::Muted);
            plot(current(), HorizonPalette::Selected);
        });
        for (int i = 0; i < 3; ++i)
        {
            auto* band = bands[i];
            auto* slider = controls.gain[i];
            auto* display = controls.value[i];
            slider->Bind(wxEVT_UPDATE_UI, [&channel, band, slider, display, curve = controls.curve](wxUpdateUIEvent& event) {
                const auto gain = band->get();
                const int value = std::isfinite(gain) ? std::lround(std::clamp(gain, -20.0f, 20.0f) * 10) : 0;
                if (slider->GetValue() != value)
                    slider->SetValue(value);
                auto label = wxNumberFormatter::ToString(value / 10.0, 1) + " dB";
                if (display->GetLabel() != label)
                {
                    display->SetLabel(label);
                    curve->Refresh(false);
                }
                event.Enable(channel.eqEnable);
            });
            slider->Bind(wxEVT_LEFT_DCLICK, [band, refresh](wxMouseEvent&) {
                *band = 0.f;
                refresh();
            });
            slider->Bind(wxEVT_SLIDER, [band, refresh](wxCommandEvent& event) {
                *band = event.GetInt() / 10.0f;
                refresh();
            });
        }
    };
    auto& filters = wxGetApp().appConfiguration.filterConfiguration;
    bindCompactEq(m_micEq, filters.micInChannel, m_newMicInFilter, false);
    bindCompactEq(m_rxEq, filters.spkOutChannel, m_newSpkOutFilter, true);

#ifdef _USE_TIMER
    Bind(wxEVT_TIMER, &MainFrame::OnTimer, this);       // ID_MY_WINDOW);
    m_plotWaterfallTimer.SetOwner(this, ID_TIMER_WATERFALL);
    m_plotSpectrumTimer.SetOwner(this, ID_TIMER_SPECTRUM);
    m_plotSpeechInTimer.SetOwner(this, ID_TIMER_SPEECH_IN);
    m_levelMeterTxTimer.SetOwner(this, ID_TIMER_LEVEL_METER_TX);
    m_txMeterTimer.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        auto radio = std::dynamic_pointer_cast<HamlibRigController>(wxGetApp().rigFrequencyController);
        if (radio && radio->isConnected() && IsRadioTransmitting() &&
            !endingTx.load(std::memory_order_acquire))
        {
            radio->requestTxMeter();
        }
        else
        {
            if (radio) radio->pauseTxMeters();
            const auto tip = radio && radio->isConnected()
                ? _("Available while transmitting.") : _("No CAT meter connection.");
            for (auto* value : m_txMeterValues)
            {
                if (value->GetLabel() != wxS("\u2014")) value->SetLabel(wxS("\u2014"));
                if (value->GetToolTipText() != tip) value->SetToolTip(tip);
            }
        }
    }, m_txMeterTimer.GetId());
    m_txMeterTimer.Start(250);
    m_plotSpeechOutTimer.SetOwner(this, ID_TIMER_SPEECH_OUT);
    m_plotDemodInTimer.SetOwner(this, ID_TIMER_DEMOD_IN);
    m_plotSNRTimer.SetOwner(this, ID_TIMER_SNR);

    m_plotTimer.SetOwner(this, ID_TIMER_UPDATE_OTHER);
    m_pskReporterTimer.SetOwner(this, ID_TIMER_PSKREPORTER);
    m_updFreqStatusTimer.SetOwner(this,ID_TIMER_UPD_FREQ);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
#ifdef __WXMSW__
        if (std::chrono::steady_clock::now() - horizonLogLastCheck_ >= std::chrono::seconds(3))
            RefreshHorizonLogConnection();
#endif
        updateEscherRadioGuard_();
        const auto rig = wxGetApp().rigFrequencyController;
        if (rig && rig->isConnected())
        {
            rig->requestCurrentFrequencyMode();
            if (!IsRadioTransmitting() && lastCatUpdate_.time_since_epoch().count() &&
                std::chrono::steady_clock::now() - lastCatUpdate_ > std::chrono::seconds(5))
            {
                const auto warning = _("CAT waiting for a fresh frequency reading");
                if (m_txtModeStatus->GetLabel() != warning)
                    m_txtModeStatus->SetLabel(warning);
            }
        }
    }, ID_TIMER_UPD_FREQ);
    m_updFreqStatusTimer.Start(1000);
    CallAfter([this]() { connectCatReadout_(); });
#if wxUSE_WEBREQUEST
    Bind(wxEVT_WEBREQUEST_STATE, &MainFrame::OnHorizonUpdateResponse, this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { ShowHorizonUpdateNotice(); }, horizonUpdateNoticeTimer_.GetId());
    CallAfter([this] {
        if (!terminating_ && pConfig->ReadBool("/Horizon/CheckUpdatesAtStartup", wxGetApp().customConfigFileName.empty()))
            CheckForHorizonUpdates(false);
    });
#endif
#ifdef HORIZON_NBTV
    m_voiceImageTimer.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        if (freedvInterface.voiceImagePhotoOnly() && m_RxRunning.load(std::memory_order_acquire) &&
            g_tx.load(std::memory_order_acquire))
            togglePTT();
    }, m_voiceImageTimer.GetId());
#endif
    m_totTimer.SetOwner(this, ID_TIMER_TOT);
    Bind(wxEVT_TIMER, &MainFrame::OnTOTTimer, this, ID_TIMER_TOT);
    m_totWarningTimer.SetOwner(this, ID_TIMER_TOT_WARNING);
    Bind(wxEVT_TIMER, &MainFrame::OnTOTWarningTimer, this, ID_TIMER_TOT_WARNING);
    m_pttKeyPollTimer.SetOwner(this, ID_TIMER_PTT_KEY_POLL);
    Bind(wxEVT_TIMER, &MainFrame::OnPttKeyPollTimer, this, ID_TIMER_PTT_KEY_POLL);
#if defined(WIN32)
    bluetoothPttTimer_.SetOwner(this, ID_TIMER_BLUETOOTH_PTT);
    Bind(wxEVT_TIMER, &MainFrame::OnBluetoothPttTimer, this, ID_TIMER_BLUETOOTH_PTT);

#endif
#endif
    
    tools->AppendSeparator();
    voiceKeyerAction_ = tools->Append(wxID_ANY, _("Start Voice Keyer"));
    Bind(wxEVT_MENU, &MainFrame::OnVoiceKeyerCommand, this, voiceKeyerAction_->GetId());
    Bind(wxEVT_MENU_OPEN, [this](wxMenuEvent& event) {
        RefreshVoiceKeyerMenu();
        event.Skip();
    });

    auto* voiceKeyerOptions = new wxMenu();
    chooseVKFileMenuItem_ = voiceKeyerOptions->Append(wxID_ANY, _("Choose voice keyer file..."));
    Bind(wxEVT_MENU, &MainFrame::OnChooseAlternateVoiceKeyerFile, this, chooseVKFileMenuItem_->GetId());
    recordNewVoiceKeyerFileMenuItem_ = voiceKeyerOptions->Append(wxID_ANY, _("Record new voice keyer file..."));
    Bind(wxEVT_MENU, &MainFrame::OnRecordNewVoiceKeyerFile, this, recordNewVoiceKeyerFileMenuItem_->GetId());
    voiceKeyerOptions->AppendSeparator();
    auto* monitor = voiceKeyerOptions->AppendCheckItem(wxID_ANY, _("Monitor transmitted audio"));
    monitor->Check(wxGetApp().appConfiguration.monitorVoiceKeyerAudio);
    Bind(wxEVT_MENU, &MainFrame::OnSetMonitorVKAudio, this, monitor->GetId());
    adjustMonitorVKVolMenuItem_ = voiceKeyerOptions->Append(wxID_ANY, _("Adjust Monitor Volume..."));
    adjustMonitorVKVolMenuItem_->Enable(wxGetApp().appConfiguration.monitorVoiceKeyerAudio);
    Bind(wxEVT_MENU, &MainFrame::OnSetMonitorVKAudioVol, this, adjustMonitorVKVolMenuItem_->GetId());
    tools->AppendSubMenu(voiceKeyerOptions, _("Voice Keyer options"));
    RefreshVoiceKeyerMenu();

    // Create PTT popup menu
    pttPopupMenu_ = new wxMenu();
    assert(pttPopupMenu_ != nullptr);
    
    auto monitorMenuItem = pttPopupMenu_->AppendCheckItem(wxID_ANY, _("Monitor transmitted audio"));
    pttPopupMenu_->Check(monitorMenuItem->GetId(), wxGetApp().appConfiguration.monitorTxAudio);
    pttPopupMenu_->Connect(
        monitorMenuItem->GetId(), wxEVT_COMMAND_MENU_SELECTED, 
        wxCommandEventHandler(MainFrame::OnSetMonitorTxAudio),
        NULL,
        this);
        
    adjustMonitorPttVolMenuItem_ = pttPopupMenu_->Append(wxID_ANY, _("Adjust Monitor Volume..."));
    adjustMonitorPttVolMenuItem_->Enable(wxGetApp().appConfiguration.monitorTxAudio);
    pttPopupMenu_->Connect(
        adjustMonitorPttVolMenuItem_->GetId(), wxEVT_COMMAND_MENU_SELECTED,
        wxCommandEventHandler(MainFrame::OnSetMonitorTxAudioVol),
        NULL,
        this
        );

    m_RxRunning.store(false, std::memory_order_release);

    m_txThread = nullptr;
    m_rxThread = nullptr;
    wxGetApp().linkStep = nullptr;
    
#ifdef _USE_ONIDLE
    Connect(wxEVT_IDLE, wxIdleEventHandler(MainFrame::OnIdle), NULL, this);
#endif //_USE_ONIDLE

    g_sfPlayFile.store(NULL, std::memory_order_release);
    g_playFileToMicIn.store(false, std::memory_order_release);
    g_loopPlayFileToMicIn.store(false, std::memory_order_relaxed);

    g_sfRecFile.store(NULL, std::memory_order_release);
    g_recFileFromRadio.store(false, std::memory_order_release);

    g_sfPlayFileFromRadio.store(NULL, std::memory_order_release);
    g_playFileFromRadio.store(false, std::memory_order_release);
    g_loopPlayFileFromRadio.store(false, std::memory_order_relaxed);

    g_sfRecFileFromModulator = NULL;
    g_recFileFromModulator = false;
    
    g_sfRecMicFile.store(nullptr, std::memory_order_release);
    g_recFileFromMic.store(false, std::memory_order_relaxed);
    g_recVoiceKeyerFile.store(false, std::memory_order_relaxed);

    // init click-tune states

    g_RxFreqOffsetHz.store(0.0f, std::memory_order_relaxed);
    m_panelWaterfall->setRxFreq(FDMDV_FCENTRE - g_RxFreqOffsetHz.load(std::memory_order_relaxed));
    m_panelSpectrum->setRxFreq(FDMDV_FCENTRE - g_RxFreqOffsetHz.load(std::memory_order_relaxed));

    g_TxFreqOffsetHz.store(0.0f, std::memory_order_relaxed);

    g_tx.store(false, std::memory_order_release);
    g_voice_keyer_tx.store(false, std::memory_order_release);

    sox_biquad_start();

    g_testFrames = 0;
    g_test_frame_sync_state = 0;
    g_resyncs.store(0, std::memory_order_relaxed);
    g_tone_phase.store(0.0f, std::memory_order_relaxed);

    vk_state = VK_IDLE;

    m_timeSinceSyncLoss = 0;

    // Init optional Windows debug console so we can see all those printfs

#ifdef __WXMSW__
    if (wxGetApp().appConfiguration.debugConsoleEnabled) {
        // somewhere to send printfs while developing
        int ret = AllocConsole();
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
        log_info("AllocConsole: %d m_debug_console: %d", ret, wxGetApp().appConfiguration.debugConsoleEnabled.get());
    }
#endif
    
    // Print RADE API version. This also forces the RADE library to be linked.
    log_info("Using RADE API version %d", rade_version());

    if (wxGetApp().appConfiguration.firstTimeUse)
    {
        // Initial setup — show the setup wizard.
        CallAfter([&]() {
            SetupWizard wizard(this);
            wizard.ShowModal();
        });
    }
    else if (wxGetApp().appConfiguration.autoStartOnLaunch)
    {
        // Simulate a press of the Start button once the main window is up,
        // but only if the audio configuration is actually valid. Checking
        // silently first avoids popping up error dialogs (or the Easy Setup
        // dialog) at launch for users who haven't fully configured audio yet.
        CallAfter([&]() {
            if (!validateSoundCardSetup(true)) return;

            m_togBtnOnOff->SetValue(true);
            wxCommandEvent onEvent(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, m_togBtnOnOff->GetId());
            onEvent.SetEventObject(m_togBtnOnOff);
            OnTogBtnOnOff(onEvent);
        });
    }

    wxGetApp().appConfiguration.firstTimeUse = false;

    //#define FTEST
    #ifdef FTEST
    ftest = fopen("ftest.raw", "wb");
    assert(ftest != NULL);
    #endif

    /* experimental checkbox control of thread priority, used
       to helpo debug 700D windows sound break up */

    wxGetApp().m_txRxThreadHighPriority = true;
    g_dump_timing.store(0, std::memory_order_relaxed);
    g_dump_fifo_state.store(0, std::memory_order_relaxed);
}

void MainFrame::restoreCallsignListFromCsv_()
{
    auto csvPath = wxGetApp().appConfiguration.reportingConfiguration.csvLogFilePath.get();
    if (csvPath.IsEmpty())
        return;

    std::ifstream file(csvPath.ToStdString());
    if (!file.is_open())
        return;

    std::vector<std::string> lines;
    std::string line;
    bool firstLine = true;
    while (std::getline(file, line))
    {
        if (firstLine) { firstLine = false; continue; } // skip CSV header
        if (!line.empty())
            lines.push_back(line);
    }

    const int MAX_RESTORE_ROWS = 100;
    if ((int)lines.size() > MAX_RESTORE_ROWS)
        lines.erase(lines.begin(), lines.begin() + ((int)lines.size() - MAX_RESTORE_ROWS));

    bool freqAsKhz = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz;

    for (auto& csvLine : lines)
    {
        // CSV columns: date,time,callsign,mode,frequency_hz,snr_db
        std::istringstream ss(csvLine);
        std::string date, time, callsign, mode, freqStr, snrStr;
        if (!std::getline(ss, date, ',')) continue;
        if (!std::getline(ss, time, ',')) continue;
        if (!std::getline(ss, callsign, ',')) continue;
        if (!std::getline(ss, mode, ',')) continue;
        if (!std::getline(ss, freqStr, ',')) continue;
        if (!std::getline(ss, snrStr)) continue;

        uint64_t freqHz = 0;
        try { freqHz = std::stoull(freqStr); } catch (...) { continue; }

        wxString freqDisplay;
        if (freqAsKhz)
            freqDisplay = wxNumberFormatter::ToString(freqHz / 1000.0, 1);
        else
            freqDisplay = wxNumberFormatter::ToString(freqHz / 1000000.0, 4);

        wxString dateTime = wxString::Format("%s %s", date, time);

        int snrInt = 0;
        try { snrInt = std::stoi(snrStr); } catch (...) { continue; }
        wxString snrDisplay;
        snrDisplay.Printf(SNR_FORMAT_STR_NO_DB, (float)snrInt);

        // The log gets a row for every time a callsign is decoded, but while
        // on the air repeated decodes of the same station on the same
        // frequency only update the SNR of the top row. Do the same here so
        // the list looks the same after a restart.
        if (m_lastReportedCallsignListView->GetItemCount() > 0 &&
            m_lastReportedCallsignListView->GetItemText(0, 0) == wxString(callsign) &&
            m_lastReportedCallsignListView->GetItemText(0, 1) == freqDisplay)
        {
            m_lastReportedCallsignListView->SetItem(0, 3, snrDisplay);
            continue;
        }

        auto index = m_lastReportedCallsignListView->InsertItem(0, wxString(callsign), 0);
        m_lastReportedCallsignListView->SetItem(index, 1, freqDisplay);
        m_lastReportedCallsignListView->SetItem(index, 2, dateTime);
        m_lastReportedCallsignListView->SetItem(index, 3, snrDisplay);
        m_lastReportedCallsignListView->SetItemTextColour(index, wxColour(160, 160, 160));
    }

    for (int col = 0; col < 4; col++)
        m_lastReportedCallsignListView->SetColumnWidth(col, getIdealStationsHeardColumnLength_(col));
}

static std::recursive_mutex stoppingMutex;

wxString MainFrame::QrzNameFor(const wxString& callsign) const
{
    return m_qrzPanel ? m_qrzPanel->NameFor(callsign) : wxString();
}

bool MainFrame::IsRadioTransmitting() const
{
    return g_tx.load(std::memory_order_acquire);
}

void MainFrame::ShowQrzAccount()
{
    if (m_qrzPanel) m_qrzPanel->ShowAccountSettings();
}

void MainFrame::ShowQrzRegion()
{
    if (m_reporterDialog) m_reporterDialog->OpenStationRegion();
}

void MainFrame::SetReporterPaneVisible(bool visible)
{
    if (!m_reporterDialog || visible == m_workspaceSplitter->IsSplit())
        return;

    auto& config = wxGetApp().appConfiguration;
    if (!visible)
    {
        m_reporterDialog->SaveLayout();
        m_reporterDialog->closeTooltip();
        m_workspaceSplitter->Unsplit(m_reporterDialog);
        SetMinSize(wxDefaultSize);
        config.reporterWindowVisible = false;
        RelocateHeaderMenus(false);
        return;
    }

    const int displayIndex = wxDisplay::GetFromWindow(this);
    const wxRect workArea = wxDisplay(displayIndex == wxNOT_FOUND ? 0 : displayIndex).GetClientArea();
    const wxSize dashboardMin = m_panel->GetMinSize();
    const wxSize reporterMin = m_reporterDialog->GetMinSize();
    m_workspaceSplitter->GetParent()->Layout();
    wxSize border = GetSize() - GetClientSize();
    border.y += m_workspaceSplitter->GetPosition().y;
    const int sash = m_workspaceSplitter->GetSashSize();
    const long savedReporterWidth = config.reporterWindowWidth.get();
    const int preferredReporterWidth = savedReporterWidth > 0
        ? static_cast<int>(std::min(savedReporterWidth, static_cast<long>(workArea.width)))
        : workArea.width / 3;
    const bool sideBySide = dashboardMin.x + reporterMin.x + border.x + sash <= workArea.width;
    const wxSize splitMinimum = sideBySide
        ? wxSize(dashboardMin.x + reporterMin.x + sash, std::max(dashboardMin.y, reporterMin.y))
        : wxSize(std::max(dashboardMin.x, reporterMin.x), dashboardMin.y + reporterMin.y + sash);
    const wxSize minimum = splitMinimum + border;
    SetMinSize(wxSize(std::min(minimum.x, workArea.width), std::min(minimum.y, workArea.height)));

    if (!IsMaximized() && !IsFullScreen())
    {
        wxRect bounds = GetScreenRect();
        if (sideBySide)
        {
            bounds.width = std::min(workArea.width,
                std::max(bounds.width, dashboardMin.x + std::max(reporterMin.x, preferredReporterWidth) + border.x + sash));
            bounds.x = std::clamp(bounds.x, workArea.x, workArea.x + workArea.width - bounds.width);
        }
        else
        {
            bounds.height = std::min(workArea.height, std::max(bounds.height, minimum.y));
            bounds.y = std::clamp(bounds.y, workArea.y, workArea.y + workArea.height - bounds.height);
        }
        SetSize(bounds);
    }

    m_workspaceSplitter->GetParent()->Layout();
    if (sideBySide)
    {
        const int width = m_workspaceSplitter->GetClientSize().x;
        const int reporterWidth = std::max(reporterMin.x, preferredReporterWidth);
        m_workspaceSplitter->SplitVertically(m_panel, m_reporterDialog,
            std::max(dashboardMin.x, width - reporterWidth - sash));
    }
    else
    {
        const int height = m_workspaceSplitter->GetClientSize().y;
        m_workspaceSplitter->SplitHorizontally(m_panel, m_reporterDialog,
            std::max(dashboardMin.y, height * 3 / 5));
    }
    config.reporterWindowVisible = true;
    RelocateHeaderMenus(true);
    m_reporterDialog->refreshLayout();
}

void MainFrame::DestroyReporterPane()
{
    if (!m_reporterDialog || closingReporterDialog_)
        return;

    m_reporterDialog->SaveLayout();
    m_reporterDialog->setReporter(nullptr);
    closingReporterDialog_ = true;
    wxGetApp().SafeYield(nullptr, false);
    closingReporterDialog_ = false;
    if (m_workspaceSplitter->IsSplit())
        m_workspaceSplitter->Unsplit(m_reporterDialog);
    SetMinSize(wxDefaultSize);
    m_reporterDialog->Destroy();
    m_reporterDialog = nullptr;
}

void MainFrame::setConfiguration_(wxConfigBase* config)
{
    pConfig = config;
    wxConfigBase::Set(pConfig);
        
    if (wxGetApp().m_sharedReporterObject)
    {
        wxGetApp().m_sharedReporterObject = nullptr;
    }

    DestroyReporterPane();
    
    // Resets all configuration to defaults.
    loadConfiguration_();
}

void MainFrame::exportConfiguration_(wxConfigBase* config)
{
    if (!IsIconized()) {
        int w = 0;
        int h = 0;
        int x = 0;
        int y = 0;
        GetSize(&w, &h);
        GetPosition(&x, &y);
        
        wxGetApp().appConfiguration.mainWindowLeft = x;
        wxGetApp().appConfiguration.mainWindowTop = y;
        wxGetApp().appConfiguration.mainWindowWidth = w;
        wxGetApp().appConfiguration.mainWindowHeight = h;
    }

    if (tabLayoutPersistenceEnabledAtStartup_)
    {
#if wxCHECK_VERSION(3, 3, 0)
        TabLayoutSerializer serializer;
        m_auiNbookCtrl->SaveLayout("notebook", serializer);
        wxGetApp().appConfiguration.tabLayout = serializer.GetLayout();
#else
        wxGetApp().appConfiguration.tabLayout = ((TabFreeAuiNotebook*)m_auiNbookCtrl)->SavePerspective();
#endif // wxCHECK_VERSION(3, 3, 0)
    }

    wxGetApp().appConfiguration.transmitLevel = g_txLevel;
    autoSaveCurrentBandLevels_(false);
    wxGetApp().appConfiguration.save(config);
}

//-------------------------------------------------------------------------
// ~MainFrame()
//-------------------------------------------------------------------------
MainFrame::~MainFrame()
{
#if defined(WIN32)
    bluetoothPttTimer_.Stop();
    bluetoothPttProcess_.stop();
#endif
#if wxUSE_WEBREQUEST
    horizonUpdateNoticeTimer_.Stop();
    if (horizonUpdateRequest_.IsOk() && horizonUpdateRequest_.GetState() == wxWebRequest::State_Active)
        horizonUpdateRequest_.Cancel();
#endif
#ifdef WIN32
    if (!restoreRadioMonitor_())
        log_error("Could not restore Windows monitoring for the radio input.");
#endif

    // Close the frequency list now if it's open. Otherwise ~wxComboCtrlBase()
    // closes it once this window is partly destroyed, and on macOS working out
    // where the mouse is then asserts ("TopLevel Window missing").
    if (m_cboReportFrequency->IsPopupShown())
    {
        m_cboReportFrequency->Dismiss();
    }

    
    if (m_filterDialog != nullptr)
    {
        m_filterDialog->Close();
    }
    
    DestroyReporterPane();
    
#ifdef FTEST
    fclose(ftest);
    #endif

    // If the modem was stopped just before closing, the rig may still be
    // disconnecting on the threads started by performFreeDVOff_(), and will
    // call back into this object when it's done. Give that a bounded chance
    // to finish first, as OnTogBtnOnOff() does when closing while running.
    auto rigDisconnectDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    if (rigPttDisconnectFuture_.valid())
    {
        rigPttDisconnectFuture_.wait_until(rigDisconnectDeadline);
    }
    if (rigFreqDisconnectFuture_.valid())
    {
        rigFreqDisconnectFuture_.wait_until(rigDisconnectDeadline);
    }

    m_updFreqStatusTimer.Stop();
    wxGetApp().rigPttController = nullptr;
    wxGetApp().rigFrequencyController = nullptr;
    wxGetApp().m_pttInSerialPort = nullptr;
    
    exportConfiguration_(pConfig);

    m_togBtnOnOff->Disconnect(wxEVT_UPDATE_UI, wxUpdateUIEventHandler(MainFrame::OnTogBtnOnOffUI), NULL, this);
    m_togBtnAnalog->Disconnect(wxEVT_UPDATE_UI, wxUpdateUIEventHandler(MainFrame::OnTogBtnAnalogClickUI), NULL, this);

    {
        std::unique_lock<std::recursive_mutex> lk(stoppingMutex);
        if (m_RxRunning.load(std::memory_order_acquire))
        {
            stopRxStream();
            freedvInterface.stop();
        }  
    }
    sox_biquad_finish();

    {
        std::unique_lock<std::mutex> lk(g_mutexProtectingPlayFiles);
        auto playFile = g_sfPlayFile.load(std::memory_order_acquire);
        if (playFile != NULL)
        {
            sf_close(playFile);
            g_sfPlayFile.store(NULL, std::memory_order_release);
            g_sfPlayFileReader = nullptr;
        }
    }
    auto recFile = g_sfRecFile.load(std::memory_order_acquire);
    auto recFileFromModulator = g_sfRecFileFromModulator.load(std::memory_order_acquire);
    if (recFile != NULL)
    {
        sf_close(g_sfRecFile.load(std::memory_order_acquire));
        g_sfRecFile.store(NULL, std::memory_order_release);
    }
    if (recFileFromModulator != NULL && recFileFromModulator != recFile)
    {
        sf_close(recFileFromModulator);
        g_sfRecFileFromModulator = NULL;
    }
    if (g_sfRecDecoderFile.load(std::memory_order_acquire) != NULL)
    {
        sf_close(g_sfRecDecoderFile.load(std::memory_order_acquire));
        g_sfRecDecoderFile = NULL;
    }
#ifdef _USE_TIMER
    if(m_pskReporterTimer.IsRunning())
    {
        m_pskReporterTimer.Stop();
    }
    if(m_plotTimer.IsRunning())
    {
        m_plotTimer.Stop();
        m_plotWaterfallTimer.Stop();
        m_plotSpectrumTimer.Stop();
        m_plotSpeechInTimer.Stop();
        m_levelMeterTxTimer.Stop();
        m_plotSpeechOutTimer.Stop();
        m_plotDemodInTimer.Stop();
        m_plotSNRTimer.Stop();
        m_txMeterTimer.Stop();
        Unbind(wxEVT_TIMER, &MainFrame::OnTimer, this);
    }
#endif //_USE_TIMER

#ifdef _USE_ONIDLE
    Disconnect(wxEVT_IDLE, wxIdleEventHandler(MainFrame::OnIdle), NULL, this);
#endif // _USE_ONIDLE

    if (optionsDlg != NULL) {
        delete optionsDlg;
        optionsDlg = NULL;
    }

    wxGetApp().rigFrequencyController = nullptr;
    wxGetApp().rigPttController = nullptr;
    wxGetApp().m_reporters.clear();

    // Clean up RADE.
    rade_finalize();
    
    auto engine = AudioEngineFactory::GetAudioEngine();
    engine->stop();
    engine->setOnEngineError(nullptr, nullptr);
}


#ifdef _USE_ONIDLE
void MainFrame::OnIdle(wxIdleEvent &) {
}
#endif

int MainFrame::getIdealStationsHeardColumnLength_(int col)
{
    int curColWidth = m_lastReportedCallsignListView->GetColumnWidth(col);
    
    for (int index = 0; index < m_lastReportedCallsignListView->GetItemCount(); index++)
    {
        auto itemText = m_lastReportedCallsignListView->GetItemText(index, col);
        wxSize itemSize = m_lastReportedCallsignListView->GetTextExtent(itemText);
        
        curColWidth = std::max(curColWidth, itemSize.GetWidth() + 10); // 10px buffer around text
    }
    
    return curColWidth;
}

#ifdef _USE_TIMER
//----------------------------------------------------------------
// OnTimer()
//
// when the timer fires every DT seconds we update the GUI displays.
// the tabs only the plot that is visible actually gets updated, this
// keeps CPU load reasonable
//----------------------------------------------------------------
void MainFrame::SetHamDvReporting(bool enabled)
{
    hamDvReportingEnabled_ = enabled;
    pConfig->Write(HamDv::ReportKey, enabled);
    pConfig->Flush();
    updateHamDvReporting_();
}

void MainFrame::updateHamDvReporting_()
{
    auto& config = wxGetApp().appConfiguration.reportingConfiguration;
    if (!hamDvReportingEnabled_ || !config.reportingEnabled || publicReportingPaused_ ||
        !m_RxRunning.load(std::memory_order_acquire) ||
        !freedvInterface.neuralMode() || g_analog.load(std::memory_order_acquire))
    {
        hamDvReporter_.stop();
        return;
    }

    const auto now = std::chrono::steady_clock::now();
    if (now - rxInputAt_ >= std::chrono::seconds(2))
    {
        hamDvReporter_.stop();
        return;
    }
    if (g_playFileFromRadio.load(std::memory_order_acquire))
    {
        hamDvRxQuietUntil_ = now + std::chrono::seconds(2);
        hamDvReporter_.stop();
        return;
    }

    const auto frequency = actualCatFrequency_ ? actualCatFrequency_ : config.reportingFrequency.get();
    const HamDv::Station station{config.reportingCallsign->Upper().ToStdString(),
        config.reportingGridSquare->Upper().ToStdString(), freedvInterface.getCurrentTxModeStr(),
        config.freedvReporterForceReceiveOnly.get() || g_nSoundCards.load(std::memory_order_acquire) < 2};
    const bool transmitting = g_tx.load(std::memory_order_acquire);
    const bool receiving = !transmitting && now >= hamDvRxQuietUntil_ && freedvInterface.getSync();
    hamDvReporter_.update(station, frequency, transmitting, receiving, freedvInterface.getHamDvSignalMetric(),
        receiving ? freedvInterface.neuralCallsign() : std::string{}, now);
}

void MainFrame::OnTimer(wxTimerEvent &evt)
{
    short speechInRawSamplesTxLevel[LEVEL_METER_TX_RAW_BUF_MAX];
    short speechInPlotSamplesAfterAGC[WAVEFORM_PLOT_BUF];
    short speechOutPlotSamples[WAVEFORM_PLOT_BUF];
    short demodInPlotSamples[WAVEFORM_PLOT_BUF];
    bool txState = false;
    bool halfDuplexState = false;
    int syncState = 0;

    auto& timer = evt.GetTimer();
    auto timerId = timer.GetId();
    if (!m_RxRunning.load(std::memory_order_acquire) || !timer.IsRunning())
    {
        return;
    }
    
    // Most plots don't need TX/sync state.
    if (timerId == ID_TIMER_UPDATE_OTHER || timerId == ID_TIMER_SNR || timerId == ID_TIMER_DEMOD_IN ||
        timerId == ID_TIMER_LEVEL_METER_TX)
    {
        txState = g_tx.load(std::memory_order_relaxed);
        halfDuplexState = g_half_duplex.load(std::memory_order_relaxed);
        syncState_ = freedvInterface.getSync();
    }
    syncState = syncState_;
    if (timerId == ID_TIMER_UPDATE_OTHER)
    {
        if (wxGetApp().m_pttInSerialPort)
            wxGetApp().m_pttInSerialPort->setCos(
                !txState && !g_analog.load(std::memory_order_acquire) && syncState_ != 0);
        updateHamDvReporting_();
    }

    if (timerId == ID_TIMER_PSKREPORTER)
    {
        // Reporter timer fired; send in-progress packet.
        for (auto& obj : wxGetApp().m_reporters)
        {
            obj->send();
        }
    }
     else if (timerId == ID_TIMER_WATERFALL)
     {
          if (m_panelWaterfall->checkDT()) {
              m_panelWaterfall->setRxFreq(FDMDV_FCENTRE - g_RxFreqOffsetHz.load(std::memory_order_relaxed));
              m_panelWaterfall->m_newdata = true;
              m_panelWaterfall->setColor(wxGetApp().appConfiguration.waterfallColor);
              m_panelWaterfall->addOffset(freedvInterface.getCurrentRxModemOffset());
              m_panelWaterfall->setSync(syncState ? true : false);
              m_panelWaterfall->Refresh();
          }
      }
      else if (timerId == ID_TIMER_SPECTRUM)
      {
          m_panelSpectrum->setRxFreq(FDMDV_FCENTRE - g_RxFreqOffsetHz.load(std::memory_order_relaxed));
    
          // Note: each element in this combo box is a numeric value starting from 1,
          // so just incrementing the selected index should get us the correct results.
          m_panelSpectrum->setNumAveraging(wxGetApp().appConfiguration.currentSpectrumAveraging + 1);
          m_panelSpectrum->addOffset(freedvInterface.getCurrentRxModemOffset());
          m_panelSpectrum->setSync(syncState ? true : false);
          m_panelSpectrum->m_newdata = true;
          m_panelSpectrum->Refresh();
      }
      else if (timerId == ID_TIMER_SPEECH_IN)
      {
          if (g_plotSpeechInFifoAfterAGC.read(speechInPlotSamplesAfterAGC, WAVEFORM_PLOT_BUF)) {
              memset(speechInPlotSamplesAfterAGC, 0, WAVEFORM_PLOT_BUF*sizeof(short));
          }
          m_panelSpeechIn->add_new_short_samples(speechInPlotSamplesAfterAGC, WAVEFORM_PLOT_BUF, 32767);
          m_panelSpeechIn->refreshData();
      }
      else if (timerId == ID_TIMER_SPEECH_OUT)
      {
          if (g_plotSpeechOutFifo.read(speechOutPlotSamples, WAVEFORM_PLOT_BUF))
              memset(speechOutPlotSamples, 0, WAVEFORM_PLOT_BUF*sizeof(short));
          m_panelSpeechOut->add_new_short_samples(speechOutPlotSamples, WAVEFORM_PLOT_BUF, 32767);
          m_panelSpeechOut->refreshData();
      }
      else if (timerId == ID_TIMER_DEMOD_IN)
      {
          if (g_plotDemodInFifo.read(demodInPlotSamples, WAVEFORM_PLOT_BUF)) {
              memset(demodInPlotSamples, 0, WAVEFORM_PLOT_BUF*sizeof(short));
          }
          m_panelDemodIn->add_new_short_samples(demodInPlotSamples, WAVEFORM_PLOT_BUF, 32767);
          m_panelDemodIn->refreshData();
      }
      else if (timerId == ID_TIMER_LEVEL_METER_TX)
      {
          // Level meter only, handled below. Kept out of the branch below,
          // which (e.g. the voice keyer) expects to run once per DT.
      }
      else if (timerId == ID_TIMER_SNR)
      {
          // Only the SNR plot here: everything below goes by time passing
          // (the SNR filter, the voice keyer, how long since sync was lost)
          // and so must only happen once per DT, on ID_TIMER_UPDATE_OTHER.
          if (!halfDuplexState || !txState)
          {
              float snr = m_hasSnrEstimate && syncState ? g_snr : NO_SNR_VAL;
              snr = std::min(snr, (float)MAX_SNR_VAL);
              snr = std::max(snr, (float)NO_SNR_VAL);
              m_panelSNR->add_new_sample(snr);
              m_panelSNR->refreshData();
          }
      }
      else
      {
         // Update average magnitudes
         float rxSpectrum[MODEM_STATS_NSPEC];
         memset(rxSpectrum, 0, sizeof(float) * MODEM_STATS_NSPEC);
         bool txNotInFullDuplex = halfDuplexState && txState;
         if (!txNotInFullDuplex)
         {
             while (g_avmag.numUsed() >= MODEM_STATS_NSPEC)
             {
                 g_avmag.read(rxSpectrum, MODEM_STATS_NSPEC);
                 for (int index = 0; index < MODEM_STATS_NSPEC; index++)
                 {
                     g_avmag_waterfall[index] = BETA * g_avmag_waterfall[index] + (1.0 - BETA) * rxSpectrum[index];
                 }
                 memcpy(g_avmag_spectrum, g_avmag_waterfall, sizeof(g_avmag_waterfall));
              }
         }
         else
         {
            // Assume zero spectrum to avoid waterfall artifacts. Note:
            // this display's dB scale runs 0 (loudest) to MIN_MAG_DB
            // (quietest) -- memset()'ing to zero bytes sets every bin to
            // 0.0 dB, the *loudest* possible value, not silence, which
            // painted the waterfall solid instead of blanking it. Fill
            // with MIN_MAG_DB instead so it actually reads as quiet/black.
            std::fill_n(g_avmag_waterfall, MODEM_STATS_NSPEC, MIN_MAG_DB);
            memcpy(g_avmag_spectrum, g_avmag_waterfall, sizeof(g_avmag_waterfall));
         }

         // Synchronize changes with Filter dialog
         if (m_filterDialog != nullptr)
         {
             // Sync Filter dialog as well
             m_filterDialog->syncVolumes();

             if (m_filterDialog->haveVolumesBeenChanged())
             {
                syncSpeakerLevelWithConfiguration();
            }
         }

        // SNR text box and gauge ------------------------------------------------------------

        const bool analog = g_analog.load(std::memory_order_relaxed) != 0;
        const bool transmitting = txState && halfDuplexState;
        const bool canMeasureSnr = !analog && !transmitting && syncState;
        const float snrEstimate = canMeasureSnr ? freedvInterface.getSNREstimate() : NAN;
        if (std::isfinite(snrEstimate))
        {
            // Seed the display on lock so Slow does not average in an old signal or zero.
            g_snr = m_hasSnrEstimate ? m_snrBeta*g_snr + (1.0f - m_snrBeta)*snrEstimate : snrEstimate;
            m_hasSnrEstimate = true;
            lastRxSnrFrequency_ = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get();
            lastRxSnrAt_ = std::chrono::steady_clock::now();
            lastRxSnr_ = static_cast<int>(std::lround(g_snr));
            m_textSNR->SetLabel(wxString::Format(SNR_FORMAT_STR, static_cast<int>(std::lround(g_snr))));
            m_gaugeSNR->SetValue(static_cast<int>(std::lround(std::clamp(g_snr, -5.0f, 40.0f) + 5.0f)));
        }
        else
        {
            m_hasSnrEstimate = false;
            wxString status = m_RxRunning.load(std::memory_order_acquire) ? wxS("\u2014") : _("Modem off");
            if (transmitting) status = _("Transmitting");
            else if (analog) status = _("Analog");
            else if (canMeasureSnr) status = _("Measuring...");
            m_textSNR->SetLabel(status);
            m_gaugeSNR->SetValue(0);
        }

        m_alternativeSNR->UpdateEstimate(m_textSNR->GetLabel(), m_hasSnrEstimate ? g_snr : NAN);

        // Track decoder sync transitions for the statistics and reporting.

        auto state = g_State.load(std::memory_order_acquire);
        if (m_RxRunning.load(std::memory_order_acquire) && !transmitting)
        {
            if (state) 
            {
                if (g_prev_State.load(std::memory_order_acquire) == 0)
                {
                    g_resyncs.fetch_add(1, std::memory_order_relaxed);
                
                    // Auto-reset stats if we've gone long enough since losing sync.
                    // NOTE: m_timeSinceSyncLoss is in milliseconds.
                    if (m_timeSinceSyncLoss >= wxGetApp().appConfiguration.statsResetTimeSecs * 1000)
                    {
                        resetStats_();
                        
                        // Clear RX text to reduce the incidence of incorrect callsigns extracted with
                        // the PSK Reporter callsign extraction logic.
                        m_txtCtrlCallSign->SetValue(EMPTY_STR);
                        m_cboLastReportedCallsigns->SetValue(EMPTY_STR);
                        m_cboLastReportedCallsigns->Enable(m_lastReportedCallsignListView->GetItemCount() > 0);
                        memset(m_callsign, 0, MAX_CALLSIGN);
                        m_pcallsign = m_callsign;
            
                        // Get current time to enforce minimum sync time requirement for PSK Reporter.
                        g_sync_time = time(0);
            
                        freedvInterface.resetReliableText();
                    }
                }
                m_timeSinceSyncLoss = 0;
            }
            else
            {
                // Counts the amount of time since losing sync. Once we exceed
                // wxGetApp().appConfiguration.statsResetTimeSecs, we will reset the stats. 
                m_timeSinceSyncLoss += _REFRESH_TIMER_PERIOD;
            }

        }
        g_prev_State.store(state, std::memory_order_release);

        // The on-air callsign is available locally even when all reporters are disabled.
        {
            const bool reporting = !wxGetApp().m_reporters.empty() &&
                wxGetApp().appConfiguration.reportingConfiguration.reportingEnabled;
            const char* text = freedvInterface.getReliableText();
            assert(text != nullptr);

            wxString wxCallsign; 
            if (text != nullptr && strlen(text) > 0) wxCallsign = text;

            delete[] text;
        
            auto pendingSnr = static_cast<int>(std::lround(g_snr));
            if (wxCallsign.Length() > 0)
            {
                freedvInterface.resetReliableText();

                wxRegEx callsignFormat(CALLSIGN_FORMAT_RGX);
                if (callsignFormat.Matches(wxCallsign))
                {
                    wxString rxCallsign = callsignFormat.GetMatch(wxCallsign, 1);
                    wxString freqString;
                    if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
                    {
                        double freq = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get() / 1000.0;
                        freqString = wxNumberFormatter::ToString(freq, 1);
                    }
                    else
                    {
                        double freq = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get() / 1000000.0;
                        freqString = wxNumberFormatter::ToString(freq, 4);
                    }

                    if ((m_lastReportedCallsignListView->GetItemCount() == 0 || 
                        m_lastReportedCallsignListView->GetItemText(0, 0) != rxCallsign ||
                        m_lastReportedCallsignListView->GetItemText(0, 1) != freqString) ||
                        (m_lastReportedCallsignListView->GetItemCount() > 0 && m_lastReportedCallsignListView->GetItemTextColour(0) == wxColour(160, 160, 160)))
                    {
                        auto currentTime = wxDateTime::Now();
                        wxString currentTimeAsString = EMPTY_STR;
                        
                        if (wxGetApp().appConfiguration.reportingConfiguration.useUTCForReporting)
                        {
                            currentTime = currentTime.ToUTC();
                        }
                        currentTimeAsString.Printf(CURRENT_TIME_FORMAT_STR, currentTime.FormatISODate(), currentTime.FormatISOTime());
                        
                        auto index = m_lastReportedCallsignListView->InsertItem(0, rxCallsign, 0);
                        m_lastReportedCallsignListView->SetItem(index, 1, freqString);
                        m_lastReportedCallsignListView->SetItem(index, 2, currentTimeAsString);

                        // Make sure all columns are wide enough to show contents
                        m_lastReportedCallsignListView->SetColumnWidth(0, getIdealStationsHeardColumnLength_(0));
                        m_lastReportedCallsignListView->SetColumnWidth(1, getIdealStationsHeardColumnLength_(1));
                        m_lastReportedCallsignListView->SetColumnWidth(2, getIdealStationsHeardColumnLength_(2));
                    }
                    
                    wxString snrAsString;
                    snrAsString.Printf(SNR_FORMAT_STR_NO_DB, g_snr);
                    auto index = m_lastReportedCallsignListView->GetTopItem();
                    m_lastReportedCallsignListView->SetItem(index, 3, snrAsString);
                    m_lastReportedCallsignListView->SetColumnWidth(3, getIdealStationsHeardColumnLength_(3));
                    
                    m_cboLastReportedCallsigns->SetText(rxCallsign);
                    bannerReceivedCallsign_ = rxCallsign;
                    m_panelWaterfall->SetPassageCall(rxCallsign);
                    bannerReceivedFrequency_ = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency.get();
                    const auto receivedAt = std::chrono::steady_clock::now();
                    bannerCallsignUntil_ = receivedAt + std::chrono::milliseconds(2500);
                    lastAirContact_ = {rxCallsign, bannerReceivedFrequency_, std::nullopt};
                    if (lastRxSnrFrequency_ == bannerReceivedFrequency_ &&
                        receivedAt - lastRxSnrAt_ <= std::chrono::seconds(2))
                        lastAirContact_.snr = lastRxSnr_;
                    m_cboLastReportedCallsigns->Enable(m_lastReportedCallsignListView->GetItemCount() > 0);
           
                    if (reporting && wxGetApp().rigFrequencyController &&
                        (!horizonLogCatEndpoint_.empty() ||
                         wxGetApp().appConfiguration.rigControlConfiguration.hamlibUseForPTT))
                        wxGetApp().rigFrequencyController->requestCurrentFrequencyMode();

                    int64_t freq = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency;

                    // Only report if there's a valid reporting frequency and if we're not playing 
                    // a recording through ourselves (to avoid false reports).
                    if (reporting && freq > 0 && !g_playFileFromRadio.load(std::memory_order_acquire))
                    {
                        const auto pendingCallsign = rxCallsign.ToStdString();
                        long long freqLongLong = freq;
                        log_info(
                            "Reporting callsign %s @ SNR %d, freq %lld to reporting services.\n", 
                            pendingCallsign.c_str(), 
                            pendingSnr,
                            freqLongLong);
        
                        for (auto& obj : wxGetApp().m_reporters)
                        {
                            obj->addReceiveRecord(
                                pendingCallsign,
                                freedvInterface.getCurrentModeStr(),
                                freq,
                                pendingSnr);
                        }
                    }
                }
            }
            else if (reporting && !publicReportingPaused_ &&
                wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnabled &&
                wxGetApp().m_sharedReporterObject && 
                syncState)
            {               
                // Special case for RADE--report '--' for callsign so we can
                // at least report that we're receiving *something*.
                int64_t freq = wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency;

                // Only report if there's a valid reporting frequency and if we're not playing 
                // a recording through ourselves (to avoid false reports).
                wxGetApp().m_reportCounter = (wxGetApp().m_reportCounter + 1) % 10;
                if (freq > 0 && wxGetApp().m_reportCounter == 0)
                {
                    wxGetApp().m_reportCounter = 0;
                    if (!g_playFileFromRadio.load(std::memory_order_acquire))
                    {                
                        wxGetApp().m_sharedReporterObject->addReceiveRecord(
                            "",
                            freedvInterface.getCurrentModeStr(),
                            freq,
                            pendingSnr
                        );
                    }
                }
            }
        }
    
        // Run time update of EQ filters -----------------------------------

        g_mutexProtectingCallbackData.Lock();

        bool micEqEnableOld = g_rxUserdata->micInEQEnable.load(std::memory_order_relaxed);
        bool spkrEqEnableOld = g_rxUserdata->spkOutEQEnable.load(std::memory_order_relaxed);

        if (m_newMicInFilter.load(std::memory_order_relaxed) || m_newSpkOutFilter.load(std::memory_order_relaxed) ||
            micEqEnableOld != wxGetApp().appConfiguration.filterConfiguration.micInChannel.eqEnable ||
            spkrEqEnableOld != wxGetApp().appConfiguration.filterConfiguration.spkOutChannel.eqEnable) {
            
            deleteEQFilters(g_rxUserdata);
        
            g_rxUserdata->micInEQEnable.store(wxGetApp().appConfiguration.filterConfiguration.micInChannel.eqEnable, std::memory_order_relaxed);
            g_rxUserdata->spkOutEQEnable.store(wxGetApp().appConfiguration.filterConfiguration.spkOutChannel.eqEnable, std::memory_order_relaxed);

            if (m_newMicInFilter.load(std::memory_order_relaxed) || m_newSpkOutFilter.load(std::memory_order_relaxed))
            {
                if (g_nSoundCards.load(std::memory_order_relaxed) == 1)
                {
                    designEQFilters(g_rxUserdata, wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.sampleRate, 0);
                }
                else
                {   
                    designEQFilters(g_rxUserdata, wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.sampleRate, wxGetApp().appConfiguration.audioConfiguration.soundCard2In.sampleRate);
                }
            }

            m_newMicInFilter.store(false, std::memory_order_relaxed);
            m_newSpkOutFilter.store(false, std::memory_order_relaxed);
        }
        g_mutexProtectingCallbackData.Unlock();

        // update stats on main page
        wxString modeString; 
        const auto* rxMode = freedvInterface.getCurrentRxModeStr();
        modeString = strcmp(rxMode, FreeDVInterface::Modes[0]) == 0 ?
            MODE_RADE_FORMAT_STR : wxString::Format(MODE_FORMAT_STR, rxMode);
        bool relayout = 
            m_textCurrentDecodeMode->GetLabel() != modeString &&
            !realigned_;
        m_textCurrentDecodeMode->SetLabel(modeString);
        if (relayout)
        {
            // XXX - force resize events to make mode string re-center itself.
            wxSize minSize = GetSize();
            auto w = minSize.GetWidth();
            auto h = minSize.GetHeight();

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
            
            realigned_ = true;
        }

        wxString freqOffset = wxString::Format(FRQ_OFF_FMT, freedvInterface.getCurrentRxModemOffset());
        m_textFreqOffset->SetLabel(freqOffset);

        m_textBits->SetLabel(BITS_UNK_LABEL);
        m_textErrors->SetLabel(ERRS_UNK_LABEL);
        m_textBER->SetLabel(BER_UNK_LABEL);
        m_textSyncMetric->SetLabel(SYNC_UNK_LABEL);
        m_textCodec2Var->SetLabel(VAR_UNK_LABEL);
        m_textClockOffset->SetLabel(CLK_OFF_UNK_LABEL);

        /* FIFO and PortAudio under/overflow debug counters */
        if (optionsDlg != nullptr)
        {
            optionsDlg->DisplayFifoPACounters();
        }

    
        // Voice Keyer state machine
        VoiceKeyerProcessEvent(VK_DT);
    }
    
    if (timerId == ID_TIMER_DEMOD_IN && !txState && m_RxRunning.load(std::memory_order_acquire))
    {
        // Level meter, RX: peak level of the radio's audio. Peak reading,
        // instant attack, then decays the linear peak by LEVEL_BETA per tick.
        int maxDemodIn = 0;
        for(int i=0; i<WAVEFORM_PLOT_BUF; i++)
        {
            if (maxDemodIn < abs(demodInPlotSamples[i]))
            {
                maxDemodIn = abs(demodInPlotSamples[i]);
            }
        }

        if (maxDemodIn > m_maxLevel)
            m_maxLevel = maxDemodIn;

        float maxScaled = m_maxLevel == 0 ? -LEVEL_GAUGE_MIN_DB : 20.0f * std::log10((float)m_maxLevel/32767.0f); // log(0) is undefined
        m_gaugeLevel->SetZoneColours(false);
        m_gaugeLevel->SetLevelDb(maxScaled);
        m_maxLevel *= LEVEL_BETA;
    }
    else if (timerId == ID_TIMER_LEVEL_METER_TX && txState)
    {
        // Level meter, TX: peak level of the mic audio after input gain, read from the
        // sound card callback rather than the TX pipeline (whose input
        // arrives in bursts paced by the modem's frame size). PPM-style
        // ballistics: instant attack, constant dB/sec decay. While a file
        // plays in place of the mic (e.g. the voice keyer), the file's level
        // is shown instead.
        bool playingFile = g_playFileToMicIn.load(std::memory_order_acquire);
        GenericFIFO<short>& levelFifo = playingFile ? g_levelMeterTxVkFifo : g_levelMeterTxRawFifo;
        (playingFile ? g_levelMeterTxRawFifo : g_levelMeterTxVkFifo).reset();
        int available = levelFifo.numUsed();
        int toRead = std::min(available, LEVEL_METER_TX_RAW_BUF_MAX);
        int maxSpeechIn = 0;
        if (toRead > 0 && levelFifo.read(speechInRawSamplesTxLevel, toRead) == 0)
        {
            for (int i = 0; i < toRead; i++)
            {
                if (maxSpeechIn < abs(speechInRawSamplesTxLevel[i]))
                {
                    maxSpeechIn = abs(speechInRawSamplesTxLevel[i]);
                }
            }
        }

        float instantDb = maxSpeechIn == 0 ? -LEVEL_GAUGE_MIN_DB : 20.0f * std::log10((float)maxSpeechIn/32767.0f); // log(0) is undefined
        if (!playingFile && maxSpeechIn > 0)
        {
            instantDb += wxGetApp().appConfiguration.micInputGainDb.get();
        }
        if (instantDb > m_maxLevelDbTx)
        {
            m_maxLevelDbTx = instantDb;
        }
        else
        {
            m_maxLevelDbTx -= LEVEL_METER_TX_DECAY_DB_PER_SEC * LEVEL_METER_TX_REFRESH_PERIOD_SEC;
            if (m_maxLevelDbTx < -LEVEL_GAUGE_MIN_DB)
            {
                m_maxLevelDbTx = -LEVEL_GAUGE_MIN_DB;
            }
        }

        m_gaugeLevel->SetZoneColours(true);
        m_gaugeLevel->SetLevelDb(m_maxLevelDbTx);

        // AGC gain plot (evaluation aid, see AGC_GAIN_PLOT_* in defines.h).
        m_panelAgcGain->add_new_sample(g_agcAppliedGainDb.load(std::memory_order_relaxed));
        m_panelAgcGain->refreshData();
    }
    else if (timerId == ID_TIMER_LEVEL_METER_TX)
    {
        // Not transmitting: discard what the mic callback (or a file playing
        // to the mic) captured so the next transmission doesn't start by
        // displaying stale audio.
        g_levelMeterTxRawFifo.reset();
        g_levelMeterTxVkFifo.reset();
    }
}
#endif

void MainFrame::topFrame_OnClose( wxCloseEvent& event )
{
    if (terminating_)
    {
        // A previous close request already kicked off the async RX/PTT
        // shutdown below, which calls Destroy() itself once done (see
        // OnTogBtnOnOff()) -- nothing left to do here. This guards more than
        // just the m_reporterDialog dereference below: m_RxRunning isn't
        // cleared until deep inside that shutdown (stopRxStream(), called
        // after the rig-disconnect code), so a repeat close request arriving
        // first would otherwise fall into the `if (m_RxRunning)` block again
        // and re-enter OnTogBtnOnOff() a second time concurrently with the
        // shutdown already in progress.
        return;
    }

    if (modemTransition_)
    {
        closeAfterModemTransition_ = true;
        if (event.CanVeto()) event.Veto();
        return;
    }

    if (closingReporterDialog_)
    {
        // Another request to close (say, a second click on the close button)
        // while the one before it waits below for the Reporter dialog's last
        // messages. Going on would destroy the dialog, and this window, out
        // from under that one, which finishes closing by itself.
        if (event.CanVeto())
        {
            event.Veto();
        }
        return;
    }

#if defined(WIN32)
    StopBluetoothPtt();
#endif
    DestroyReporterPane();

    if (m_RxRunning.load(std::memory_order_acquire))
    {
        if (m_btnTogPTT->GetValue())
        {
            // Stop PTT first
            togglePTT();
        }
        
        // Stop execution.
        terminating_ = true;
        wxCommandEvent* offEvent = new wxCommandEvent(wxEVT_COMMAND_TOGGLEBUTTON_CLICKED, m_togBtnOnOff->GetId());
        offEvent->SetEventObject(m_togBtnOnOff);
        m_togBtnOnOff->SetValue(false);
        OnTogBtnOnOff(*offEvent);
        delete offEvent;
    } 
    else
    {
        TopFrame::topFrame_OnClose(event);
    }
}

//-------------------------------------------------------------------------
// OnExit()
//-------------------------------------------------------------------------
void MainFrame::OnExit(wxCommandEvent&)
{
    Close();
}

void MainFrame::connectCatReadout_(bool reconfigure)
{
    auto& app = wxGetApp();
    if (reconfigure)
    {
        auto old = std::move(app.rigFrequencyController);
        if (old) old->disconnect();
        old.reset();
        actualCatFrequency_ = 0;
        actualRadioMode_ = IRigFrequencyController::UNKNOWN;
        requestedCatFrequency_ = 0;
        updateEscherRadioGuard_();
        catTuningUnconfirmed_ = false;
    }
    if (app.rigFrequencyController || terminating_) return;
    auto& config = app.appConfiguration.rigControlConfiguration;
#ifdef WIN32
    if (horizonLogCatEndpoint_.empty() && config.useOmniRig.get())
    {
        OpenOmniRig();
        return;
    }
#endif
    if (!horizonLogCatEndpoint_.empty() || config.hamlibUseForPTT.get())
        OpenHamlibRig();
}

void MainFrame::performFreeDVOn_()
{
    log_debug("Start .....");
    isModemRunning.store(false, std::memory_order_release);
    endingTx.store(false, std::memory_order_release);
    g_voice_keyer_tx.store(false, std::memory_order_release);
    g_tx.store(false, std::memory_order_release);

    // Nothing from a previous session should keep RX muted.
    g_rxMutedUntilNs.store(0, std::memory_order_release);
    
    m_timeSinceSyncLoss = 0;
    syncState_ = false;

    executeOnUiThreadAndWait_([&]() 
    {
        // Blank out spectrum plots. Note: this display's dB scale runs 0
        // (loudest) to MIN_MAG_DB (quietest) -- memset()'ing to zero bytes
        // sets every bin to 0.0 dB, the *loudest* possible value, not
        // silence. Fill with MIN_MAG_DB instead so it actually reads as
        // quiet/black.
        m_panelWaterfall->ClearHistory();
        std::fill_n(g_avmag_waterfall, MODEM_STATS_NSPEC, MIN_MAG_DB);
        std::fill_n(g_avmag_spectrum, MODEM_STATS_NSPEC, MIN_MAG_DB);

        // Reset plot FIFOs
        g_plotDemodInFifo.reset();
        g_plotSpeechOutFifo.reset();
        g_levelMeterTxRawFifo.reset();
        g_plotSpeechInFifoAfterAGC.reset();

        m_txtCtrlCallSign->SetValue(wxT(""));
        m_lastReportedCallsignListView->DeleteAllItems();
        restoreCallsignListFromCsv_();
        m_cboLastReportedCallsigns->Enable(m_lastReportedCallsignListView->GetItemCount() > 0);
        m_cboLastReportedCallsigns->SetText(wxT(""));
        bannerReceivedCallsign_.clear();

        m_logQSO->Disable();
    });
    
    memset(m_callsign, 0, MAX_CALLSIGN);
    m_pcallsign = m_callsign;

    freedvInterface.resetReliableText();
    RadioText::modem.clear();
    
    //
    // Start Running -------------------------------------------------
    //

    vk_state = VK_IDLE;

    wxString neuralCall;
    wxString neuralGrid;
    // modify some button states when running
    executeOnUiThreadAndWait_([&]() 
    {
        m_textSync->Enable();
        m_textCurrentDecodeMode->Enable();
        
        // Default voice keyer sample rate to 8K. The exact voice keyer
        // sample rate will be determined when the .wav file is loaded.
        g_sfTxFs.store(FS, std::memory_order_release);
    
        freedvInterface.start(wxGetApp().appConfiguration.fifoSizeMs, true,
            wxGetApp().appConfiguration.debugVerbose, SelectedModemMode());
        if (freedvInterface.neuralMode())
        {
            auto& config = wxGetApp().appConfiguration.reportingConfiguration;
            neuralCall = config.reportingCallsign->Upper();
            neuralGrid = config.reportingGridSquare->Upper();
        }

        // The on-air RADEV2 ID is independent of internet reporting.
        if (wxGetApp().appConfiguration.reportingConfiguration.reportingEnabled ||
            std::strcmp(freedvInterface.getCurrentTxModeStr(), "RADEV2") == 0)
        {
            const auto call = wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign->Upper();
            freedvInterface.setReliableText((std::strcmp(freedvInterface.getCurrentTxModeStr(), "RADEV2") == 0
                ? call : call.Left(8)).utf8_str());
        }

        const auto [logHost, logPort] = QsoLogDestination();
        if (!logHost.empty() && HorizonLogLink::ValidPort(logPort))
            wxGetApp().logger = std::make_shared<WSJTXNetworkLogger>(logHost, logPort);
        else
            wxGetApp().logger.reset();

        lastAirContact_ = {};
        lastRxSnrAt_ = {};
        g_error_hist = new short[MODEM_STATS_NC_MAX*2];
        g_error_histn = new short[MODEM_STATS_NC_MAX*2];
        int i;
        for(i=0; i<2*MODEM_STATS_NC_MAX; i++) {
            g_error_hist[i] = 0;
            g_error_histn[i] = 0;
        }

        log_debug("freedv_get_n_speech_samples(tx): %d", freedvInterface.getTxNumSpeechSamples());
        log_debug("freedv_get_speech_sample_rate(tx): %d", freedvInterface.getTxSpeechSampleRate());
    
        // adjust spectrum and waterfall freq scaling base on mode
        m_panelSpectrum->setFreqScale(MODEM_STATS_NSPEC*((float)MAX_F_HZ/(FS/2)));
        m_panelWaterfall->setFs(FS);
    });

    if (freedvInterface.neuralMode())
    {
        try
        {
            freedvInterface.prepareNeural(neuralCall.utf8_str(), neuralGrid.utf8_str(), g_State);
        }
        catch (const std::exception& error)
        {
            log_error("Voice modem startup: %s", error.what());
            executeOnUiThreadAndWait_([this]() {
                wxMessageBox(_("Could not start the voice modem. Check the installed models and your station ID."),
                    _("Modem startup"), wxOK | wxICON_ERROR, this);
            });
            return;
        }
    }

#ifdef HORIZON_NBTV
    if (freedvInterface.voiceImageMode())
    {
        bool prepared = false;
        try
        {
            prepared = freedvInterface.prepareVoiceImage(
                +[]() FREEDV_NONBLOCKING { return &g_State; });
        }
        catch (const std::exception& error)
        {
            log_error("NBeeTV startup: %s", error.what());
        }
        if (!prepared)
        {
            executeOnUiThreadAndWait_([this]() {
                wxMessageBox(_("Could not initialize NBeeTV. Check that the nbtv-models folder from the installer is complete and readable."),
                    _("NBeeTV startup"), wxOK | wxICON_ERROR, this);
            });
            return;
        }
    }
#endif

    g_State.store(0, std::memory_order_release);
    g_prev_State.store(0, std::memory_order_release);
    g_snr = 0.0;
    g_half_duplex.store(wxGetApp().appConfiguration.halfDuplexMode, std::memory_order_release);

    m_pcallsign = m_callsign;
    memset(m_callsign, 0, sizeof(m_callsign));

    m_maxLevel = 0;
    m_maxLevelDbTx = -LEVEL_GAUGE_MIN_DB;
    executeOnUiThreadAndWait_([&]() 
    {
        m_gaugeLevel->Reset();
        
        if (wxGetApp().logger != nullptr)
        {
            m_logQSO->Enable(true);
        }
    });
    
    // attempt to start sound cards and tx/rx processing
    std::promise<bool> tmpPromise;
    std::future<bool> tmpFuture = tmpPromise.get_future();

    // Note: this executes on the UI thread as macOS may need to display popups
    // to process this request.
    CallAfter([&]() {
        VerifyMicrophonePermissions(tmpPromise);
    });

    tmpFuture.wait();
    
    if (tmpFuture.get())
    {
        bool soundCardSetupValid = false;
        executeOnUiThreadAndWait_([&]() {
            soundCardSetupValid = validateSoundCardSetup();
        });
        
        if (soundCardSetupValid)
        {
            // The reporter list is used from the UI thread, so it's only
            // changed there.
            executeOnUiThreadAndWait_([&]() {
                wxGetApp().m_reporters.clear();
            });
            
            startRxStream();

            if (m_RxRunning.load(std::memory_order_acquire))
            {
                // Enable Tune button if TX is valid.
                if (g_nSoundCards.load(std::memory_order_acquire) > 1)
                {
                    executeOnUiThreadAndWait_([&]() {
                        m_btnTogTune->Enable(true);
                    });
                }

                executeOnUiThreadAndWait_([this]() {
                    connectCatReadout_();
                    auto& app = wxGetApp();
                    auto& config = app.appConfiguration.rigControlConfiguration;
                    if (!config.hamlibUseForPTT.get() && config.useSerialPTT.get())
                        OpenSerialPort();
                    if (!app.rigPttController &&
                        (config.hamlibUseForPTT.get()
#ifdef WIN32
                         || (config.useOmniRig.get() && horizonLogCatEndpoint_.empty())
#endif
                        ))
                        app.rigPttController = std::dynamic_pointer_cast<IRigPttController>(app.rigFrequencyController);
                });

                // Initialize PSK Reporter reporting.
                if (freedvInterface.neuralMode() && wxGetApp().m_sharedReporterObject)
                    wxGetApp().m_sharedReporterObject->hideFromView();

                if (wxGetApp().appConfiguration.reportingConfiguration.reportingEnabled && !freedvInterface.neuralMode())
                {        
                    if (wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign->ToStdString() == "" || wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare->ToStdString() == "")
                    {
                        executeOnUiThreadAndWait_([&]() 
                        {
                            wxMessageBox(_("Reporting requires a valid callsign and grid square in Tools->Settings. Reporting will be disabled."), _("Error"), wxOK | wxICON_ERROR, this);
                        });
                    }
                    else
                    {
                        std::vector<std::shared_ptr<IReporter>> reporters;
                        auto csvPath = wxGetApp().appConfiguration.reportingConfiguration.csvLogFilePath.get();
                        reporters.push_back(std::make_shared<CsvReporter>(csvPath.ToStdString()));

                        if (wxGetApp().appConfiguration.reportingConfiguration.udpBroadcastEnabled)
                        {
                            auto udpBroadcastReporter = std::make_shared<UdpReporter>(
                                wxGetApp().appConfiguration.reportingConfiguration.udpBroadcastAddress->ToStdString(),
                                wxGetApp().appConfiguration.reportingConfiguration.udpBroadcastPort);
                            reporters.push_back(udpBroadcastReporter);
                        }

                        executeOnUiThreadAndWait_([&]() 
                        {
                            wxGetApp().m_reporters = std::move(reporters);

                            for (auto& obj : wxGetApp().m_reporters)
                            {
                                obj->transmit(freedvInterface.getCurrentTxModeStr(), g_tx.load(std::memory_order_acquire));
                                obj->freqChange(wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency);
                            }
                            refreshPublicReporting_(true);
                            m_pskReporterTimer.Start(5 * 60 * 1000);
                        });
                    }
                }
                else
                {
                    executeOnUiThreadAndWait_([&]() {
                        wxGetApp().m_reporters.clear();
                    });
                }

                if (wxGetApp().appConfiguration.rigControlConfiguration.useSerialPTTInput)
                {
                    OpenPTTInPort();
                }

                executeOnUiThreadAndWait_([&]() 
                {
                    m_sliderMicSpkrLevel->Enable(true);

        #ifdef _USE_TIMER
                    m_plotTimer.Start(_REFRESH_TIMER_PERIOD, wxTIMER_CONTINUOUS);
                    m_plotWaterfallTimer.Start(_REFRESH_TIMER_PERIOD, wxTIMER_CONTINUOUS);
                    m_plotSpectrumTimer.Start(_REFRESH_TIMER_PERIOD, wxTIMER_CONTINUOUS);
                    m_plotSpeechInTimer.Start(_REFRESH_TIMER_PERIOD, wxTIMER_CONTINUOUS);
                    m_levelMeterTxTimer.Start(LEVEL_METER_TX_REFRESH_TIMER_PERIOD, wxTIMER_CONTINUOUS);
                    m_plotSpeechOutTimer.Start(_REFRESH_TIMER_PERIOD, wxTIMER_CONTINUOUS);
                    m_plotDemodInTimer.Start(_REFRESH_TIMER_PERIOD, wxTIMER_CONTINUOUS);
                    m_plotSNRTimer.Start(_REFRESH_TIMER_PERIOD, wxTIMER_CONTINUOUS);


        #endif // _USE_TIMER
                });

                isModemRunning.store(true, std::memory_order_release);
            }
        }
    }
    else
    {
        executeOnUiThreadAndWait_([&]() 
        {
            wxMessageBox(_("Microphone permissions must be granted to FreeDV for it to function properly."), _("Error"), wxOK | wxICON_ERROR, this);
        });
    }
}

void MainFrame::performFreeDVOff_(bool switchingMode)
{
    log_debug("Stop .....");
    
    //
    // Stop Running -------------------------------------------------
    //

    isModemRunning.store(false, std::memory_order_release);

#ifdef _USE_TIMER
    executeOnUiThreadAndWait_([&]() 
    {
        // Disable Tune mode if needed
        if (m_btnTogTune->GetValue())
        {
            m_btnTogTune->SetValue(false);
            
            // Ensures that Tune button actions are actually run to stop transmitting the tone.
            wxCommandEvent tmpEvent;
            OnTogBtnTune(tmpEvent);
        }
        
        m_sliderMicSpkrLevel->Enable(false);
        m_btnTogTune->Enable(false);
        m_hasSnrEstimate = false;
        m_textSNR->SetLabel(NO_SNR_LABEL);
        m_gaugeSNR->SetValue(0);
        m_alternativeSNR->ClearHistory();
        m_alternativeSNR->UpdateEstimate(NO_SNR_LABEL, NAN);

        m_plotTimer.Stop();
        m_plotWaterfallTimer.Stop();
        m_plotSpectrumTimer.Stop();
        m_plotSpeechInTimer.Stop();
        m_levelMeterTxTimer.Stop();
        m_plotSpeechOutTimer.Stop();
        m_plotDemodInTimer.Stop();
        m_plotSNRTimer.Stop();
        m_pskReporterTimer.Stop();

    });
#endif // _USE_TIMER
    
    // always end with PTT in rx state
    if (wxGetApp().rigPttController != nullptr && wxGetApp().rigPttController->isConnected())
    {
        wxGetApp().rigPttController->ptt(false);
        if (wxGetApp().rigPttController != std::dynamic_pointer_cast<IRigPttController>(wxGetApp().rigFrequencyController))
            wxGetApp().rigPttController->disconnect();
    }
    // Dropping the last shared_ptr reference below runs the controller's
    // destructor, which blocks until the rig actually finishes
    // disconnecting. Against an unresponsive radio (e.g. powered off, via
    // rigctld) that can take far longer than Hamlib's own client-side
    // timeout/retry settings suggest, since those don't bound however long
    // rigctld itself waits on the physical radio it's talking to. Move the
    // last reference onto a detached thread so that wait can't hold up
    // turning the modem off (or app shutdown) -- the controller stays
    // alive exactly as long as it needs to, just off to the side rather
    // than blocking here. The associated future lets a terminating shutdown
    // (see OnTogBtnOnOff()) wait a bounded amount of time for this to finish
    // before the process exits out from under the thread.
    std::promise<void> pttDisconnectProm;
    rigPttDisconnectFuture_ = pttDisconnectProm.get_future();
    std::thread([ptr = std::move(wxGetApp().rigPttController), prom = std::move(pttDisconnectProm)]() mutable
    {
        SetThreadName("RigPttDisconnect");
        ptr = nullptr;
        prom.set_value();
    }).detach();

    if (wxGetApp().appConfiguration.rigControlConfiguration.useSerialPTTInput)
    {
        ClosePTTInPort();
    }
    
    executeOnUiThreadAndWait_([&]() 
    {
        m_btnTogPTT->SetValue(false);
        VoiceKeyerProcessEvent(VK_SPACE_BAR);
    });
    
    stopRxStream();
         
    executeOnUiThreadAndWait_([&]()
    {
        hamDvReporter_.stop();
        wxGetApp().m_reporters.clear();
        if (!switchingMode && wxGetApp().m_sharedReporterObject)
        {
            wxGetApp().m_sharedReporterObject->hideFromView();
        }
    });
    
    // FreeDV clean up
    delete[] g_error_hist;
    delete[] g_error_histn;
    freedvInterface.stop();
    
    m_newMicInFilter.store(true, std::memory_order_release);
    m_newSpkOutFilter.store(true, std::memory_order_release);
    
    wxGetApp().logger = nullptr;

    executeOnUiThreadAndWait_([&]() 
    {
        m_togBtnAnalog->Disable();
        m_btnTogPTT->Disable();
        
        m_logQSO->Enable(canLogQso_());

        // Make sure QSY button becomes disabled after stop.
        if (m_reporterDialog != nullptr)
        {
            m_reporterDialog->refreshQSYButtonState();
        }
    });
}

//-------------------------------------------------------------------------
// OnTogBtnOnOff()
//-------------------------------------------------------------------------
void MainFrame::OnTogBtnOnOff(wxCommandEvent&)
{
    if (!m_togBtnOnOff->IsEnabled()) return;

    modemTransition_ = true;
    m_togBtnOnOff->SetLabel(m_RxRunning.load(std::memory_order_acquire) ? _("Stopping modem...") : _("Starting modem..."));
    m_togBtnOnOff->SetFocus();
    
    // Disable buttons while on/off is occurring
    m_togBtnOnOff->Enable(false);
    m_togBtnAnalog->Enable(false);
    m_btnTogPTT->Enable(false);
        
#if defined(WIN32)
    // The button may not start a transmission while the modem is stopping.
    StopBluetoothPtt();
#endif
    // we are attempting to start

    if (!m_RxRunning.load(std::memory_order_acquire))
    {
        std::thread onOffExec([this]() 
        {
            SetThreadName("TurningOn");

            performFreeDVOn_();
            
            if (!m_RxRunning.load(std::memory_order_acquire))
            {
                // Startup failed.
                performFreeDVOff_();
            }

            // On/Off actions complete, re-enable button.
            CallAfter([this]() {
                bool txEnabled = 
                    m_RxRunning.load(std::memory_order_acquire) && 
                    !wxGetApp().appConfiguration.reportingConfiguration.freedvReporterForceReceiveOnly &&
                    (g_nSoundCards.load(std::memory_order_acquire) == 2);
                
                m_togBtnAnalog->Enable(m_RxRunning.load(std::memory_order_acquire));
                m_btnTogPTT->Enable(txEnabled);
                if (optionsDlg != nullptr)
                {
                    optionsDlg->setSessionActive(m_RxRunning.load(std::memory_order_acquire));
                }

                const bool running = m_RxRunning.load(std::memory_order_acquire);
                m_togBtnOnOff->SetLabel(running ? _("Modem active  |  &Stop") : _("&Start Modem"));
                SetModemControlColors(running, g_analog.load(std::memory_order_relaxed) != 0);
                m_togBtnOnOff->SetValue(running);
                modemTransition_ = false;
                m_togBtnOnOff->Enable(true);

#if defined(WIN32)
                if (txEnabled && !terminating_)
                    StartBluetoothPtt();
#endif
                // On some systems the Report Frequency box ends up getting
                // focus after clicking on Start. This causes the frequency
                // to never update. To avoid this, we force focus to be elsewhere
                // in the window.
                m_auiNbookCtrl->SetFocus();
                if (closeAfterModemTransition_) Close();
            });
        });
        onOffExec.detach();
    }
    else
    {
        const bool changingMode = !pendingModemMode_.empty();
        std::thread onOffExec([this, changingMode]()
        {
            SetThreadName("TurningOff");

            performFreeDVOff_(changingMode);

            if (terminating_)
            {
                // We're about to destroy the frame and let the process exit,
                // which would kill the detached rig-disconnect threads from
                // performFreeDVOff_() mid-flight if a slow/unresponsive rig
                // hasn't finished with them yet -- e.g. a queued ptt(false)
                // might never reach the radio. Give them a bounded chance to
                // finish first; an unresponsive rig still can't hang shutdown
                // indefinitely, it just gets abandoned after the grace period.
                auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                if (rigPttDisconnectFuture_.valid())
                {
                    rigPttDisconnectFuture_.wait_until(deadline);
                }
                if (rigFreqDisconnectFuture_.valid())
                {
                    rigFreqDisconnectFuture_.wait_until(deadline);
                }
            }

            const bool readyToRestart = !changingMode || !rigPttDisconnectFuture_.valid() ||
                rigPttDisconnectFuture_.wait_for(std::chrono::seconds(2)) == std::future_status::ready;

            // On/Off actions complete, re-enable button.
            CallAfter([this, readyToRestart]() {
                m_togBtnAnalog->Enable(m_RxRunning.load(std::memory_order_acquire));
                m_btnTogPTT->Enable(m_RxRunning.load(std::memory_order_acquire));
                if (optionsDlg != nullptr)
                {
                    optionsDlg->setSessionActive(m_RxRunning.load(std::memory_order_acquire));
                }
                m_togBtnOnOff->SetValue(m_RxRunning.load(std::memory_order_acquire));
                m_togBtnOnOff->SetLabel(_("&Start Modem"));
                SetModemControlColors(false, g_analog.load(std::memory_order_relaxed) != 0);
                modemTransition_ = false;
                m_togBtnOnOff->Enable(true);

                if (terminating_)
                {
                    Destroy();
                }
                else if (closeAfterModemTransition_) Close();
                else if (!pendingModemMode_.empty())
                {
                    const auto mode = std::exchange(pendingModemMode_, wxString{}).ToStdString();
                    const auto reporterFrequency = std::exchange(pendingReporterFrequency_, uint64_t{0});
                    if (reporterFrequency && (!readyToRestart || !canTuneCat_() || !CanChangeModemMode()))
                    {
                        SetStatusText(_("Reporter tuning cancelled. Check the CAT connection and RX state."));
                        return;
                    }
                    SelectModemMode(mode.c_str());
                    if (reporterFrequency && (std::strcmp(mode.c_str(), SelectedModemMode()) != 0 ||
                        !TuneReporterFrequency(reporterFrequency)))
                    {
                        SetStatusText(_("Reporter tuning cancelled. Check the CAT connection and RX state."));
                        return;
                    }
                    if (readyToRestart)
                    {
                        wxCommandEvent event;
                        OnTogBtnOnOff(event);
                    }
                    else
                    {
                        if (wxGetApp().m_sharedReporterObject)
                            wxGetApp().m_sharedReporterObject->hideFromView();
                        SetStatusText(_("The modem is stopped. Wait for the radio connection to close, then start the modem."));
                    }
                }
            });
        });
        onOffExec.detach();
    }
}

//-------------------------------------------------------------------------
// stopRxStream()
//-------------------------------------------------------------------------
void MainFrame::stopRxStream()
{
    std::unique_lock<std::recursive_mutex> lk(stoppingMutex);

    if(m_RxRunning.load(std::memory_order_acquire))
    {
        StopLowLatencyActivity();

        m_RxRunning.store(false, std::memory_order_release);

        if (m_txThread)
        {
            m_txThread->stop();
            
            if (txInSoundDevice)
            {
                txInSoundDevice->stop();
                txInSoundDevice.reset();
            }
            
            if (txOutSoundDevice)
            {
                txOutSoundDevice->stop();
                txOutSoundDevice.reset();
            }
            
            m_txThread = nullptr;

            // The TX thread saved the leveler's final gain state into the
            // in-memory config as it exited; write it out now. Flush() so
            // it reaches disk on every Stop, not only at app exit. This
            // reads settings the UI thread can change while we're stopping
            // (e.g. the reporting frequency, as the radio goes back to where
            // it was before Start), so do it there. At exit we're already
            // on the UI thread and waiting for it would never return.
            auto saveConfig = [&]() {
                wxGetApp().appConfiguration.save(pConfig);
                pConfig->Flush();
            };
            if (wxIsMainThread())
            {
                saveConfig();
            }
            else
            {
                executeOnUiThreadAndWait_(saveConfig);
            }
        }

        if (m_rxThread)
        {
            m_rxThread->stop();
            
            if (rxInSoundDevice)
            {
                rxInSoundDevice->stop();
                rxInSoundDevice.reset();
            }
        
            if (rxOutSoundDevice)
            {
                rxOutSoundDevice->stop();
                rxOutSoundDevice.reset();
            }
            
            m_rxThread = nullptr;
        }

        wxGetApp().linkStep = nullptr;
        destroy_fifos();
        
        // Free memory allocated for filters.
        m_newMicInFilter.store(true, std::memory_order_relaxed);
        m_newSpkOutFilter.store(true, std::memory_order_relaxed);
        deleteEQFilters(g_rxUserdata);
        delete g_rxUserdata;
        
        auto engine = AudioEngineFactory::GetAudioEngine();
        engine->stop();
        engine->setOnEngineError(nullptr, nullptr);
    }
}

void MainFrame::destroy_fifos(void)
{
    if (g_rxUserdata->infifo1) delete g_rxUserdata->infifo1;
    if (g_rxUserdata->outfifo1) delete g_rxUserdata->outfifo1;
    if (g_rxUserdata->infifo2) delete g_rxUserdata->infifo2;
    if (g_rxUserdata->outfifo2) delete g_rxUserdata->outfifo2;
    
    g_rxUserdata->infifo1 = nullptr;
    g_rxUserdata->infifo2 = nullptr;
    g_rxUserdata->outfifo1 = nullptr;
    g_rxUserdata->outfifo2 = nullptr;
}

//-------------------------------------------------------------------------
// MakeTxRxUiHooks()
// Wires TxRxThread's callbacks into the UI/app. TxRxThread invokes these
// from its real-time thread; CallAfter() defers the UI work to the main
// thread, and the tone getters read MainApp's atomics directly.
//-------------------------------------------------------------------------
static TxRxThreadUiHooks MakeTxRxUiHooks()
{
    TxRxThreadUiHooks hooks;
    hooks.playFileToMicInFinished = []() { g_parent->CallAfter(&MainFrame::StopPlayFileToMicIn); };
    hooks.recFileFromRadioFinished = []() { g_parent->CallAfter(&MainFrame::StopRecFileFromRadio); };
    hooks.playFileFromRadioFinished = []() { g_parent->CallAfter(&MainFrame::StopPlaybackFileFromRadio); };
    hooks.toneFreqHz = +[]() FREEDV_NONBLOCKING -> float {
        FREEDV_BEGIN_VERIFIED_SAFE
        auto value = (float)wxGetApp().m_tone_freq_hz.load(std::memory_order_acquire);
        FREEDV_END_VERIFIED_SAFE
        return value;
    };
    hooks.toneAmplitude = +[]() FREEDV_NONBLOCKING -> float {
        FREEDV_BEGIN_VERIFIED_SAFE
        auto value = (float)wxGetApp().m_tone_amplitude.load(std::memory_order_acquire);
        FREEDV_END_VERIFIED_SAFE
        return value;
    };
    hooks.toneEnabled = +[]() FREEDV_NONBLOCKING -> bool {
        FREEDV_BEGIN_VERIFIED_SAFE
        auto value = wxGetApp().m_tone.load(std::memory_order_acquire);
        FREEDV_END_VERIFIED_SAFE
        return value;
    };

    // The saved leveler state only applies to the TX input device it was
    // saved with (see FilterConfiguration::levelerMicDeviceName). No device
    // name saved means state from before this was recorded, which is kept.
    auto& filterConfig = wxGetApp().appConfiguration.filterConfiguration;
    wxString micDeviceName = wxGetApp().appConfiguration.audioConfiguration.soundCard2In.deviceName.get();
    wxString savedMicDeviceName = filterConfig.levelerMicDeviceName.get();
    if (savedMicDeviceName.IsEmpty() || savedMicDeviceName == micDeviceName)
    {
        hooks.levelerGainDb = filterConfig.levelerGainDb.getWithoutProcessing();
        hooks.levelerIntegralErrorDb = filterConfig.levelerIntegralErrorDb.getWithoutProcessing();
    }
    else
    {
        log_info("TX input device changed from %s, leveler starting from 0dB", (const char*)savedMicDeviceName.ToUTF8());
    }
    hooks.levelerTargetLufs = filterConfig.levelerTargetLufs.getWithoutProcessing();
    hooks.saveLevelerState = [micDeviceName](float gainDb, float integralErrorDb) {
        auto& filterConfig = wxGetApp().appConfiguration.filterConfiguration;
        filterConfig.levelerGainDb.setWithoutProcessing(gainDb);
        filterConfig.levelerIntegralErrorDb.setWithoutProcessing(integralErrorDb);
        filterConfig.levelerMicDeviceName.setWithoutProcessing(micDeviceName);
    };
    return hooks;
}

//-------------------------------------------------------------------------
// startRxStream()
//-------------------------------------------------------------------------
void MainFrame::startRxStream()
{
    log_debug("startRxStream .....");
    if(!m_RxRunning.load(std::memory_order_acquire)) {
        m_RxRunning.store(true, std::memory_order_release);
        
        auto engine = AudioEngineFactory::GetAudioEngine();
        engine->setOnEngineError([](IAudioEngine& dev, std::string const& error, void* state) { 
            MainFrame* castedThis = (MainFrame*)state;
            castedThis->onAudioEngineError_(dev, error, state); 
        }, this);
        engine->start();

        IAudioDevice::AudioErrorCallbackFn errorCallback = &MainFrame::OnAudioDeviceError_;
        
        // Init call back data structure ----------------------------------------------

        g_rxUserdata = new paCallBackData;
                
        // create FIFOs used to interface between IAudioEngine and txRx
        // processing loop, which iterates about once every 10-40ms
        // (depending on platform/audio library). Sample rate conversion, 
        // stats for spectral plots, and transmit processng are all performed 
        // in the tx/rxProcessing loop.
        //
        // Note that soundCard[12]InFifoSizeSamples are significantly larger than
        // the other FIFO sizes. This is to better handle PulseAudio/pipewire
        // behavior on some devices, where the system sends multiple *seconds*
        // of audio samples at once followed by long periods with no samples at
        // all. Without a very large FIFO size (or a way to dynamically change
        // FIFO sizes, which isn't recommended for real-time operation), we will
        // definitely lose audio.
        constexpr int MAX_INCOMING_AUDIO_SEC = 75;
        int m_fifoSize_ms = wxGetApp().appConfiguration.fifoSizeMs;
        int soundCard1InFifoSizeSamples = MAX_INCOMING_AUDIO_SEC * wxGetApp().appConfiguration.audioConfiguration.soundCard1In.sampleRate;

        // Guards against FIFO sizes accidentally being too small to fit an entier TX block.
        // Theoretically allows up to three TX packets to be queued at a time at minimum
        // (depending on mode).
        int soundCard1OutFifoSizeSamples = std::max(
            3 * (freedvInterface.getTxNNomModemSamples() * wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.sampleRate) / freedvInterface.getTxModemSampleRate(),
            m_fifoSize_ms*wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.sampleRate / 1000);

        if (g_nSoundCards.load(std::memory_order_acquire) == 2)
        {
            int soundCard2InFifoSizeSamples = MAX_INCOMING_AUDIO_SEC * wxGetApp().appConfiguration.audioConfiguration.soundCard2In.sampleRate;

            // Guards against FIFO sizes accidentally being too small to fit an entier TX block.
            // Theoretically allows up to three RX packets to be queued at a time at minimum
            // (depending on mode).
            int soundCard2OutFifoSizeSamples = std::max(
                3 * (freedvInterface.getRxNumSpeechSamples() * wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.sampleRate) / freedvInterface.getRxSpeechSampleRate(),
                m_fifoSize_ms*wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.sampleRate / 1000);
            g_rxUserdata->outfifo1 = new GenericFIFO<short>(soundCard1OutFifoSizeSamples);
            g_rxUserdata->infifo2 = new GenericFIFO<short>(soundCard2InFifoSizeSamples);
            g_rxUserdata->infifo1 = new GenericFIFO<short>(soundCard1InFifoSizeSamples);
            g_rxUserdata->outfifo2 = new GenericFIFO<short>(soundCard2OutFifoSizeSamples);
        
            log_debug("fifoSize_ms:  %d infifo2: %d/outfilo2: %d",
                wxGetApp().appConfiguration.fifoSizeMs.get(), soundCard2InFifoSizeSamples, soundCard2OutFifoSizeSamples);

            g_rxUserdata->tmpReadRxBuffer_ = std::make_unique<short[]>(std::max(soundCard1InFifoSizeSamples, soundCard2InFifoSizeSamples));
            g_rxUserdata->tmpReadTxBuffer_ = std::make_unique<short[]>(std::max(soundCard1InFifoSizeSamples, soundCard2InFifoSizeSamples));
            g_rxUserdata->tmpWriteRxBuffer_ = std::make_unique<short[]>(std::max(soundCard1OutFifoSizeSamples, soundCard2OutFifoSizeSamples));
            g_rxUserdata->tmpWriteTxBuffer_ = std::make_unique<short[]>(std::max(soundCard1OutFifoSizeSamples, soundCard2OutFifoSizeSamples));
        }
        else
        {
            g_rxUserdata->infifo1 = new GenericFIFO<short>(soundCard1InFifoSizeSamples);
            g_rxUserdata->outfifo1 = new GenericFIFO<short>(soundCard1OutFifoSizeSamples);
            g_rxUserdata->infifo2 = nullptr;
            g_rxUserdata->outfifo2 = nullptr;

            g_rxUserdata->tmpReadRxBuffer_ = std::make_unique<short[]>(soundCard1InFifoSizeSamples);
            g_rxUserdata->tmpReadTxBuffer_ = std::make_unique<short[]>(soundCard1InFifoSizeSamples);
            g_rxUserdata->tmpWriteRxBuffer_ = std::make_unique<short[]>(soundCard1OutFifoSizeSamples);
            g_rxUserdata->tmpWriteTxBuffer_ = std::make_unique<short[]>(soundCard1OutFifoSizeSamples);
        }

        log_debug("fifoSize_ms: %d infifo1: %d/outfilo1 %d",
                wxGetApp().appConfiguration.fifoSizeMs.get(), soundCard1InFifoSizeSamples, soundCard1OutFifoSizeSamples);

        if (g_nSoundCards.load(std::memory_order_acquire) == 0) 
        {
            executeOnUiThreadAndWait_([&]() {
                wxMessageBox(_("No Sound Cards configured, use Tools->Settings to configure"), _("Error"), wxOK);
            });
            
            m_RxRunning.store(false, std::memory_order_release);
            
            engine->stop();
            engine->setOnEngineError(nullptr, nullptr);
            delete g_rxUserdata;
            return;
        }
        else if (g_nSoundCards.load(std::memory_order_acquire) == 1)
        {
            // RX-only setup.
            // Note: we assume 2 channels, but IAudioEngine will automatically downgrade to 1 channel if needed.
            rxInSoundDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName, IAudioEngine::AUDIO_ENGINE_IN, wxGetApp().appConfiguration.audioConfiguration.soundCard1In.sampleRate, 2);
            rxOutSoundDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName, IAudioEngine::AUDIO_ENGINE_OUT, wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.sampleRate, 2);
            
            bool failed = false;
            if (!rxInSoundDevice)
            {
                executeOnUiThreadAndWait_([&]() {
                    wxMessageBox(wxString::Format(_("Could not find RX input sound device '%s'. Please check settings and try again."), wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName.get()), _("Error"), wxOK);
                });
                failed = true;
            }
            else
            {
                rxInSoundDevice->setDescription("Radio to FreeDV");
                rxInSoundDevice->setOnAudioDeviceChanged([](IAudioDevice&, std::string newDeviceName, void* state) {
                    MainFrame* castedThis = (MainFrame*)state;
                    castedThis->CallAfter(&MainFrame::handleAudioDeviceChange_<1, false>, std::move(newDeviceName));
                }, this);
            }
            
            if (!rxOutSoundDevice && !failed)
            {
                executeOnUiThreadAndWait_([]() {
                    wxMessageBox(wxString::Format(_("Could not find RX output sound device '%s'. Please check settings and try again."), wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName.get()), _("Error"), wxOK);
                });
                failed = true;
            }
            else if (!failed)
            {
                rxOutSoundDevice->setDescription("FreeDV to Speaker");
                rxOutSoundDevice->setOnAudioDeviceChanged([](IAudioDevice&, std::string newDeviceName, void* state) {
                    MainFrame* castedThis = (MainFrame*)state;
                    castedThis->CallAfter(&MainFrame::handleAudioDeviceChange_<1, true>, std::move(newDeviceName));
                }, this);
            }
 
            if (failed)
            {
                if (rxInSoundDevice)
                {
                    rxInSoundDevice.reset();
                }
                
                if (rxOutSoundDevice)
                {
                    rxOutSoundDevice.reset();
                }
                
                m_RxRunning.store(false, std::memory_order_release);
            
                engine->stop();
                engine->setOnEngineError(nullptr, nullptr);
                delete g_rxUserdata;
                return;
            }
            else
            {
                // Re-save sample rates in case they were somehow invalid before
                // device creation.
                wxGetApp().appConfiguration.audioConfiguration.soundCard1In.sampleRate = rxInSoundDevice->getSampleRate();
                wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.sampleRate = rxOutSoundDevice->getSampleRate();
            }
        }
        else
        {
            // RX + TX setup
            // Same note as above re: number of channels.
            // Note: TX devices are started here as RX device sample rates could change as a result (e.g. Bluetooth on macOS).
            bool failed = false;
            
            txInSoundDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard2In.deviceName, IAudioEngine::AUDIO_ENGINE_IN, wxGetApp().appConfiguration.audioConfiguration.soundCard2In.sampleRate, 2);
            
            if (!txInSoundDevice)
            {
                executeOnUiThreadAndWait_([]() {
                    wxMessageBox(wxString::Format(_("Could not find TX input sound device '%s'. Please check settings and try again."), wxGetApp().appConfiguration.audioConfiguration.soundCard2In.deviceName.get()), _("Error"), wxOK);
                });
                failed = true;
            }
            else
            {
                txInSoundDevice->setDescription("Mic to FreeDV");
                txInSoundDevice->setOnAudioDeviceChanged([](IAudioDevice&, std::string newDeviceName, void* state) {
                    MainFrame* castedThis = (MainFrame*)state;
                    castedThis->CallAfter(&MainFrame::handleAudioDeviceChange_<2, false>, std::move(newDeviceName));
                }, this);
                txInSoundDevice->setOnAudioData(&OnTxInAudioData_, g_rxUserdata);
        
                txInSoundDevice->setOnAudioOverflow([](IAudioDevice&, void*)
                {
                    g_AEstatus2[1].fetch_add(1, std::memory_order_relaxed);
                }, nullptr);
        
                txInSoundDevice->setOnAudioUnderflow([](IAudioDevice&, void*)
                {
                    g_AEstatus2[0].fetch_add(1, std::memory_order_relaxed);
                }, nullptr);
                
                txInSoundDevice->setOnAudioError(errorCallback, this);                
                txInSoundDevice->start();
            }

            txOutSoundDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName, IAudioEngine::AUDIO_ENGINE_OUT, wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.sampleRate, 2);
            
            if (!txOutSoundDevice && !failed)
            {
                executeOnUiThreadAndWait_([]() {
                    wxMessageBox(wxString::Format(_("Could not find TX output sound device '%s'. Please check settings and try again."), wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName.get()), _("Error"), wxOK);
                });
                failed = true;
            }
            else if (!failed)
            {
                txOutSoundDevice->setDescription("FreeDV to Radio");
                txOutSoundDevice->setOnAudioDeviceChanged([](IAudioDevice&, std::string newDeviceName, void* state) {
                    MainFrame* castedThis = (MainFrame*)state;
                    castedThis->CallAfter(&MainFrame::handleAudioDeviceChange_<1, true>, std::move(newDeviceName));
                }, this);
                txOutSoundDevice->setOnAudioData(&OnTxOutAudioData_, g_rxUserdata);
        
                txOutSoundDevice->setOnAudioOverflow([](IAudioDevice&, void*)
                {
                    g_AEstatus1[3].fetch_add(1, std::memory_order_relaxed);
                }, nullptr);
        
                txOutSoundDevice->setOnAudioUnderflow([](IAudioDevice&, void*)
                {
                    g_AEstatus1[2].fetch_add(1, std::memory_order_relaxed);
                }, nullptr);
            
                txOutSoundDevice->setOnAudioError(errorCallback, this);
                txOutSoundDevice->start();
            }
            
            rxInSoundDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName, IAudioEngine::AUDIO_ENGINE_IN, wxGetApp().appConfiguration.audioConfiguration.soundCard1In.sampleRate, 2);

            rxOutSoundDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.deviceName, IAudioEngine::AUDIO_ENGINE_OUT, wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.sampleRate, 2);
            
            if (!rxInSoundDevice && !failed)
            {
                executeOnUiThreadAndWait_([]() {
                    wxMessageBox(wxString::Format(_("Could not find RX input sound device '%s'. Please check settings and try again."), wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName.get()), _("Error"), wxOK);
                });
                failed = true;
            }
            else if (!failed)
            {
                rxInSoundDevice->setDescription("Radio to FreeDV");
                rxInSoundDevice->setOnAudioDeviceChanged([](IAudioDevice&, std::string newDeviceName, void* state) {
                    MainFrame* castedThis = (MainFrame*)state;
                    castedThis->CallAfter(&MainFrame::handleAudioDeviceChange_<1, false>, std::move(newDeviceName));
                }, this);
            }
 
            if (!rxOutSoundDevice && !failed)
            {
                executeOnUiThreadAndWait_([]() {
                    wxMessageBox(wxString::Format(_("Could not find RX output sound device '%s'. Please check settings and try again."), wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.deviceName.get()), _("Error"), wxOK);
                });
                failed = true;
            }
            else if (!failed)
            {
                rxOutSoundDevice->setDescription("FreeDV to Speaker");
                rxOutSoundDevice->setOnAudioDeviceChanged([](IAudioDevice&, std::string newDeviceName, void* state) {
                    MainFrame* castedThis = (MainFrame*)state;
                    castedThis->CallAfter(&MainFrame::handleAudioDeviceChange_<2, true>, std::move(newDeviceName));
                }, this);
            }
 
            if (failed)
            {
                if (rxInSoundDevice)
                {
                    rxInSoundDevice.reset();
                }
                
                if (rxOutSoundDevice)
                {
                    rxOutSoundDevice.reset();
                }
                
                if (txInSoundDevice)
                {
                    txInSoundDevice->stop();
                    txInSoundDevice.reset();
                }
                
                if (txOutSoundDevice)
                {
                    txOutSoundDevice->stop();
                    txOutSoundDevice.reset();
                }
                
                m_RxRunning.store(false, std::memory_order_release);
            
                engine->stop();
                engine->setOnEngineError(nullptr, nullptr);
                delete g_rxUserdata;
                return;
            }
            else
            {
                // Re-save sample rates in case they were somehow invalid before
                // device creation.
                wxGetApp().appConfiguration.audioConfiguration.soundCard1In.sampleRate = rxInSoundDevice->getSampleRate();
                wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.sampleRate = rxOutSoundDevice->getSampleRate();

                wxGetApp().appConfiguration.audioConfiguration.soundCard2In.sampleRate = txInSoundDevice->getSampleRate();
                wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.sampleRate = txOutSoundDevice->getSampleRate();
            }
        }

        // reset debug stats for FIFOs

        g_infifo1_full.store(0, std::memory_order_relaxed);
        g_outfifo1_empty.store(0, std::memory_order_relaxed);
        g_outfifo1_emptyWhileTransmitting.store(0, std::memory_order_relaxed);
        g_infifo2_full.store(0, std::memory_order_relaxed);
        g_outfifo2_empty.store(0, std::memory_order_relaxed);
        for (int i=0; i<4; i++) {
            g_AEstatus1[i].store(0, std::memory_order_relaxed);
            g_AEstatus2[i].store(0, std::memory_order_relaxed);
        }

        // These FIFOs interface between the 20ms tx/rxProcessing()
        // loop and the demodulator, which requires a variable number
        // of input samples to adjust for timing clock differences
        // between remote tx and rx.  These FIFOs also help with the
        // different processing block size of different FreeDV modes.

        // TODO: might be able to tune these on a per waveform basis, or refactor
        // to a neater design with less layers of FIFOs

        int modem_samplerate, rxInFifoSizeSamples, rxOutFifoSizeSamples;
        modem_samplerate = freedvInterface.getRxModemSampleRate();
        rxInFifoSizeSamples = freedvInterface.getRxNumModemSamples();
        rxOutFifoSizeSamples = freedvInterface.getRxNumSpeechSamples();

        // add an extra 40ms to give a bit of headroom for processing loop adding samples
        // which operates on 20ms buffers

        rxInFifoSizeSamples += 0.04*modem_samplerate;
        rxOutFifoSizeSamples += 0.04*modem_samplerate;

        log_debug("rxInFifoSizeSamples: %d rxOutFifoSizeSamples: %d", rxInFifoSizeSamples, rxOutFifoSizeSamples);

        // Init Equaliser Filters ------------------------------------------------------

        m_newMicInFilter = m_newSpkOutFilter = true;
        g_mutexProtectingCallbackData.Lock();

        g_rxUserdata->micInEQEnable.store(wxGetApp().appConfiguration.filterConfiguration.micInChannel.eqEnable, std::memory_order_relaxed);
        g_rxUserdata->spkOutEQEnable.store(wxGetApp().appConfiguration.filterConfiguration.spkOutChannel.eqEnable, std::memory_order_relaxed);

        if (g_nSoundCards == 1)
        {
            designEQFilters(
                g_rxUserdata, 
                wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.sampleRate, 
                0);
        }
        else
        {
            designEQFilters(
                g_rxUserdata, 
                wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.sampleRate, 
                wxGetApp().appConfiguration.audioConfiguration.soundCard2In.sampleRate);
        }

        m_newMicInFilter = m_newSpkOutFilter = false;
        g_mutexProtectingCallbackData.Unlock();

        // optional tone in left channel to reliably trigger vox

        g_rxUserdata->leftChannelVoxTone = wxGetApp().appConfiguration.rigControlConfiguration.leftChannelVoxTone;
        g_rxUserdata->voxTonePhase = 0;

        // Set sound card callbacks
        rxInSoundDevice->setOnAudioData(&OnRxInAudioData_, g_rxUserdata);
        
        rxInSoundDevice->setOnAudioOverflow([](IAudioDevice&, void*)
        {
            g_AEstatus1[1].fetch_add(1, std::memory_order_relaxed);
        }, nullptr);
        
        rxInSoundDevice->setOnAudioUnderflow([](IAudioDevice&, void*)
        {
            g_AEstatus1[0].fetch_add(1, std::memory_order_relaxed);
        }, nullptr);
        
        rxInSoundDevice->setOnAudioError(errorCallback, this);
        rxOutSoundDevice->setOnAudioError(errorCallback, this);
        
        if (txInSoundDevice && txOutSoundDevice)
        {
            rxOutSoundDevice->setOnAudioData(&OnRxOutAudioData_, g_rxUserdata);
            
            rxOutSoundDevice->setOnAudioOverflow([](IAudioDevice&, void*)
            {
                g_AEstatus2[3].fetch_add(1, std::memory_order_relaxed);
            }, nullptr);
        
            rxOutSoundDevice->setOnAudioUnderflow([](IAudioDevice&, void*)
            {
                g_AEstatus2[2].fetch_add(1, std::memory_order_relaxed);
            }, nullptr);
        }
        else
        {
            rxOutSoundDevice->setOnAudioData([](IAudioDevice& dev, void* data, size_t size, void* state) FREEDV_NONBLOCKING {
                paCallBackData* cbData = static_cast<paCallBackData*>(state);
                short* audioData = static_cast<short*>(data);
                short* tmpOutput = cbData->tmpWriteRxBuffer_.get();

                auto toRead = std::min((size_t)cbData->outfifo1->numUsed(), size);
                if (toRead < size)
                {
                    g_outfifo1_empty.fetch_add(1, std::memory_order_relaxed);
                }

                if (toRead > 0 && cbData->outfifo1->read(tmpOutput, toRead) != 0)
                {
                    // A concurrent reset() (e.g. on a TX/RX transition) can make a
                    // read that numUsed() just reported as available fail. Treat
                    // that as silence rather than replaying whatever was left over
                    // in tmpOutput from the previous callback.
                    toRead = 0;
                }
                TrackRxSpeaker(tmpOutput, toRead);
                auto numChannels = dev.getNumChannels();
                for (size_t count = 0; count < size; count++)
                {
                    for (int j = 0; j < numChannels; j++)
                    {
                        *audioData++ = (count < toRead) ? tmpOutput[count] : 0;
                    }
                }
            }, g_rxUserdata);
            
            rxOutSoundDevice->setOnAudioOverflow([](IAudioDevice&, void*)
            {
                g_AEstatus1[3].fetch_add(1, std::memory_order_relaxed);
            }, nullptr);
        
            rxOutSoundDevice->setOnAudioUnderflow([](IAudioDevice&, void*)
            {
                g_AEstatus1[2].fetch_add(1, std::memory_order_relaxed);
            }, nullptr);
        }
        
        // Create link to allow monitoring TX/VK audio
        wxGetApp().linkStep = std::make_shared<LinkStep>(rxOutSoundDevice->getSampleRate());
        
        // Nothing's left over from an earlier start that got no further
        // than this (below, when a device couldn't be opened): its
        // processing threads were never started, and mustn't be mistaken
        // for this start's, e.g. on changing to receiving only.
        m_txThread = nullptr;
        m_rxThread = nullptr;

        // start tx/rx processing thread
        if (txInSoundDevice && txOutSoundDevice)
        {
            m_txThread = std::make_shared<TxRxThread>(true, txInSoundDevice->getSampleRate(), txOutSoundDevice->getSampleRate(), wxGetApp().linkStep, txInSoundDevice, MakeTxRxUiHooks());
            
            if (!txInSoundDevice->isRunning())
            {
                rxInSoundDevice.reset();
                rxOutSoundDevice.reset();
                txInSoundDevice.reset();
                txOutSoundDevice.reset();
                m_RxRunning.store(false, std::memory_order_release);
                return;
            }

            if (!txOutSoundDevice->isRunning())
            {
                txInSoundDevice->stop();

                rxInSoundDevice.reset();
                rxOutSoundDevice.reset();
                txInSoundDevice.reset();
                txOutSoundDevice.reset();
                m_RxRunning.store(false, std::memory_order_release);
                return;
            }
        }

        m_rxThread = std::make_shared<TxRxThread>(false, rxInSoundDevice->getSampleRate(), rxOutSoundDevice->getSampleRate(), wxGetApp().linkStep, rxInSoundDevice, MakeTxRxUiHooks());

        rxInSoundDevice->start();
        if (!rxInSoundDevice->isRunning())
        {
            if (txInSoundDevice) txInSoundDevice->stop();
            if (txOutSoundDevice) txOutSoundDevice->stop();
            
            rxInSoundDevice.reset();
            rxOutSoundDevice.reset();
            txInSoundDevice.reset();
            txOutSoundDevice.reset();
            m_RxRunning.store(false, std::memory_order_release);
            return;
        }

        rxOutSoundDevice->start();
        if (!rxOutSoundDevice->isRunning())
        {
            if (txInSoundDevice) txInSoundDevice->stop();
            if (txOutSoundDevice) txOutSoundDevice->stop();
            rxInSoundDevice->stop();

            rxInSoundDevice.reset();
            rxOutSoundDevice.reset();
            txInSoundDevice.reset();
            txOutSoundDevice.reset();
            m_RxRunning.store(false, std::memory_order_release);
            return;
        }

        // Both processing threads are only started now, once every device
        // is open: a thread that was started but never signalled to start
        // (what the failures above would leave behind) can't be stopped,
        // and FreeDV then hangs when it exits.
        if (m_txThread != nullptr)
        {
            m_txThread->start();
        }

        m_rxThread->start();

        // Logic to ensure that both TX/RX threads start work at the 
        // same time. This makes sure there are no dropouts at the beginning
        // of full duplex TX.
        m_rxThread->waitForReady();
        if (m_txThread != nullptr)
        {
            m_txThread->waitForReady();
        }
        m_rxThread->signalToStart();
        if (m_txThread != nullptr)
        {
            m_txThread->signalToStart();
        }
    
        log_debug("starting tx/rx processing thread");

        // Work around an issue where the buttons stay disabled even if there
        // is an error opening one or more audio device(s).
        bool txDevicesRunning = 
            (!txInSoundDevice || txInSoundDevice->isRunning()) &&
            (!txOutSoundDevice || txOutSoundDevice->isRunning());
        bool rxDevicesRunning = 
            (rxInSoundDevice && rxInSoundDevice->isRunning()) &&
            (rxOutSoundDevice && rxOutSoundDevice->isRunning());
        m_RxRunning.store(txDevicesRunning && rxDevicesRunning, std::memory_order_release);
    }

    if (m_RxRunning.load(std::memory_order_acquire))
    {
        StartLowLatencyActivity();
    }
}

bool MainFrame::validateSoundCardSetup(bool silent)
{
    bool canRun = true;

    // Translate device names to IDs
    auto engine = AudioEngineFactory::GetAudioEngine();
    engine->setOnEngineError([this, silent](IAudioEngine&, std::string error, void*) {
        if (silent) return;
        CallAfter([this, error = std::move(error)]() {
            wxMessageBox(wxString::Format(
                _("Error encountered while initializing the audio engine: %s."),
                error), _("Error"), wxOK, this);
        });
    }, nullptr);
    engine->start();
    
    auto defaultInputDevice = engine->getDefaultAudioDevice(IAudioEngine::AUDIO_ENGINE_IN);
    auto defaultOutputDevice = engine->getDefaultAudioDevice(IAudioEngine::AUDIO_ENGINE_OUT);
    
    bool hasSoundCard1InDevice = wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName != "none";
    bool hasSoundCard1OutDevice = wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName != "none";
    bool hasSoundCard2InDevice = wxGetApp().appConfiguration.audioConfiguration.soundCard2In.deviceName != "none";
    bool hasSoundCard2OutDevice = wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.deviceName != "none";
    
    g_nSoundCards.store(0, std::memory_order_release);
    if (hasSoundCard1InDevice && hasSoundCard1OutDevice) {
        g_nSoundCards.store(1, std::memory_order_release);
        if (hasSoundCard2InDevice && hasSoundCard2OutDevice)
            g_nSoundCards.store(2, std::memory_order_release);
    }
    
    // For the purposes of validation, number of channels isn't necessary.
    auto soundCard1InDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName, IAudioEngine::AUDIO_ENGINE_IN, wxGetApp().appConfiguration.audioConfiguration.soundCard1In.sampleRate, 1);
    auto soundCard1OutDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName, IAudioEngine::AUDIO_ENGINE_OUT, wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.sampleRate, 1);
    auto soundCard2InDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard2In.deviceName, IAudioEngine::AUDIO_ENGINE_IN, wxGetApp().appConfiguration.audioConfiguration.soundCard2In.sampleRate, 1);
    auto soundCard2OutDevice = engine->getAudioDevice(wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.deviceName, IAudioEngine::AUDIO_ENGINE_OUT, wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.sampleRate, 1);

    wxString failedDeviceName;
    if (wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName != "none" && !soundCard1InDevice)
    {
        failedDeviceName = wxGetApp().appConfiguration.audioConfiguration.soundCard1In.deviceName.get();
        canRun = false;
    }
    else if (canRun && wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName != "none" && !soundCard1OutDevice)
    {
        failedDeviceName = wxGetApp().appConfiguration.audioConfiguration.soundCard1Out.deviceName.get();
        canRun = false;
    }
    else if (canRun && wxGetApp().appConfiguration.audioConfiguration.soundCard2In.deviceName != "none" && !soundCard2InDevice)
    {
        failedDeviceName = wxGetApp().appConfiguration.audioConfiguration.soundCard2In.deviceName.get();
        canRun = false;
    }
    else if (canRun && wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.deviceName != "none" && !soundCard2OutDevice)
    {
        failedDeviceName = wxGetApp().appConfiguration.audioConfiguration.soundCard2Out.deviceName.get();
        canRun = false;
    }
    
    if (canRun && g_nSoundCards.load(std::memory_order_acquire) == 0)
    {
        if (!silent)
        {
            // No audio devices configured — open Options so the user can set them up.
            CallAfter([&]() {
                wxCommandEvent dummy;
                OnToolsOptions(dummy);
            });
        }
        canRun = false;
    }
    else if (!canRun)
    {
        if (!silent)
        {
            wxMessageBox(wxString::Format(
                _("Your %s device cannot be found and may have been removed from your system. Please reattach this device, close this message box and retry. If this fails, go to Tools->Settings to check your settings."),
                failedDeviceName), _("Sound Device Not Found"), wxOK, this);
        }
    }
    else
    {
        // Below 8 kHz, FreeDV can't run at all. Mic and speaker devices
        // below 16 kHz still work (audio is resampled), but they can't carry
        // the upper half of RADE's 8 kHz audio bandwidth, so warn instead.
        const int MIN_SAMPLE_RATE = 8000;
        const int MIN_SAMPLE_RATE_ANALOG_RECOMMENDED = 16000;
        auto& audioConfig = wxGetApp().appConfiguration.audioConfiguration;
        bool oneSoundCard = g_nSoundCards.load(std::memory_order_acquire) == 1;

        struct DeviceToCheck
        {
            wxString deviceName;
            int sampleRate;
            bool isAnalog;
        };
        DeviceToCheck devicesToCheck[] = {
            { audioConfig.soundCard1In.deviceName, audioConfig.soundCard1In.sampleRate, false },
            { audioConfig.soundCard1Out.deviceName, audioConfig.soundCard1Out.sampleRate, oneSoundCard },
            { audioConfig.soundCard2In.deviceName, audioConfig.soundCard2In.sampleRate, true },
            { audioConfig.soundCard2Out.deviceName, audioConfig.soundCard2Out.sampleRate, true },
        };

        std::vector<wxString> lowRateDeviceList;
        wxString lowRateAnalogDevices;
        for (auto& device : devicesToCheck)
        {
            const wxString& deviceName = device.deviceName;
            if (deviceName == "none")
            {
                continue;
            }

            if (device.sampleRate < MIN_SAMPLE_RATE)
            {
                if (!silent)
                {
                    wxMessageBox(wxString::Format(
                        _("Your %s device is set to use a sample rate of %d, which is less than the minimum of %d. Please go to Tools->Settings to check your settings."),
                        deviceName, device.sampleRate, MIN_SAMPLE_RATE), _("Sample Rate Too Low"), wxOK, this);
                }
                canRun = false;
                break;
            }
            else if (device.isAnalog && device.sampleRate < MIN_SAMPLE_RATE_ANALOG_RECOMMENDED)
            {
                log_warn("%s is using a sample rate of %d; audio above %d Hz will be lost", (const char*)deviceName.ToUTF8(), device.sampleRate, device.sampleRate / 2);
                wxString lowRateDeviceString = wxString::Format("%s (%d Hz)", deviceName, device.sampleRate);
                bool found = false;
                for (auto& str : lowRateDeviceList)
                {
                    if (str == lowRateDeviceString)
                    {
                        found = true;
                        break;
                    }
                }
                if (!found) lowRateDeviceList.push_back(lowRateDeviceString);
            }
        }

        // Only warn once per session so that each Start doesn't bring this up again.
        for (auto& str : lowRateDeviceList)
        {
            lowRateAnalogDevices += wxString::Format("\n%s", str);
        }

        static bool lowRateWarningShown = false;
        if (canRun && !silent && !lowRateAnalogDevices.IsEmpty() && !lowRateWarningShown)
        {
            lowRateWarningShown = true;
            wxMessageBox(wxString::Format(
                _("The following microphone/speaker devices are set to a sample rate below the recommended minimum of %d Hz:\n%s\n\nFreeDV will still work, but speech will sound muffled to you or to other stations, depending on which device it is. If your device supports a sample rate higher than 16 kHz, consider enabling it."),
                MIN_SAMPLE_RATE_ANALOG_RECOMMENDED, lowRateAnalogDevices), _("Low Sample Rate"), wxOK | wxICON_WARNING, this);
        }
    }
    
    engine->stop();
    engine->setOnEngineError(nullptr, nullptr);
    
    return canRun;
}

void MainFrame::updatePublicReportingButton_()
{
    auto& config = wxGetApp().appConfiguration.reportingConfiguration;
    const bool configured = config.reportingEnabled.get() &&
        (config.freedvReporterEnabled.get() || config.pskReporterEnabled.get() || hamDvReportingEnabled_);
    const bool enabled = configured && !publicReportingPaused_;
    const auto label = enabled ? _("Reporting ON") : _("Reporting OFF");
    if (m_publicReporting->GetLabel() != label)
    {
        m_publicReporting->SetLabel(label);
        m_publicReporting->SetBackgroundColour(enabled ? HorizonPalette::PttAmber : wxNullColour);
        m_publicReporting->SetForegroundColour(enabled ? wxColour("#231A09") : wxNullColour);
        m_publicReporting->Refresh();
    }
    const bool canToggle = configured && !modemTransition_;
    if (m_publicReporting->IsEnabled() != canToggle)
        m_publicReporting->Enable(canToggle);
}

void MainFrame::refreshPublicReporting_(bool modemReady)
{
    auto& app = wxGetApp();
    auto& config = app.appConfiguration.reportingConfiguration;
    auto& reporters = app.m_reporters;
    const bool enabled = modemReady && !publicReportingPaused_ && config.reportingEnabled &&
        !freedvInterface.neuralMode() && !config.reportingCallsign->empty() &&
        !config.reportingGridSquare->empty();
    const auto psk = std::find_if(reporters.begin(), reporters.end(), [](const auto& reporter) {
        return dynamic_cast<PskReporter*>(reporter.get()) != nullptr;
    });
    if (enabled && config.pskReporterEnabled && psk == reporters.end())
    {
        reporters.push_back(std::make_shared<PskReporter>(
            config.reportingCallsign->ToStdString(), config.reportingGridSquare->ToStdString(),
            std::string("FreeDV ") + GetFreeDVVersion()));
    }
    else if (psk != reporters.end() && (!enabled || !config.pskReporterEnabled))
    {
        static_cast<PskReporter*>(psk->get())->discardPending();
        reporters.erase(psk);
    }

    if (auto reporter = app.m_sharedReporterObject)
    {
        const auto current = std::find(reporters.begin(), reporters.end(), reporter);
        if (enabled && config.freedvReporterEnabled)
        {
            if (current == reporters.end()) reporters.push_back(reporter);
            if (!g_analog.load(std::memory_order_acquire))
                reporter->publishDigitalStation(config.reportingFrequency, freedvInterface.getCurrentTxModeStr(),
                    g_tx.load(std::memory_order_acquire));
            else reporter->hideFromView();
        }
        else
        {
            if (current != reporters.end()) reporters.erase(current);
            reporter->hideFromView();
        }
    }
    if (m_reporterDialog) m_reporterDialog->refreshQSYButtonState();
}

void MainFrame::initializeFreeDVReporter_()
{
    bool receiveOnly = isReceiveOnly();
    
    auto oldReporterObject = wxGetApp().m_sharedReporterObject;
    wxGetApp().m_sharedReporterObject =
        std::make_shared<FreeDVReporter>(
            wxGetApp().appConfiguration.reportingConfiguration.freedvReporterHostname->ToStdString(),
            wxGetApp().appConfiguration.reportingConfiguration.reportingCallsign->ToStdString(),
            wxGetApp().appConfiguration.reportingConfiguration.reportingGridSquare->ToStdString(),
            GetBaseWindowTitle().ToStdString(),
            receiveOnly,
            false,
            wxGetApp().appConfiguration.reportingConfiguration.freedvReporterUseTls);
    assert(wxGetApp().m_sharedReporterObject);
    
    // If we're running, remove any existing reporter object.
    if (oldReporterObject != nullptr)
    {
        for (auto& ptr : wxGetApp().m_reporters)
        {
            if (ptr == oldReporterObject)
            {
                oldReporterObject = nullptr;
                ptr = wxGetApp().m_sharedReporterObject;
                break;
            }
        }
    }
    
    // Make built in FreeDV Reporter client available.
    if (m_reporterDialog == nullptr)
    {
        m_reporterDialog = new FreeDVReporterDialog(m_workspaceSplitter);
    }
        
    m_reporterDialog->setReporter(wxGetApp().m_sharedReporterObject);
    SetReporterPaneVisible(true);
    m_reporterDialog->refreshLayout();
    
    // Set up QSY request handler
    wxGetApp().m_sharedReporterObject->setOnQSYRequestFn(std::bind(&MainFrame::onQsyRequest_, this, _1, _2, _3));
    
    auto txStatus = g_tx.load(std::memory_order_acquire);
    if (!freedvInterface.isRunning() || freedvInterface.neuralMode() || publicReportingPaused_ ||
        !wxGetApp().appConfiguration.reportingConfiguration.reportingEnabled ||
        !wxGetApp().appConfiguration.reportingConfiguration.freedvReporterEnabled)
    {
        wxGetApp().m_sharedReporterObject->hideFromView();
    }
    else
    {
        wxGetApp().m_sharedReporterObject->transmit(freedvInterface.getCurrentTxModeStr(), txStatus);
        wxGetApp().m_sharedReporterObject->freqChange(wxGetApp().appConfiguration.reportingConfiguration.reportingFrequency);
    }
    wxGetApp().m_sharedReporterObject->connect();
}

void MainFrame::onQsyRequest_(std::string callsign, uint64_t freqHz, std::string message)
{
    // A separate object needs to be created here since wxWidgets doesn't support more
    // than two arguments for CallAfter().
    QsyRequestArgs* args = new QsyRequestArgs;
    assert(args != nullptr);
    args->callsign = std::move(callsign);
    args->freqHz = freqHz;
    args->message = std::move(message);

    CallAfter(&MainFrame::onQsyRequestUIThread_, args);
}

void MainFrame::onQsyRequestUIThread_(QsyRequestArgs* args)
{
    // Copy passed-in args and delete args carrier object.
    std::string callsign = args->callsign;
    uint64_t freqHz = args->freqHz;
    std::string message = args->message;
    delete args;

    double freqFactor = 1000.0;
    // TRANSLATORS: First %s is a callsign, second %s is a frequency.
    wxString fmtMsg = _("%s has requested that you QSY to %s kHz.");
        
    if (!wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
    {
        freqFactor *= 1000.0;
        // TRANSLATORS: First %s is a callsign, second %s is a frequency.
        fmtMsg = _("%s has requested that you QSY to %s MHz.");
    }
        
    double frequencyReadable = freqHz / freqFactor;
    wxString freqString;
    if (wxGetApp().appConfiguration.reportingConfiguration.reportingFrequencyAsKhz)
    {
        freqString = wxNumberFormatter::ToString(frequencyReadable, 1);
    }
    else
    {
        freqString = wxNumberFormatter::ToString(frequencyReadable, 4);
    }
    
    wxString fullMessage = wxString::Format(fmtMsg, callsign, freqString);
    int dialogStyle = wxOK | wxICON_INFORMATION | wxCENTRE;
        
    if (wxGetApp().rigFrequencyController != nullptr && 
        (wxGetApp().appConfiguration.rigControlConfiguration.hamlibEnableFreqModeChanges || wxGetApp().appConfiguration.rigControlConfiguration.hamlibEnableFreqChangesOnly))
    {
        // TRANSLATORS: %s is the QSY request message.
        fullMessage = wxString::Format(_("%s Would you like to change to that frequency now?"), fullMessage);
        dialogStyle = wxYES_NO | wxICON_QUESTION | wxCENTRE;
    }
        
    wxMessageDialog messageDialog(this, fullMessage, _("FreeDV Reporter"), dialogStyle);

    if (dialogStyle & wxYES_NO)
    {
        messageDialog.SetYesNoLabels(_("Change Frequency"), _("Cancel"));
    }

    auto answer = ShowMessageDialog(messageDialog);
    if (answer == wxID_YES)
    {
        // This will implicitly cause Hamlib to change the frequency and mode.
        m_cboReportFrequency->ChangeValue(freqString);
    }
}

void MainFrame::onAudioEngineError_(IAudioEngine&, std::string const& error, void*)
{
     executeOnUiThreadAndWait_([&, error]() {
         wxMessageBox(wxString::Format(
                          _("Error encountered while initializing the audio engine: %s."), 
                          error), _("Error"), wxOK, this); 
     });
}

void MainFrame::onAudioDeviceError_(std::string error)
{
    wxMessageBox(wxString::Format(_("Error encountered while processing audio: %s"), std::move(error)), _("Error"), wxOK);
}

void MainFrame::OnAudioDeviceError_(IAudioDevice&, std::string const& error, void* state)
{
    MainFrame* castedState = (MainFrame*)state;
    log_error("%s", error.c_str());
    castedState->CallAfter(&MainFrame::onAudioDeviceError_, error);
}

void MainFrame::OnTxInAudioData_(IAudioDevice& dev, void* data, size_t size, void* state) FREEDV_NONBLOCKING
{
    paCallBackData* cbData = static_cast<paCallBackData*>(state);
    short* audioData = static_cast<short*>(data);
    short* tmpInput = cbData->tmpReadTxBuffer_.get();

    if (!endingTx.load(std::memory_order_acquire)) 
    {
        auto numChannels = dev.getNumChannels();
        for(size_t i = 0; i < size; i++, audioData += numChannels)
        {
            tmpInput[i] = audioData[0];
        }
        const bool useMicrophone = g_tx.load(std::memory_order_acquire) ||
            g_voice_keyer_tx.load(std::memory_order_acquire) ||
            g_recVoiceKeyerFile.load(std::memory_order_relaxed) ||
            g_recFileFromMic.load(std::memory_order_relaxed);
        if (useMicrophone && isModemRunning.load(std::memory_order_acquire) &&
            cbData->infifo2->write(tmpInput, size)) 
        {
            g_infifo2_full.fetch_add(1, std::memory_order_relaxed);
        }

        // Separate copy for the TX level meter (see g_levelMeterTxRawFifo).
        g_levelMeterTxRawFifo.write(tmpInput, size);
    }
}

void MainFrame::OnTxOutAudioData_(IAudioDevice& dev, void* data, size_t size, void* state) FREEDV_NONBLOCKING
{
    paCallBackData* cbData = static_cast<paCallBackData*>(state);
    short* audioData = static_cast<short*>(data);
    short* tmpOutput = cbData->tmpWriteTxBuffer_.get();

    auto toRead = std::min((size_t)cbData->outfifo1->numUsed(), size);
    auto isTuning = cbData->isTuning.load(std::memory_order_acquire);
    if (toRead < size && !isTuning)
    {
        g_outfifo1_empty.fetch_add(1, std::memory_order_relaxed);
        if (g_tx.load(std::memory_order_acquire))
        {
            g_outfifo1_emptyWhileTransmitting.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (toRead > 0 && cbData->outfifo1->read(tmpOutput, toRead) != 0)
    {
        // A concurrent reset can invalidate the read. Write silence for missing samples.
        toRead = 0;
    }

    auto numChannels = dev.getNumChannels();
    auto enableVoxTone = g_tx.load(std::memory_order_acquire) && cbData->leftChannelVoxTone.load(std::memory_order_acquire);
    auto sr = dev.getSampleRate();

    if (isTuning)
    {
        // This may be better as a pipeline step but would also add additional
        // complexity (i.e. additional decision steps to let through the sine wave
        // vs. regular TX).
        auto txLevel = g_tuneLevelScale.load(std::memory_order_acquire) * (SHRT_MAX / 2);

        // Load once before the loop and store once after to avoid per-sample atomic
        // memory barriers, which can cause the audio callback to overrun its deadline.
        auto sineWaveSampleNumber = cbData->tuneSineWaveSampleNumber.load(std::memory_order_acquire);
        const double phaseIncrement = 2.0 * M_PI * FDMDV_FCENTRE / sr;
        for (unsigned long index = 0; index < size; index++)
        {
            auto carrierSample = txLevel * sin(phaseIncrement * sineWaveSampleNumber);
            for (int i = 0; i < numChannels; i++)
            {
                *audioData++ = carrierSample;
            }
            // Conditional branch is cheaper than integer division (% sr).
            if (++sineWaveSampleNumber >= (int)sr)
                sineWaveSampleNumber = 0;
        }
        cbData->tuneSineWaveSampleNumber.store(sineWaveSampleNumber, std::memory_order_release);
    }
    else
    {
        for (size_t count = 0; count < size; count++, audioData += numChannels)
        {
            auto output = (count < toRead) ? tmpOutput[count] : 0;

            // write signal to all channels to start. This is so that
            // the compiler can optimize for the most common case.
            for (auto j = 0; j < numChannels; j++)
            {
                audioData[j] = output;
            }
                    
            // If VOX tone is enabled, go back through and add the VOX tone
            // on the left channel.
            if (enableVoxTone)
            {
                cbData->voxTonePhase += 2.0*M_PI*VOX_TONE_FREQ/sr;
                cbData->voxTonePhase -= 2.0*M_PI*floor(cbData->voxTonePhase/(2.0*M_PI));
                audioData[0] = VOX_TONE_AMP*cos(cbData->voxTonePhase);
            }
        }
    }
}

void MainFrame::OnRxInAudioData_(IAudioDevice& dev, void* data, size_t size, void* state) FREEDV_NONBLOCKING
{
    paCallBackData* cbData = static_cast<paCallBackData*>(state);
    short* audioData = static_cast<short*>(data);
    short* tmpInput = cbData->tmpReadRxBuffer_.get();

    auto numChannels = dev.getNumChannels();
    int peak = 0;
    for (size_t i = 0; i < size; i++, audioData += numChannels)
    {
        tmpInput[i] = audioData[0];
        peak = std::max(peak, std::abs(static_cast<int>(audioData[0])));
    }
    if (size > 0) rxInputFrames.store(true, std::memory_order_relaxed);
    if (peak > 32) rxInputSignal.store(true, std::memory_order_relaxed);
    if (isModemRunning.load(std::memory_order_acquire) && cbData->infifo1->write(tmpInput, size)) 
    {
        g_infifo1_full.fetch_add(1, std::memory_order_relaxed);
    }
}

void MainFrame::OnRxOutAudioData_(IAudioDevice& dev, void* data, size_t size, void* state) FREEDV_NONBLOCKING
{
    paCallBackData* cbData = static_cast<paCallBackData*>(state);
    short* audioData = static_cast<short*>(data);
    short* tmpOutput = cbData->tmpWriteRxBuffer_.get();

    auto toRead = std::min((size_t)cbData->outfifo2->numUsed(), size);
    if (toRead < size)
    {
        g_outfifo2_empty.fetch_add(1, std::memory_order_relaxed);
    }

    if (toRead > 0 && cbData->outfifo2->read(tmpOutput, toRead) != 0)
    {
        // Raced with a concurrent reset(); nothing was actually copied
        // into tmpOutput, so fall back to silence below instead of
        // replaying stale samples from the previous callback.
        toRead = 0;
    }

    TrackRxSpeaker(tmpOutput, toRead);
    auto numChannels = dev.getNumChannels();
    for (size_t count = 0; count < size; count++)
    {
        for (int j = 0; j < numChannels; j++)
        {
            *audioData++ = (count < toRead) ? tmpOutput[count] : 0;
        }
    }
}

