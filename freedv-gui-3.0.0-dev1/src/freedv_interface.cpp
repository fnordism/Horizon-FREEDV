//==========================================================================
// Name:            freedv_interface.cpp
// Purpose:         Implements a wrapper around the Codec2 FreeDV interface.
// Created:         March 31, 2021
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

#if defined(__clang__)
#if defined(__has_feature) && __has_feature(realtime_sanitizer)
#include <sanitizer/rtsan_interface.h>
#endif // defined(__has_feature) && __has_feature(realtime_sanitizer)
#endif // defined(__clang__)

#include <future>
#include <atomic>

#include "main.h"
#include "LegacyModem.h"
#include "RadioText.h"
#ifdef HORIZON_NBTV
#include "nbtv/VoiceImage.h"
#include <stdexcept>
#endif
#include "lpcnet.h"
#include "pipeline/RADEReceiveStep.h"
#include "pipeline/RADETransmitStep.h"
#include "pipeline/AudioPipeline.h"
#include "pipeline/BandwidthExpandStep.h"
#include "pipeline/EitherOrStep.h"

#include "util/logging/ulog.h"

using namespace std::placeholders;

#include <wx/string.h>
extern wxString utFreeDVMode;

extern std::atomic<bool> g_bwExpandEnabled;

FreeDVInterface::FreeDVInterface() :
    textRxFunc_(nullptr),
    modemStatsList_(nullptr),
    rade_(nullptr),
    lpcnetEncState_(nullptr),
    radeTxStep_(nullptr),
    sync_(0),
    rxFreqOffset_(0.0f),
    radeTextPtr_(nullptr),
    reliableTextFifo_(RELIABLE_TEXT_FIFO_SIZE + 1)
{
    // empty
}

FreeDVInterface::~FreeDVInterface()
{
    if (isRunning()) stop();
}

void FreeDVInterface::OnRadeTextRx_(rade_text_t, const char* txt_ptr, int, void* state) 
{
    log_info("FreeDVInterface::OnRadeTextRx_: received %s", txt_ptr);
    
    FreeDVInterface* obj = (FreeDVInterface*)state;
    assert(obj != nullptr);
    
    char tmpBuf[RELIABLE_TEXT_FIFO_SIZE];
    memset(tmpBuf, 0, RELIABLE_TEXT_FIFO_SIZE);
    strncpy(tmpBuf, txt_ptr, RELIABLE_TEXT_FIFO_SIZE - 1);
    obj->reliableTextFifo_.write(tmpBuf, RELIABLE_TEXT_FIFO_SIZE);
}

void FreeDVInterface::resetReliableText()
{
    std::unique_lock<std::mutex> lock(reliableTextMutex_);
    receivedReliableText_ = "";
    reliableTextFifo_.reset();
}

const char* FreeDVInterface::getReliableText()
{    
    std::unique_lock<std::mutex> lock(reliableTextMutex_);
    
    if (reliableTextFifo_.numUsed() > 0)
    {
        char tmpBuf[RELIABLE_TEXT_FIFO_SIZE] = { 0 };
        if (reliableTextFifo_.read(tmpBuf, RELIABLE_TEXT_FIFO_SIZE) == 0)
        {
            receivedReliableText_ = tmpBuf;
        }
    }
    
    char* ret = new char[receivedReliableText_.size() + 1];
    assert(ret != nullptr);
    
    if (receivedReliableText_.size() > 0)
    {
        strncpy(ret, receivedReliableText_.c_str(), receivedReliableText_.size());
    }
    ret[receivedReliableText_.size()] = 0;
    return ret;
}

void FreeDVInterface::start(int, bool usingReliableText, bool verbose, const char* requestedMode)
{
    mode_ = Modes[0];
    for (const auto* name : Modes)
        if (strcmp(name, requestedMode) == 0)
            mode_ = name;

    sync_.store(0, std::memory_order_release);
    snr_.store(0, std::memory_order_release);
    rxFreqOffset_.store(0, std::memory_order_release);

    modemStatsList_ = new MODEM_STATS[1];
    spectrum_stats_open(&modemStatsList_[0]);
    
#ifdef HORIZON_NBTV
    if (strcmp(requestedMode, VoiceImage::Mode) == 0)
    {
        mode_ = VoiceImage::Mode;
        voiceImageMode_ = true;
        return;
    }
#endif

    escherMode_ = std::strcmp(mode_, NeuralModem::Escher) == 0;
    if ((neuralMode_ = NeuralModem::isMode(mode_)))
        return;

    const bool radeV2 = radeV2_ = strcmp(mode_, "RADEV2") == 0;
    if (!radeV2 && strcmp(mode_, Modes[0]) != 0)
    {
        legacy_ = std::make_unique<LegacyModem>(mode_);
        return;
    }

    // Suppress const string warning.
    // TBD - modelFile may be used by RADE in the future!
    char modelFile[1];
    modelFile[0] = 0;
    const int flags = RADE_USE_C_ENCODER | RADE_USE_C_DECODER |
        (radeV2 ? RADE_MODE_V2 : 0) | (verbose ? 0 : RADE_VERBOSE_0);
    rade_ = rade_open(modelFile, flags);
    assert(rade_ != nullptr);

    if (usingReliableText && radeV2)
    {
        radeV2Text_ = rade_v2_text_create();
        rade_v2_text_set_rx_callback(radeV2Text_, &FreeDVInterface::OnRadeTextRx_, this);
    }
    else if (usingReliableText && rade_n_eoo_bits(rade_) > 0)
    {
        log_info("creating RADE text object");
        radeTextPtr_ = rade_text_create();
        assert(radeTextPtr_ != nullptr);

        rade_text_set_rx_callback(radeTextPtr_, &FreeDVInterface::OnRadeTextRx_, this);

        if (utFreeDVMode != "")
        {
            rade_text_enable_stats_output(radeTextPtr_, true);
        }
    }

    float zeros[320] = {0};
    float in_features[5*NB_TOTAL_FEATURES] = {0};
    fargan_init(&fargan_);
    fargan_cont(&fargan_, zeros, in_features);

    lpcnetEncState_ = lpcnet_encoder_create();
    assert(lpcnetEncState_ != nullptr);
}

#ifdef HORIZON_NBTV
bool FreeDVInterface::prepareVoiceImage(realtime_fp<std::atomic<int>*()> state)
{
    // Model loading can fail, so do it before starting the noexcept audio workers.
    nbtvStandardVoice_.store(false, std::memory_order_release);
    preparedImageRx_.reset(VoiceImage::receive(sync_, snr_, nbtvStandardVoice_, state));
    if (!preparedImageRx_)
        return false;
    preparedImageTx_.reset(VoiceImage::transmit());
    return preparedImageTx_ != nullptr;
}
#endif

bool FreeDVInterface::prepareNeural(const char* callsign, const char* grid, std::atomic<int>& rxState)
{
    preparedNeuralTx_ = NeuralModem::transmit(mode_, callsign, grid);
    neuralRxResetRequested_.store(false, std::memory_order_relaxed);
    preparedNeuralRx_ = NeuralModem::receive(mode_, sync_, snr_, rxFreqOffset_, rxState, neuralRxResetRequested_,
        escherRadioAllowed_, +[](void* context, const char* callsign) {
            auto* self = static_cast<FreeDVInterface*>(context);
            {
                std::lock_guard lock(self->neuralCallsignMutex_);
                self->neuralCallsign_ = callsign;
            }
            if (*callsign) OnRadeTextRx_(nullptr, callsign, 0, context);
        }, this);
    return preparedNeuralTx_ && preparedNeuralRx_;
}

std::string FreeDVInterface::neuralCallsign()
{
    std::lock_guard lock(neuralCallsignMutex_);
    return neuralCallsign_;
}

void FreeDVInterface::stop()
{
    preparedNeuralTx_.reset();
    preparedNeuralRx_.reset();
    neuralMode_ = false;
    escherMode_ = false;
    {
        std::lock_guard lock(neuralCallsignMutex_);
        neuralCallsign_.clear();
    }
    if (radeV2Text_)
    {
        rade_v2_text_destroy(radeV2Text_);
        radeV2Text_ = nullptr;
    }
    preparedImageTx_.reset();
    preparedImageRx_.reset();
    voiceImageMode_ = false;
    radeV2_ = false;
    setVoiceImagePhotoOnly(false);
    legacy_.reset();
    spectrum_stats_close(&modemStatsList_[0]);
    delete[] modemStatsList_;
    modemStatsList_ = nullptr;
    
    if (radeTextPtr_ != nullptr)
    {
        rade_text_destroy(radeTextPtr_);
        radeTextPtr_ = nullptr;
    }
    
    modemStatsList_ = nullptr;

    if (rade_ != nullptr)
    {
        rade_close(rade_);
    }
    rade_ = nullptr;

    if (lpcnetEncState_ != nullptr)
    {
        lpcnet_encoder_destroy(lpcnetEncState_);
    }
    lpcnetEncState_ = nullptr;
    radeTxStep_ = nullptr;
}

int FreeDVInterface::getTotalBits()
{
    // Special case for RADE.
    return 1;
}

int FreeDVInterface::getTotalBitErrors()
{
    // Special case for RADE.
    return 0;
}

float FreeDVInterface::getVariance() const
{
    // Special case for RADE.
    return 0.0;
}

const char* FreeDVInterface::getCurrentModeStr() const
{
    return mode_;
}

const char* FreeDVInterface::getCurrentRxModeStr() const
{
    return voiceImageMode_ && nbtvStandardVoice_.load(std::memory_order_acquire) ? "RADEV2" : getCurrentModeStr();
}

const char* FreeDVInterface::getCurrentTxModeStr() const
{
    return mode_;
}

int FreeDVInterface::getSync() const
{
    return sync_.load(std::memory_order_acquire);
}

int FreeDVInterface::getTxModemSampleRate() const FREEDV_NONBLOCKING
{
    if (neuralMode_) return escherMode_ ? NeuralModem::EscherRadioRate : NeuralModem::RadioRate;
    if (voiceImageMode_) return 48000;
    if (legacy_) return legacy_->modemRate();
    return RADE_MODEM_SAMPLE_RATE;
}

int FreeDVInterface::getTxSpeechSampleRate() const
{
    if (neuralMode_) return NeuralModem::SpeechRate;
    if (voiceImageMode_) return 48000;
    if (legacy_) return legacy_->speechRate();
    return RADE_SPEECH_SAMPLE_RATE;
}

int FreeDVInterface::getTxNumSpeechSamples() const
{
    if (neuralMode_) return NeuralModem::SpeechFrame;
    if (voiceImageMode_) return 1920;
    if (legacy_) return legacy_->txSpeechSamples();
    return rade_n_features_in_out(rade_) * LPCNET_FRAME_SIZE / NB_TOTAL_FEATURES;
}

int FreeDVInterface::getTxNNomModemSamples() const FREEDV_NONBLOCKING
{
    if (neuralMode_) return escherMode_ ? NeuralModem::EscherRadioFrame : NeuralModem::RadioFrame;
    if (voiceImageMode_) return 1920;
    if (legacy_) return legacy_->txModemSamples();
    // Verified that rade_api.c from librade has no unbounded operations
    // as of 2025-10-03.
    FREEDV_BEGIN_VERIFIED_SAFE
    return std::max(rade_n_tx_out(rade_), radeTxStep_ != nullptr ? radeTxStep_->eooLengthInSamples() : rade_n_tx_eoo_out(rade_));
    FREEDV_END_VERIFIED_SAFE
}

int FreeDVInterface::getRxModemSampleRate() const
{
    if (neuralMode_) return escherMode_ ? NeuralModem::EscherRadioRate : NeuralModem::RadioRate;
    if (voiceImageMode_) return 48000;
    if (legacy_) return legacy_->modemRate();
    return RADE_MODEM_SAMPLE_RATE;
}

int FreeDVInterface::getRxNumModemSamples() const
{
    if (neuralMode_) return escherMode_ ? NeuralModem::EscherRadioFrame : NeuralModem::RadioFrame;
    if (voiceImageMode_) return 1920;
    if (legacy_) return legacy_->rxModemSamples();
    return rade_nin_max(rade_);
}

int FreeDVInterface::getRxNumSpeechSamples() const FREEDV_NONBLOCKING
{
    if (neuralMode_) return NeuralModem::SpeechFrame;
    if (voiceImageMode_) return 1920;
    if (legacy_) return legacy_->rxSpeechSamples();
    return rade_n_features_in_out(rade_) * LPCNET_FRAME_SIZE / NB_TOTAL_FEATURES;
}

int FreeDVInterface::getRxSpeechSampleRate() const FREEDV_NONBLOCKING
{
    if (neuralMode_) return NeuralModem::SpeechRate;
    if (voiceImageMode_) return 48000;
    if (legacy_) return legacy_->speechRate();
    return RADE_SPEECH_SAMPLE_RATE;
}

void FreeDVInterface::setReliableText(const char* callsign)
{
    if (radeV2Text_)
    {
        rade_v2_text_generate_tx_string(radeV2Text_, callsign, strlen(callsign));
        return;
    }
    if (rade_ != nullptr && radeTextPtr_ != nullptr)
    {
        log_info("generating RADE text string");
        int nsyms = rade_n_eoo_bits(rade_);
        float* eooSyms = new float[nsyms];
        assert(eooSyms);

        rade_text_generate_tx_string(radeTextPtr_, callsign, strlen(callsign), eooSyms, nsyms);
        rade_tx_set_eoo_bits(rade_, eooSyms);

        delete[] eooSyms;
    }
}

float FreeDVInterface::getHamDvSignalMetric()
{
    return getSync() ? snr_.load(std::memory_order_acquire) : 0;
}

float FreeDVInterface::getSNREstimate()
{
    if (!getSync()) return 0;
    return snr_.load(std::memory_order_acquire) -
        (escherMode_ ? static_cast<float>(NeuralModem::EscherNoiseBandwidthDb) : 0.0f);
}

float FreeDVInterface::getCurrentRxModemOffset()
{
    // Read from the GUI thread, so use the copy the RX thread publishes
    // rather than reading the modem state it's updating.
    return rxFreqOffset_.load(std::memory_order_acquire);
}

IPipelineStep* FreeDVInterface::createTransmitPipeline(
    int inputSampleRate, 
    int outputSampleRate) 
{
    auto pipeline = new AudioPipeline(inputSampleRate, outputSampleRate);
    if (neuralMode_)
    {
        pipeline->appendPipelineStep(preparedNeuralTx_.release());
        return pipeline;
    }
    if (legacy_)
    {
        pipeline->appendPipelineStep(legacy_->transmitStep());
        return pipeline;
    }

#ifdef HORIZON_NBTV
    if (voiceImageMode_)
    {
        pipeline->appendPipelineStep(preparedImageTx_.release());
        return pipeline;
    }
#endif

    // Special handling for RADE. Note that ParallelStep is not being used
    // as it has known issues with Bluetooth and macOS (but only with RADE;
    // analog and legacy modes appear to function properly).
    radeTxStep_ = new RADETransmitStep(rade_, lpcnetEncState_);
    if (radeV2_)
        radeTxStep_->setAuxiliarySource(+[](void* context) {
            auto* self = static_cast<FreeDVInterface*>(context);
            if (RadioText::modem.pending() || !self->radeV2Text_)
                return RadioText::modem.transmitSymbol();
            return rade_v2_text_tx_next_symbol(self->radeV2Text_);
        }, this);
        
    pipeline->appendPipelineStep(radeTxStep_);
    return pipeline;
}

IPipelineStep* FreeDVInterface::createReceivePipeline(
    int inputSampleRate, int outputSampleRate,
    realtime_fp<std::atomic<int>*()> const& getRxStateFn,
    realtime_fp<float()> const& getFreqOffsetFn,
    realtime_fp<float*()> const& getSigPwrAvgFn)
{
    if (neuralMode_)
    {
        auto pipeline = std::make_unique<AudioPipeline>(inputSampleRate, outputSampleRate);
        pipeline->appendPipelineStep(preparedNeuralRx_.release());
        if (escherMode_)
        {
            auto bwe = new BandwidthExpandStep();
            auto bypass = new AudioPipeline(bwe->getInputSampleRate(), bwe->getOutputSampleRate());
            pipeline->appendPipelineStep(new EitherOrStep(
                +[]() FREEDV_NONBLOCKING { return g_bwExpandEnabled.load(std::memory_order_acquire); },
                bwe, bypass));
        }
        return pipeline.release();
    }
    if (legacy_)
    {
        auto pipeline = new AudioPipeline(inputSampleRate, outputSampleRate);
        pipeline->appendPipelineStep(legacy_->receiveStep(sync_, snr_, rxFreqOffset_, getRxStateFn, getFreqOffsetFn));
        return pipeline;
    }

#ifdef HORIZON_NBTV
    if (voiceImageMode_)
    {
        auto pipeline = std::make_unique<AudioPipeline>(inputSampleRate, outputSampleRate);
        pipeline->appendPipelineStep(preparedImageRx_.release());
        return pipeline.release();
    }
#endif

    std::shared_ptr<ReceivePipelineState> state = std::make_shared<ReceivePipelineState>();
    assert(state != nullptr);

    state->getRxStateFn = getRxStateFn;
    state->getFreqOffsetFn = getFreqOffsetFn;
    state->getSigPwrAvgFn = getSigPwrAvgFn;
   
    auto rxStep = new RADEReceiveStep(rade_, &fargan_, radeTextPtr_, +[](RADEReceiveStep* step) FREEDV_NONBLOCKING {
        FreeDVInterface* state = (FreeDVInterface*)step->getStateObj();
        auto finalSync = step->getSync();
        if (!finalSync && state->sync_.load(std::memory_order_relaxed) && state->radeV2Text_)
        {
            FREEDV_BEGIN_VERIFIED_SAFE
            rade_v2_text_rx_reset(state->radeV2Text_);
            FREEDV_END_VERIFIED_SAFE
        }
        (*step->getRxStateFn()()).store(finalSync, std::memory_order_release);
        if (finalSync)
        {
            state->snr_.store(step->getSnr(), std::memory_order_release);
        }
        state->sync_.store(finalSync, std::memory_order_release);

        // Verified that rade_freq_offset() is a simple getter as of 2026-10-22.
        FREEDV_BEGIN_VERIFIED_SAFE
        state->rxFreqOffset_.store(rade_freq_offset(state->rade_), std::memory_order_release);
        FREEDV_END_VERIFIED_SAFE
    }, getFreqOffsetFn);
    rxStep->setStateObj(this);
    rxStep->setRxStateFn(getRxStateFn);
    if (radeV2_)
        rxStep->setAuxiliarySink(+[](void* context, float symbol, int end) {
            auto* self = static_cast<FreeDVInterface*>(context);
            RadioText::modem.receiveSymbol(symbol, end != 0);
            if (self->radeV2Text_)
            {
                if (end) rade_v2_text_rx_reset(self->radeV2Text_);
                else rade_v2_text_rx_symbol(self->radeV2Text_, symbol);
            }
        }, this);

    auto pipeline = new AudioPipeline(inputSampleRate, outputSampleRate);
    pipeline->appendPipelineStep(rxStep);
     
    auto bwExpandStep = new BandwidthExpandStep();
    auto bwExpandBypass = new AudioPipeline(bwExpandStep->getInputSampleRate(), bwExpandStep->getOutputSampleRate());
        
    auto eitherOrBwExpandStep = new EitherOrStep(
        +[]() FREEDV_NONBLOCKING { return g_bwExpandEnabled.load(std::memory_order_acquire); },
        bwExpandStep,
        bwExpandBypass
    );
    pipeline->appendPipelineStep(eitherOrBwExpandStep);

    return pipeline;
}

void FreeDVInterface::prepareAudioThread()
{
    if (legacy_) LegacyModem::prepareAudioThread();
}

void FreeDVInterface::releaseAudioThread()
{
    if (legacy_) LegacyModem::releaseAudioThread();
}

void FreeDVInterface::restartTxVocoder() FREEDV_NONBLOCKING
{ 
    if (radeTxStep_) radeTxStep_->restartVocoder(); 
}
