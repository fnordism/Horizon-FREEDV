#include "EscherModem.h"

#include <algorithm>
#include <cmath>
#include <vector>
#include "escher.h"
#include "pipeline/IPipelineStep.h"

namespace
{
constexpr int CHUNK = 480;

short toShort(float v)
{
    return static_cast<short>(std::lrintf(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
}

class EscherTxStep final : public IPipelineStep
{
public:
    explicit EscherTxStep(escher_t* e)
        : e_(e), in_(CHUNK), mod_(std::max(3 * CHUNK / 2 + 720, ESCHER_TX_END_MAX)), out_(EscherModem::MODEM_RATE) {}

    int getInputSampleRate() const FREEDV_NONBLOCKING override { return EscherModem::SPEECH_RATE; }
    int getOutputSampleRate() const FREEDV_NONBLOCKING override { return EscherModem::MODEM_RATE; }

    short* execute(short* samples, int count, int* produced) FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        *produced = 0;
        if (count == 0)
        {
            // End of over: flush once, then report nothing left.
            if (active_)
            {
                append(escher_tx_end(e_, mod_.data()), produced);
                escher_tx_reset(e_);
                active_ = false;
            }
            return out_.data();
        }
        while (count > 0)
        {
            const int n = std::min(count, CHUNK);
            for (int i = 0; i < n; ++i) in_[i] = samples[i] / 32768.0f;
            append(escher_tx(e_, in_.data(), n, mod_.data()), produced);
            samples += n;
            count -= n;
            active_ = true;
        }
        return out_.data();
        FREEDV_END_VERIFIED_SAFE
    }

    void reset() FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        escher_tx_reset(e_);
        FREEDV_END_VERIFIED_SAFE
        active_ = false;
    }

private:
    void append(int n, int* produced)
    {
        n = std::min(n, static_cast<int>(out_.size()) - *produced);
        for (int i = 0; i < n; ++i)
            out_[(*produced)++] = toShort(mod_[i] / EscherModem::FULL_SCALE_HZ);
    }

    escher_t* e_;
    std::vector<float> in_, mod_;
    std::vector<short> out_;
    bool active_ = false;
};

class EscherRxStep final : public IPipelineStep
{
public:
    EscherRxStep(escher_t* e, std::atomic<int>& sync, std::atomic<float>& snr,
        const realtime_fp<std::atomic<int>*()>& state)
        : e_(e), sync_(sync), snr_(snr), state_(state),
          in_(CHUNK), speech_(ESCHER_RX_MAX_OUT(CHUNK)), out_(4 * ESCHER_RX_MAX_OUT(CHUNK)) {}

    int getInputSampleRate() const FREEDV_NONBLOCKING override { return EscherModem::MODEM_RATE; }
    int getOutputSampleRate() const FREEDV_NONBLOCKING override { return EscherModem::SPEECH_RATE; }

    short* execute(short* samples, int count, int* produced) FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        *produced = 0;
        while (count > 0)
        {
            const int n = std::min(count, CHUNK);
            for (int i = 0; i < n; ++i) in_[i] = samples[i] / 32768.0f;
            int m = escher_rx_audio(e_, in_.data(), n, speech_.data());
            m = std::min(m, static_cast<int>(out_.size()) - *produced);
            for (int i = 0; i < m; ++i) out_[(*produced)++] = toShort(speech_[i]);
            samples += n;
            count -= n;
        }
        escher_status_t st;
        escher_rx_status(e_, &st);
        sync_.store(st.sync, std::memory_order_release);
        if (st.sync) snr_.store(st.value_snr_db, std::memory_order_release);
        state_()->store(st.sync, std::memory_order_release);
        return out_.data();
        FREEDV_END_VERIFIED_SAFE
    }

    void reset() FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        escher_rx_reset(e_);
        FREEDV_END_VERIFIED_SAFE
    }

private:
    escher_t* e_;
    std::atomic<int>& sync_;
    std::atomic<float>& snr_;
    realtime_fp<std::atomic<int>*()> state_;
    std::vector<float> in_, speech_;
    std::vector<short> out_;
};
}

EscherModem::EscherModem(const std::string& weightsPath)
    : tx_(escher_open(weightsPath.c_str())), rx_(escher_open(weightsPath.c_str()))
{
}

EscherModem::~EscherModem()
{
    if (tx_) escher_close(tx_);
    if (rx_) escher_close(rx_);
}

void EscherModem::setCallsign(const char* callsign)
{
    if (tx_) escher_tx_set_id(tx_, callsign, "");
}

IPipelineStep* EscherModem::transmitStep()
{
    return new EscherTxStep(tx_);
}

IPipelineStep* EscherModem::receiveStep(std::atomic<int>& sync, std::atomic<float>& snr,
    const realtime_fp<std::atomic<int>*()>& state)
{
    return new EscherRxStep(rx_, sync, snr, state);
}
