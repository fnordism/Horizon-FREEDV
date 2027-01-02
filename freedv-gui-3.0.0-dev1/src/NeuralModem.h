#pragma once

#include <atomic>
#include <cstring>
#include <memory>

class IPipelineStep;

namespace NeuralModem
{
inline constexpr const char* NoraV1 = "NORAV1";
inline constexpr const char* NoraV2 = "NORAV2";
inline constexpr const char* Mondrian = "MONDRIAN";
inline constexpr const char* PaceV1 = "PACEV1";
inline constexpr const char* Escher = "ESCHER1";
inline constexpr int SpeechRate = 16000;
inline constexpr int RadioRate = 8000;
inline constexpr int SpeechFrame = 1920;
inline constexpr int RadioFrame = 960;
inline constexpr int EscherRadioRate = 24000;
inline constexpr int EscherRadioFrame = 2880; // 120 ms, like the other neural modes.
inline constexpr double EscherNoiseBandwidthDb = 34.8;

inline bool isMode(const char* mode)
{
    return std::strcmp(mode, NoraV1) == 0 || std::strcmp(mode, NoraV2) == 0 ||
        std::strcmp(mode, Mondrian) == 0 || std::strcmp(mode, PaceV1) == 0 || std::strcmp(mode, Escher) == 0;
}
const char* label(const char* mode);
using StationCallback = void (*)(void*, const char*);

std::unique_ptr<IPipelineStep> transmit(const char* mode, const char* callsign, const char* grid);
std::unique_ptr<IPipelineStep> receive(const char* mode, std::atomic<int>& sync, std::atomic<float>& snr,
    std::atomic<float>& offset, std::atomic<int>& rxState, std::atomic<bool>& resetRequested,
    const std::atomic<bool>& escherRadioAllowed, StationCallback station, void* context);
}
