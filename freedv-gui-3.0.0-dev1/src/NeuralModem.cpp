#include "NeuralModem.h"
#include "pipeline/IPipelineStep.h"

#include "../contrib/voice-modems/mondrian/mondrian.h"
#include "../contrib/voice-modems/nora/nora.h"
#include "../contrib/voice-modems/nora2/nora2.h"
#include "../contrib/voice-modems/pace/pace.h"
#include "../contrib/voice-modems/escher/escher.h"

#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace NeuralModem
{
namespace
{
constexpr int MaxRxBlock = std::max(NORA2_RX_MAX_OUT(RadioFrame), PACE_RX_MAX_OUT(RadioFrame));
constexpr int MaxTxTail = std::max({6144, PACE_TX_END_MAX_OUT, ESCHER_TX_END_MAX});
static_assert(EscherRadioRate == ESCHER_SIGNAL_RATE);

template<class Status, auto Open, auto Close, auto SetId, auto TxReset, auto Transmit,
    auto TxEnd, auto RxReset, auto Receive, auto RxStatus>
struct Api
{
    using Handle = decltype(Open(nullptr));
    using StatusType = Status;
    static constexpr int radioRate = RadioRate;
    static constexpr int radioFrame = RadioFrame;
    static constexpr int rxCapacity = MaxRxBlock;
    static constexpr float txScale = 1.0f;
    static float signalMetric(const StatusType& status) { return status.snr_db; }
    static constexpr auto close = Close;
    static constexpr auto setId = SetId;
    static constexpr auto txReset = TxReset;
    static constexpr auto tx = Transmit;
    static constexpr auto txEnd = TxEnd;
    static constexpr auto rxReset = RxReset;
    static constexpr auto rx = Receive;
    static constexpr auto rxStatus = RxStatus;

    static Handle open(const char* file)
    {
        wxFileName model(wxStandardPaths::Get().GetExecutablePath());
        model.AppendDir("voice-models");
        model.SetFullName(wxString::FromAscii(file));
        return Open(model.GetFullPath().ToUTF8());
    }
};

using Nora = Api<nora_status_t, nora_open, nora_close, nora_tx_set_id, nora_tx_reset, nora_tx,
    nora_tx_end, nora_rx_reset, nora_rx, nora_rx_status>;
using Nora2 = Api<nora2_status_t, nora2_open, nora2_close, nora2_tx_set_id, nora2_tx_reset, nora2_tx,
    nora2_tx_end, nora2_rx_reset, nora2_rx, nora2_rx_status>;
using Wide = Api<mondrian_status_t, mondrian_open, mondrian_close, mondrian_tx_set_id, mondrian_tx_reset,
    mondrian_tx, mondrian_tx_end, mondrian_rx_reset, mondrian_rx, mondrian_rx_status>;
using Pace = Api<pace_status_t, pace_open, pace_close, pace_tx_set_id, pace_tx_reset, pace_tx,
    pace_tx_end, pace_rx_reset, pace_rx, pace_rx_status>;

struct FmEscher : Api<escher_status_t, escher_open, escher_close, escher_tx_set_id,
    escher_tx_reset, escher_tx, escher_tx_end, escher_rx_reset, escher_rx_audio, escher_rx_status>
{
    static constexpr int radioRate = EscherRadioRate;
    static constexpr int radioFrame = EscherRadioFrame;
    static constexpr int rxCapacity = ESCHER_RX_MAX_OUT(radioFrame);
    // Audio sent to a flat FM modulator represents ±3600 Hz at full scale.
    static constexpr float txScale = 1.0f / 3600.0f;
    static float signalMetric(const StatusType& status) { return status.cn0_db; }
};

template<class Modem>
class Tx final : public IPipelineStep
{
public:
    Tx(const char* model, const char* callsign, const char* grid)
        : modem_(Modem::open(model), Modem::close)
    {
        if (!modem_) throw std::runtime_error(model);
        if (Modem::setId(modem_.get(), callsign, grid) != 0)
            throw std::invalid_argument("Invalid station ID");
        reset();
    }

    int getInputSampleRate() const FREEDV_NONBLOCKING override { return SpeechRate; }
    int getOutputSampleRate() const FREEDV_NONBLOCKING override { return Modem::radioRate; }

    short* execute(short* samples, int count, int* produced) FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        *produced = 0;
        if (count == 0)
        {
            if (active_)
            {
                tailSize_ = Modem::txEnd(modem_.get(), tail_.data());
                active_ = false;
            }
            *produced = std::min(Modem::radioFrame, tailSize_ - tailRead_);
            writeSamples(tail_.data() + tailRead_, *produced, output_.data());
            tailRead_ += *produced;
            return output_.data();
        }

        active_ = true;
        while (count > 0)
        {
            const int block = std::min(count, SpeechFrame);
            ConvertToFloatSampleType_(samples, input_.data(), block);
            const int written = Modem::tx(modem_.get(), input_.data(), block, tail_.data());
            if (*produced + written > static_cast<int>(output_.size())) break;
            writeSamples(tail_.data(), written, output_.data() + *produced);
            *produced += written;
            samples += block;
            count -= block;
        }
        return output_.data();
        FREEDV_END_VERIFIED_SAFE
    }

    void reset() FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        Modem::txReset(modem_.get());
        active_ = false;
        tailSize_ = tailRead_ = 0;
        FREEDV_END_VERIFIED_SAFE
    }

private:
    static void writeSamples(const float* input, int count, short* output)
    {
        for (int i = 0; i < count; ++i)
            output[i] = static_cast<short>(std::clamp(input[i] * Modem::txScale, -1.0f, 1.0f) * 32767.0f);
    }

    std::unique_ptr<std::remove_pointer_t<typename Modem::Handle>, decltype(Modem::close)> modem_;
    std::array<float, SpeechFrame> input_{};
    std::array<float, MaxTxTail> tail_{};
    std::array<short, Modem::radioRate> output_{};
    bool active_ = false;
    int tailSize_ = 0;
    int tailRead_ = 0;
};

template<class Modem>
class Rx final : public IPipelineStep
{
public:
    Rx(const char* model, std::atomic<int>& sync, std::atomic<float>& snr, std::atomic<float>& offset,
        std::atomic<int>& rxState, std::atomic<bool>& resetRequested, const std::atomic<bool>& escherRadioAllowed,
        StationCallback station, void* context)
        : modem_(Modem::open(model), Modem::close), sync_(sync), snr_(snr), offset_(offset),
          rxState_(rxState), resetRequested_(resetRequested), escherRadioAllowed_(escherRadioAllowed),
          station_(station), context_(context)
    {
        if (!modem_) throw std::runtime_error(model);
    }

    int getInputSampleRate() const FREEDV_NONBLOCKING override { return Modem::radioRate; }
    int getOutputSampleRate() const FREEDV_NONBLOCKING override { return SpeechRate; }

    short* execute(short* samples, int count, int* produced) FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        if constexpr (std::is_same_v<Modem, FmEscher>)
        {
            if (!escherRadioAllowed_.load(std::memory_order_acquire))
            {
                if (!blocked_) reset();
                blocked_ = true;
                *produced = SpeechFrame;
                output_.fill(0);
                return output_.data();
            }
            blocked_ = false;
        }
        if (resetRequested_.exchange(false, std::memory_order_acq_rel))
            reset();
        while (count > 0)
        {
            const int block = std::min(count, Modem::radioFrame);
            ConvertToFloatSampleType_(samples, input_.data(), block);
            const int decoded = Modem::rx(modem_.get(), input_.data(), block, speech_.data());
            typename Modem::StatusType status{};
            Modem::rxStatus(modem_.get(), &status);
            if (status.sync && !wasSynced_) station_(context_, "");
            if (status.sync && !status.callsign[0]) lastCall_.fill(0);
            if (status.callsign[0] && std::strcmp(status.callsign, lastCall_.data()) != 0)
            {
                std::strncpy(lastCall_.data(), status.callsign, lastCall_.size() - 1);
                station_(context_, lastCall_.data());
            }
            if (!status.sync && wasSynced_) station_(context_, "");
            wasSynced_ = status.sync;
            sync_.store(status.sync, std::memory_order_release);
            rxState_.store(status.sync, std::memory_order_release);
            if (status.sync) snr_.store(Modem::signalMetric(status), std::memory_order_release);
            offset_.store(status.freq_offset, std::memory_order_release);

            for (int i = 0; i < decoded && queued_ < Modem::rxCapacity; ++i)
            {
                outputQueue_[(read_ + queued_) % Modem::rxCapacity] =
                    static_cast<short>(std::clamp(speech_[i], -1.0f, 1.0f) * 32767.0f);
                ++queued_;
            }
            samples += block;
            count -= block;
        }
        *produced = std::min(queued_, SpeechFrame);
        for (int i = 0; i < *produced; ++i)
            output_[i] = outputQueue_[(read_ + i) % Modem::rxCapacity];
        read_ = (read_ + *produced) % Modem::rxCapacity;
        queued_ -= *produced;
        return output_.data();
        FREEDV_END_VERIFIED_SAFE
    }

    void reset() FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        Modem::rxReset(modem_.get());
        lastCall_.fill(0);
        wasSynced_ = false;
        station_(context_, "");
        read_ = queued_ = 0;
        sync_.store(0, std::memory_order_release);
        rxState_.store(0, std::memory_order_release);
        FREEDV_END_VERIFIED_SAFE
    }

private:
    std::unique_ptr<std::remove_pointer_t<typename Modem::Handle>, decltype(Modem::close)> modem_;
    std::atomic<int>& sync_;
    std::atomic<float>& snr_;
    std::atomic<float>& offset_;
    std::atomic<int>& rxState_;
    std::atomic<bool>& resetRequested_;
    const std::atomic<bool>& escherRadioAllowed_;
    bool blocked_ = false;
    StationCallback station_;
    void* context_;
    std::array<char, 12> lastCall_{};
    std::array<float, Modem::radioFrame> input_{};
    std::array<float, Modem::rxCapacity> speech_{};
    std::array<short, Modem::rxCapacity> outputQueue_{};
    std::array<short, SpeechFrame> output_{};
    int read_ = 0;
    int queued_ = 0;
    bool wasSynced_ = false;
};

template<template<class> class Direction, class... Args>
std::unique_ptr<IPipelineStep> make(const char* mode, Args&&... args)
{
    if (std::strcmp(mode, NoraV1) == 0)
        return std::make_unique<Direction<Nora>>("nora.bin", std::forward<Args>(args)...);
    if (std::strcmp(mode, NoraV2) == 0)
        return std::make_unique<Direction<Nora2>>("nora2.bin", std::forward<Args>(args)...);
    if (std::strcmp(mode, Mondrian) == 0)
        return std::make_unique<Direction<Wide>>("mondrian.bin", std::forward<Args>(args)...);
    if (std::strcmp(mode, PaceV1) == 0)
        return std::make_unique<Direction<Pace>>("pace.bin", std::forward<Args>(args)...);
    if (std::strcmp(mode, Escher) == 0)
        return std::make_unique<Direction<FmEscher>>("escher.bin", std::forward<Args>(args)...);
    return {};
}
}

const char* label(const char* mode)
{
    if (std::strcmp(mode, NoraV1) == 0) return "NORA V1";
    if (std::strcmp(mode, NoraV2) == 0) return "NORA V2";
    if (std::strcmp(mode, Mondrian) == 0) return "Mondrian";
    if (std::strcmp(mode, PaceV1) == 0) return "PACE V1";
    if (std::strcmp(mode, Escher) == 0) return "Escher";
    return mode;
}

std::unique_ptr<IPipelineStep> transmit(const char* mode, const char* callsign, const char* grid)
{
    return make<Tx>(mode, callsign, grid);
}

std::unique_ptr<IPipelineStep> receive(const char* mode, std::atomic<int>& sync, std::atomic<float>& snr,
    std::atomic<float>& offset, std::atomic<int>& rxState, std::atomic<bool>& resetRequested,
    const std::atomic<bool>& escherRadioAllowed, StationCallback station, void* context)
{
    return make<Rx>(mode, sync, snr, offset, rxState, resetRequested, escherRadioAllowed, station, context);
}
}
