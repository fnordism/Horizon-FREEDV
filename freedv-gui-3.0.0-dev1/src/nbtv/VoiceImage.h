#pragma once
#include "pipeline/IPipelineStep.h"
#include "engine.h"
#include "util/realtime_fp.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace VoiceImage
{
inline constexpr char Mode[] = "NBeeTV";
bool available();
std::wstring modelDirectory();
// Queues the encoded picture for the next digital PTT, or replaces an earlier queue.
// Returns the prepared audio duration in milliseconds, or zero on failure.
int arm(const uint8_t* rgb, const char* callsign, hnbtv_picture_quality quality);
void clear();
void cancelTransmission();
bool busy();
int transmitPercent();
std::shared_ptr<const hnbtv_image> picture();
std::vector<std::shared_ptr<const hnbtv_image>> takeCompletedPictures();
IPipelineStep* transmit();
IPipelineStep* receive(std::atomic<int>& sync, std::atomic<float>& snr, std::atomic<bool>& standardVoice,
    realtime_fp<std::atomic<int>*()> state);
}
