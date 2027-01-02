#include "engine.h"
#include <nbtv/nbtv.h>
#include <nbtv/voice.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

namespace
{
constexpr int layout = NBTV_DUPLEX_NARROW;
constexpr auto pictureModel = "261122-3.bin";
constexpr auto hqModel = "261202-1.bin";
constexpr auto detailModel = "261201-2.bin";
struct PictureProfile { int mode; int groups; const char* model; };
constexpr std::array pictureProfiles = {
    PictureProfile{12, 1, pictureModel}, PictureProfile{8, 1, hqModel},
    PictureProfile{9, 4, detailModel}
};
// Register the new weights first so the legacy model remains the fallback.
constexpr std::array rxModels = {
    "261226-3.bin", "261226-4.bin", "261226-7.bin", "261226-8.bin",
    "261226-9.bin", "261226-14.bin", "261226-16.bin", "261226-18.bin",
    "261226-20.bin", "261226-21.bin", "261226-22.bin", "261226-23.bin",
    "261226-25.bin", "261226-27.bin", "261226-28.bin",
    "261201-1.bin", detailModel, "261201-3.bin", hqModel, "261202-2.bin", "261202-3.bin",
    "261123-1.bin", pictureModel, "261122-4.bin", "261123-4.bin", "261125-3.bin",
    "261126-2.bin", "261126-1.bin", "261126-4.bin", "261126-5.bin"
};
constexpr std::array rxMerges = {
    "261226-15.bin", "261226-17.bin", "261226-24.bin", "261226-26.bin",
    "261124-7.bin", "261124-8.bin", "261124-9.bin", "261124-10.bin"
};

using Model = std::unique_ptr<nbtv_model, decltype(&nbtv_model_destroy)>;
std::vector<uint8_t> readWeights(const wchar_t* directory, const char* name)
{
    std::ifstream file(std::filesystem::path(directory) / name, std::ios::binary | std::ios::ate);
    auto size = file.tellg();
    if (size <= 0 || size > 64 * 1024 * 1024)
        return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
        return {};
    return bytes;
}

Model loadModel(const wchar_t* directory, const char* name)
{
    const auto bytes = readWeights(directory, name);
    return {bytes.empty() ? nullptr : nbtv_model_load(bytes.data(), bytes.size()), nbtv_model_destroy};
}

}

struct hnbtv_tx
{
    std::unique_ptr<nbtv_tx, decltype(&nbtv_tx_destroy)> picture{nbtv_tx_create(HNBTV_RATE), nbtv_tx_destroy};
    std::unique_ptr<nbtv_voice_tx, decltype(&nbtv_voice_tx_destroy)> voice{nbtv_voice_tx_create(NBTV_VOICE_RADE_V2), nbtv_voice_tx_destroy};
    std::unique_ptr<nbtv_duplex_tx, decltype(&nbtv_duplex_tx_destroy)> mixer{nbtv_duplex_tx_create(layout), nbtv_duplex_tx_destroy};
    std::array<float, 4096> iq{};
};

struct hnbtv_rx
{
    std::unique_ptr<nbtv_rx, decltype(&nbtv_rx_destroy)> picture{nullptr, nbtv_rx_destroy};
    std::unique_ptr<nbtv_voice_rx, decltype(&nbtv_voice_rx_destroy)> voice{nullptr, nbtv_voice_rx_destroy};
    std::unique_ptr<nbtv_duplex_rx, decltype(&nbtv_duplex_rx_destroy)> splitter{nullptr, nbtv_duplex_rx_destroy};
    std::unique_ptr<nbtv_rx_frame> frame;
    std::array<float, 4096> iq{};
};

hnbtv_tx* hnbtv_tx_create(const wchar_t* models)
{
    return hnbtv_tx_create_for_picture(models, HNBTV_FAST);
}

hnbtv_tx* hnbtv_tx_create_for_picture(const wchar_t* models, hnbtv_picture_quality quality)
{
    const auto index = static_cast<size_t>(quality);
    if (index >= pictureProfiles.size()) return nullptr;
    const auto& profile = pictureProfiles[index];
    try
    {
        auto tx = std::make_unique<hnbtv_tx>();
        auto model = loadModel(models, profile.model);
        if (!tx->picture || !tx->voice || !tx->mixer || !model ||
            nbtv_tx_set_mode(tx->picture.get(), profile.mode) != 0 ||
            nbtv_tx_set_duplex(tx->picture.get(), layout, 0) != 0 ||
            (quality != HNBTV_FAST && nbtv_tx_set_picture_groups(tx->picture.get(), profile.mode, profile.groups) != 0))
            return nullptr;
        nbtv_tx_set_model(tx->picture.get(), model.get());
        return tx.release();
    }
    catch (...) { return nullptr; }
}

void hnbtv_tx_destroy(hnbtv_tx* tx) { delete tx; }
void hnbtv_tx_reset(hnbtv_tx* tx)
{
    nbtv_voice_tx_reset(tx->voice.get());
    nbtv_duplex_tx_reset(tx->mixer.get());
}

void hnbtv_tx_set_aux(hnbtv_tx* tx, float (*source)(void*), void* context)
{
    nbtv_voice_tx_set_aux(tx->voice.get(), source, context);
}

int hnbtv_picture_capacity(hnbtv_tx* tx)
{
    return nbtv_tx_frame_samples(tx->picture.get()) + nbtv_tx_tail_samples(tx->picture.get());
}

int hnbtv_encode_picture(hnbtv_tx* tx, const uint8_t* rgb, const char* call, float* pcm, int capacity)
{
    if (capacity < hnbtv_picture_capacity(tx)) return -1;
    nbtv_tx_set_callsign(tx->picture.get(), call);
    const int n = nbtv_tx_encode_image(tx->picture.get(), rgb, pcm, capacity, nullptr, nullptr);
    if (n <= 0) return -1;
    const int tail = nbtv_tx_finish(tx->picture.get(), pcm + n, capacity - n);
    return tail >= 0 ? n + tail : -1;
}

static void drainVoice(hnbtv_tx* tx)
{
    while (const int n = nbtv_voice_tx_read(tx->voice.get(), tx->iq.data(), tx->iq.size() / 2))
        nbtv_duplex_tx_push_voice(tx->mixer.get(), tx->iq.data(), n);
}

void hnbtv_encode_voice(hnbtv_tx* tx, const float* pcm, int count)
{
    nbtv_voice_tx_push(tx->voice.get(), pcm, count);
    drainVoice(tx);
}

void hnbtv_end_voice(hnbtv_tx* tx)
{
    nbtv_voice_tx_finish(tx->voice.get());
    drainVoice(tx);
    const std::array<float, 800> silence{};
    nbtv_duplex_tx_push_voice(tx->mixer.get(), silence.data(), silence.size() / 2);
}

int hnbtv_read_voice_signal(hnbtv_tx* tx, float* pcm, int capacity)
{
    const int count = std::min(capacity, nbtv_duplex_tx_pending_voice(tx->mixer.get()));
    if (count > 0) nbtv_duplex_tx_read(tx->mixer.get(), pcm, count);
    return count;
}

hnbtv_rx* hnbtv_rx_create(const wchar_t* models, int picture)
{
    try
    {
        auto rx = std::make_unique<hnbtv_rx>();
        if (picture)
        {
            rx->picture.reset(nbtv_rx_create(HNBTV_RATE));
            if (!rx->picture || nbtv_rx_set_duplex(rx->picture.get(), layout) != 0 ||
                nbtv_rx_set_mode_family(rx->picture.get(), NBTV_MODE_FAMILY_SHORTWAVE) != 0)
                return nullptr;
            for (const auto* name : rxModels)
            {
                auto model = loadModel(models, name);
                if (!model) return nullptr;
                nbtv_rx_set_model(rx->picture.get(), model.get());
            }
            for (const auto* name : rxMerges)
            {
                const auto bytes = readWeights(models, name);
                if (bytes.empty()) return nullptr;
                std::unique_ptr<nbtv_merge, decltype(&nbtv_merge_destroy)> merge(
                    nbtv_merge_load(bytes.data(), bytes.size()), nbtv_merge_destroy);
                if (!merge) return nullptr;
                nbtv_rx_set_merge(rx->picture.get(), merge.get());
            }
            rx->frame = std::make_unique<nbtv_rx_frame>();
        }
        else
        {
            rx->voice.reset(nbtv_voice_rx_create(NBTV_VOICE_RADE_V2));
            rx->splitter.reset(nbtv_duplex_rx_create(layout));
            if (!rx->voice || !rx->splitter) return nullptr;
            nbtv_duplex_rx_enable(rx->splitter.get(), 0, 1);
        }
        return rx.release();
    }
    catch (...) { return nullptr; }
}

void hnbtv_rx_destroy(hnbtv_rx* rx) { delete rx; }
void hnbtv_rx_reset(hnbtv_rx* rx)
{
    if (rx->picture) nbtv_rx_reset(rx->picture.get());
    if (rx->voice)
    {
        nbtv_duplex_rx_reset(rx->splitter.get());
        nbtv_voice_rx_reset(rx->voice.get());
    }
}

void hnbtv_rx_set_aux(hnbtv_rx* rx, void (*sink)(void*, float, int), void* context)
{
    if (rx->voice) nbtv_voice_rx_set_aux(rx->voice.get(), sink, context);
}

void hnbtv_decode_signal(hnbtv_rx* rx, const float* pcm, int count)
{
    if (rx->picture)
    {
        nbtv_rx_push(rx->picture.get(), pcm, count);
        return;
    }
    nbtv_duplex_rx_push(rx->splitter.get(), pcm, count);
    while (const int n = nbtv_duplex_rx_read_voice(rx->splitter.get(), rx->iq.data(), rx->iq.size() / 2))
        nbtv_voice_rx_push(rx->voice.get(), rx->iq.data(), n);
}

void hnbtv_end_picture_rx(hnbtv_rx* rx) { nbtv_rx_finish(rx->picture.get()); }
int hnbtv_read_speech(hnbtv_rx* rx, float* pcm, int capacity)
{
    return nbtv_voice_rx_read(rx->voice.get(), pcm, capacity);
}
int hnbtv_read_picture(hnbtv_rx* rx, hnbtv_image* image)
{
    auto& frame = *rx->frame;
    while (nbtv_rx_poll_frame(rx->picture.get(), &frame))
    {
        if (!frame.decoded) continue;
        image->width = frame.image_width;
        image->height = frame.image_height;
        image->groups_received = frame.hq_received;
        image->groups_total = frame.hq_groups;
        std::memcpy(image->callsign, frame.callsign, sizeof(image->callsign));
        std::memcpy(image->rgb, frame.rgb, frame.image_width * frame.image_height * 3);
        return 1;
    }
    return 0;
}
hnbtv_status hnbtv_get_status(hnbtv_rx* rx)
{
    nbtv_voice_rx_status status{};
    nbtv_voice_rx_get_status(rx->voice.get(), &status);
    return {status.synced, status.overs_ended, status.snr_db};
}
