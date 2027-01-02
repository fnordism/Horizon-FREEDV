#include "VoiceImage.h"
#include "RadioText.h"
#include "pipeline/AudioPipeline.h"
#include "pipeline/RADEReceiveStep.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <mutex>
#include <numbers>
#include <thread>
#include <utility>
#include <vector>
#include <wx/filename.h>
#include <wx/stdpaths.h>

namespace VoiceImage
{
namespace
{
using Tx = std::unique_ptr<hnbtv_tx, decltype(&hnbtv_tx_destroy)>;
using Rx = std::unique_ptr<hnbtv_rx, decltype(&hnbtv_rx_destroy)>;
using StandardRade = std::unique_ptr<struct rade, decltype(&rade_close)>;

std::mutex exchange;
std::shared_ptr<const std::vector<float>> pending;
std::shared_ptr<const hnbtv_image> received;
std::vector<std::shared_ptr<const hnbtv_image>> completedPictures;
bool sending = false;
std::atomic<bool> abortSending{false};
std::atomic<int> sentPercent{0};

class TransmitStep final : public IPipelineStep
{
public:
    explicit TransmitStep(Tx tx) : tx_(std::move(tx)) {}
    ~TransmitStep() override
    {
        if (image_)
        {
            std::lock_guard lock(exchange);
            sending = false;
        }
    }
    int getInputSampleRate() const FREEDV_NONBLOCKING override { return HNBTV_RATE; }
    int getOutputSampleRate() const FREEDV_NONBLOCKING override { return HNBTV_RATE; }

    void reset() FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        hnbtv_tx_reset(tx_.get());
        if (image_)
        {
            std::lock_guard lock(exchange);
            image_.reset();
            sending = false;
        }
        imagePosition_ = 0;
        filled_ = 0;
        finishing_ = false;
        FREEDV_END_VERIFIED_SAFE
    }

    short* execute(short* input, int count, int* produced) FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        *produced = 0;
        if (abortSending.exchange(false, std::memory_order_acq_rel) && image_)
        {
            std::lock_guard lock(exchange);
            image_.reset();
            sending = false;
        }
        if (count == 0)
        {
            if (!finishing_)
            {
                finishing_ = true;
                if (filled_ > 0) hnbtv_encode_voice(tx_.get(), speech_.data(), filled_);
                hnbtv_end_voice(tx_.get());
            }
            const int voice = hnbtv_read_voice_signal(tx_.get(), mix_.data(), HNBTV_BLOCK);
            const int photo = image_ ? std::min<size_t>(HNBTV_BLOCK, image_->size() - imagePosition_) : 0;
            *produced = std::max(voice, photo);
            std::fill(mix_.begin() + voice, mix_.begin() + *produced, 0);
            render(output_.data(), *produced);
            return output_.data();
        }
        if (!image_)
        {
            std::lock_guard lock(exchange);
            image_ = std::move(pending);
            if (image_)
            {
                sending = true;
                imagePosition_ = 0;
            }
        }
        while (count > 0)
        {
            const auto take = std::min(count, HNBTV_BLOCK - filled_);
            ConvertToFloatSampleType_<float, short>(input, speech_.data() + filled_, take);
            filled_ += take;
            input += take;
            count -= take;
            if (filled_ != HNBTV_BLOCK) continue;
            hnbtv_encode_voice(tx_.get(), speech_.data(), HNBTV_BLOCK);
            const int voice = hnbtv_read_voice_signal(tx_.get(), mix_.data(), HNBTV_BLOCK);
            std::fill(mix_.begin() + voice, mix_.end(), 0);
            render(output_.data() + *produced, HNBTV_BLOCK);
            *produced += HNBTV_BLOCK;
            filled_ = 0;
        }
        return output_.data();
        FREEDV_END_VERIFIED_SAFE
    }

private:
    void render(short* output, int count)
    {
        const auto photo = image_ ? std::min<size_t>(count, image_->size() - imagePosition_) : 0;
        for (size_t i = 0; i < photo; ++i)
            mix_[i] += (*image_)[imagePosition_ + i];
        imagePosition_ += photo;
        if (image_)
            sentPercent.store(static_cast<int>(100 * imagePosition_ / image_->size()), std::memory_order_relaxed);
        if (image_ && imagePosition_ == image_->size())
        {
            std::lock_guard lock(exchange);
            image_.reset();
            sending = false;
        }
        for (int i = 0; i < count; ++i)
            mix_[i] *= 0.8f;
        ConvertToIntSampleType_<short, float, 32767>(mix_.data(), output, count);
    }

    Tx tx_;
    bool finishing_ = false;
    int filled_ = 0;
    size_t imagePosition_ = 0;
    std::shared_ptr<const std::vector<float>> image_;
    std::array<float, HNBTV_BLOCK> speech_{}, mix_{};
    std::array<short, HNBTV_RATE> output_{};
};

class PictureDecoder
{
public:
    explicit PictureDecoder(Rx rx) : rx_(std::move(rx)), worker_([this] { run(); }) {}
    ~PictureDecoder()
    {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
        }
        changed_.notify_one();
        worker_.join();
    }
    void push(const float* data, int count)
    {
        if (count == 0) return;
        {
            std::lock_guard lock(mutex_);
            if (samples_.size() + count > 3 * HNBTV_RATE)
            {
                samples_.clear();
                reset_ = true;
            }
            samples_.insert(samples_.end(), data, data + count);
        }
        changed_.notify_one();
    }
    void reset()
    {
        std::lock_guard lock(mutex_);
        samples_.clear();
        reset_ = true;
        ++generation_;
    }
private:
    void run()
    {
        std::array<float, HNBTV_BLOCK> block{};
        auto image = std::make_shared<hnbtv_image>();
        for (;;)
        {
            int count;
            bool reset;
            unsigned generation;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [this] { return stopping_ || !samples_.empty(); });
                if (stopping_) return;
                count = static_cast<int>(std::min(block.size(), samples_.size()));
                std::copy_n(samples_.begin(), count, block.begin());
                samples_.erase(samples_.begin(), samples_.begin() + count);
                reset = std::exchange(reset_, false);
                generation = generation_;
            }
            if (reset) hnbtv_rx_reset(rx_.get());
            hnbtv_decode_signal(rx_.get(), block.data(), count);
            while (hnbtv_read_picture(rx_.get(), image.get()))
            {
                std::lock_guard lock(mutex_);
                if (generation == generation_)
                {
                    std::lock_guard publish(exchange);
                    received = std::move(image);
                    // Native single-frame pictures may report zero HQ groups.
                    if (received->groups_total <= 1 || received->groups_received >= received->groups_total)
                    {
                        if (completedPictures.size() == 32)
                            completedPictures.erase(completedPictures.begin());
                        completedPictures.push_back(received);
                    }
                    image = std::make_shared<hnbtv_image>();
                }
            }
        }
    }
    Rx rx_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<float> samples_;
    bool reset_ = false;
    bool stopping_ = false;
    unsigned generation_ = 0;
    std::thread worker_;
};

// The two RADE decoders can occasionally both declare sync. Check the
// location of the voice energy before accepting decoded audio from either.
class VoicePassband
{
public:
    enum class Layout { Unknown, Split, Standard };

    VoicePassband()
    {
        for (size_t i = 0; i < window_.size(); ++i)
            window_[i] = 0.5f - 0.5f * std::cos(2.0f * std::numbers::pi_v<float> * i / window_.size());
        prepare(low_, 450);
        prepare(middle_, 1050);
        prepare(noise_, 2550);
    }

    Layout update(const short* samples, int count)
    {
        while (count > 0)
        {
            const int take = std::min<int>(count, window_.size() - used_);
            for (int i = 0; i < take; ++i)
                input_[used_ + i] = samples[i] * window_[used_ + i];
            samples += take;
            count -= take;
            used_ += take;
            if (used_ != window_.size()) continue;

            const float floor = power(noise_) / noise_.size();
            const float low = std::max(0.0f, power(low_) - floor * low_.size());
            const float middle = std::max(0.0f, power(middle_) - floor * middle_.size());
            // Give an ambiguous spectrum to both demodulators. Neither energy
            // nor sync alone is sufficient evidence to force a switch.
            if (low > 0 && low > 0.16f * middle && low > 2 * floor * low_.size())
                layout_ = Layout::Split;
            else if (middle > 0 && low < 0.05f * middle && middle > 2 * floor * middle_.size())
                layout_ = Layout::Standard;
            else
                layout_ = Layout::Unknown;
            used_ = 0;
        }
        return layout_;
    }

    void reset() { used_ = 0; layout_ = Layout::Unknown; }

private:
    template<size_t N>
    static void prepare(std::array<float, N>& coefficients, float startHz)
    {
        for (size_t i = 0; i < N; ++i)
            coefficients[i] = 2.0f * std::cos(2.0f * std::numbers::pi_v<float> *
                (startHz + i * 50.0f) / static_cast<float>(HNBTV_RATE));
    }

    template<size_t N>
    float power(const std::array<float, N>& coefficients) const
    {
        float sum = 0;
        for (const float coefficient : coefficients)
        {
            float recent = 0, previous = 0;
            for (const float value : input_)
            {
                const float next = value + coefficient * recent - previous;
                previous = recent;
                recent = next;
            }
            sum += recent * recent + previous * previous - coefficient * recent * previous;
        }
        return std::max(0.0f, sum);
    }

    std::array<float, HNBTV_BLOCK> window_{}, input_{};
    std::array<float, 10> low_{};
    std::array<float, 17> middle_{};
    std::array<float, 9> noise_{};
    size_t used_ = 0;
    Layout layout_ = Layout::Unknown;
};

class ReceiveStep final : public IPipelineStep
{
public:
    ReceiveStep(Rx voice, Rx image, StandardRade rade, std::atomic<int>& sync, std::atomic<float>& snr,
        std::atomic<bool>& standardVoice, realtime_fp<std::atomic<int>*()> state)
        : voice_(std::move(voice)), image_(std::move(image)), rade_(std::move(rade)),
          sync_(sync), snr_(snr), standardVoice_(standardVoice), state_(state)
    {
        float silence[320] = {};
        float features[5 * NB_TOTAL_FEATURES] = {};
        fargan_init(&vocoder_);
        fargan_cont(&vocoder_, silence, features);
        standardDecoder_ = new RADEReceiveStep(rade_.get(), &vocoder_, nullptr,
            +[](RADEReceiveStep*) FREEDV_NONBLOCKING {},
            +[]() FREEDV_NONBLOCKING { return 0.0f; });
        standardPipeline_.appendPipelineStep(standardDecoder_);
    }
    int getInputSampleRate() const FREEDV_NONBLOCKING override { return HNBTV_RATE; }
    int getOutputSampleRate() const FREEDV_NONBLOCKING override { return HNBTV_RATE; }
    short* execute(short* samples, int count, int* produced) FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        const auto layout = passband_.update(samples, count);
        const bool acceptStandard = layout != VoicePassband::Layout::Split;
        const bool acceptNbtv = layout != VoicePassband::Layout::Standard;
        int standardCount = 0;
        short* standardAudio = output_.data();
        if (acceptStandard)
            standardAudio = standardPipeline_.execute(samples, count, &standardCount);
        else
        {
            // Advance the other receiver on silence so it cannot acquire a
            // false lock on this passband. The image decoder still gets RF audio.
            for (int left = count; left > 0;)
            {
                const int take = std::min<int>(left, silence_.size());
                int discarded = 0;
                standardPipeline_.execute(silence_.data(), take, &discarded);
                left -= take;
            }
        }
        while (count > 0)
        {
            const int take = std::min<int>(count, input_.size());
            ConvertToFloatSampleType_<float, short>(samples, input_.data(), take);
            image_.push(input_.data(), take);
            if (!acceptNbtv) std::fill_n(input_.data(), take, 0.0f);
            hnbtv_decode_signal(voice_.get(), input_.data(), take);
            samples += take;
            count -= take;
        }
        const auto status = hnbtv_get_status(voice_.get());
        const int nbtvCount = hnbtv_read_speech(voice_.get(), speech_.data(), speech_.size());
        const bool standardSync = acceptStandard && standardDecoder_->getSync();
        const bool nbtvSync = acceptNbtv && status.synced;
        if (useStandard_ ? !standardSync : !nbtvSync)
        {
            if (standardSync && standardCount > 0)
                useStandard_ = true;
            else if (nbtvSync && nbtvCount > 0)
                useStandard_ = false;
        }
        const bool synced = useStandard_ ? standardSync : nbtvSync;
        standardVoice_.store(synced && useStandard_, std::memory_order_release);
        snr_.store(useStandard_ ? standardDecoder_->getSnr() : status.snr, std::memory_order_release);
        sync_.store(synced, std::memory_order_release);
        state_()->store(synced, std::memory_order_release);
        if (useStandard_)
        {
            *produced = acceptStandard ? standardCount : 0;
            return standardAudio;
        }
        *produced = acceptNbtv ? nbtvCount : 0;
        ConvertToIntSampleType_<short, float, 32767>(speech_.data(), output_.data(), *produced);
        return output_.data();
        FREEDV_END_VERIFIED_SAFE
    }
    void reset() FREEDV_NONBLOCKING override
    {
        FREEDV_BEGIN_VERIFIED_SAFE
        hnbtv_rx_reset(voice_.get());
        image_.reset();
        standardPipeline_.reset();
        passband_.reset();
        standardVoice_.store(false, std::memory_order_release);
        useStandard_ = false;
        sync_.store(0, std::memory_order_release);
        FREEDV_END_VERIFIED_SAFE
    }
private:
    Rx voice_;
    PictureDecoder image_;
    StandardRade rade_;
    FARGANState vocoder_;
    AudioPipeline standardPipeline_{HNBTV_RATE, HNBTV_RATE};
    RADEReceiveStep* standardDecoder_ = nullptr; // Owned by standardPipeline_.
    VoicePassband passband_;
    bool useStandard_ = false;
    std::atomic<int>& sync_;
    std::atomic<float>& snr_;
    std::atomic<bool>& standardVoice_;
    realtime_fp<std::atomic<int>*()> state_;
    std::array<float, HNBTV_BLOCK> input_{};
    std::array<short, HNBTV_BLOCK> silence_{};
    std::array<float, HNBTV_RATE / 2> speech_{};
    std::array<short, HNBTV_RATE / 2> output_{};
};
}

std::wstring modelDirectory()
{
    // Resolve the immutable executable path on first access from the UI.
    // Audio workers reuse it instead of querying wxStandardPaths concurrently.
    static const auto directory = [] {
        const wxFileName program(wxStandardPaths::Get().GetExecutablePath());
        return (std::filesystem::path(program.GetPath().ToStdWstring()) / L"nbtv-models").wstring();
    }();
    return directory;
}

bool available()
{
    std::error_code error;
    return std::filesystem::is_regular_file(std::filesystem::path(modelDirectory()) / "261122-3.bin", error);
}

int arm(const uint8_t* rgb, const char* callsign, hnbtv_picture_quality quality)
{
    Tx tx(hnbtv_tx_create_for_picture(modelDirectory().c_str(), quality), hnbtv_tx_destroy);
    if (!tx) return 0;
    auto audio = std::make_shared<std::vector<float>>(hnbtv_picture_capacity(tx.get()));
    const int count = hnbtv_encode_picture(tx.get(), rgb, callsign, audio->data(), audio->size());
    if (count <= 0) return 0;
    audio->resize(count);
    std::lock_guard lock(exchange);
    pending = std::move(audio);
    sentPercent.store(0, std::memory_order_relaxed);
    return (count + HNBTV_RATE / 1000 - 1) / (HNBTV_RATE / 1000);
}

void clear()
{
    std::lock_guard lock(exchange);
    pending.reset();
    if (!sending) sentPercent.store(0, std::memory_order_relaxed);
}

void cancelTransmission()
{
    std::lock_guard lock(exchange);
    pending.reset();
    if (sending) abortSending.store(true, std::memory_order_release);
}

int transmitPercent() { return sentPercent.load(std::memory_order_relaxed); }
bool busy() { std::lock_guard lock(exchange); return pending || sending; }
std::shared_ptr<const hnbtv_image> picture() { std::lock_guard lock(exchange); return received; }

std::vector<std::shared_ptr<const hnbtv_image>> takeCompletedPictures()
{
    std::lock_guard lock(exchange);
    std::vector<std::shared_ptr<const hnbtv_image>> result;
    result.swap(completedPictures);
    return result;
}

IPipelineStep* transmit()
{
    Tx tx(hnbtv_tx_create(modelDirectory().c_str()), hnbtv_tx_destroy);
    if (!tx) return nullptr;
    hnbtv_tx_set_aux(tx.get(), RadioText::Link::next, &RadioText::modem);
    return new TransmitStep(std::move(tx));
}

IPipelineStep* receive(std::atomic<int>& sync, std::atomic<float>& snr, std::atomic<bool>& standardVoice,
    realtime_fp<std::atomic<int>*()> state)
{
    Rx voice(hnbtv_rx_create(nullptr, 0), hnbtv_rx_destroy);
    Rx image(hnbtv_rx_create(modelDirectory().c_str(), 1), hnbtv_rx_destroy);
    char modelFile[] = "";
    StandardRade rade(rade_open(modelFile, RADE_MODE_V2 | RADE_USE_C_DECODER | RADE_VERBOSE_0), rade_close);
    if (!voice || !image || !rade) return nullptr;
    hnbtv_rx_set_aux(voice.get(), RadioText::Link::receive, &RadioText::modem);
    return new ReceiveStep(std::move(voice), std::move(image), std::move(rade), sync, snr, standardVoice, state);
}
}
