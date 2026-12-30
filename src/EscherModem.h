#pragma once

#include <atomic>
#include <string>
#include "freedv_sanitizers.h"
#include "util/realtime_fp.h"

class IPipelineStep;
struct escher;

// Escher neural voice (FM, VHF/UHF). The "modem signal" is baseband audio for
// an FM data port: TX audio drives the deviation, RX audio is the discriminator.
// The pipeline steps must be destroyed before this object.
class EscherModem
{
public:
    static constexpr int MODEM_RATE = 24000;
    static constexpr int SPEECH_RATE = 16000;
    static constexpr float FULL_SCALE_HZ = 3600.0f; // deviation at digital full scale

    explicit EscherModem(const std::string& weightsPath);
    ~EscherModem();

    bool ok() const { return tx_ != nullptr && rx_ != nullptr; }
    void setCallsign(const char* callsign);

    IPipelineStep* transmitStep();
    IPipelineStep* receiveStep(std::atomic<int>& sync, std::atomic<float>& snr,
        const realtime_fp<std::atomic<int>*()>& state);

private:
    // Separate instances: TX and RX run on different threads.
    escher* tx_;
    escher* rx_;
};
