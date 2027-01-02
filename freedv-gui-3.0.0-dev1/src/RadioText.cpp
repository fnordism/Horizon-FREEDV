#include "RadioText.h"

#include <algorithm>
#include <cstddef>

namespace RadioText
{
namespace
{
constexpr uint32_t Sync = 0xD259A76Bu;
constexpr int SyncBits = 32;
constexpr int CodeBits = 12;
constexpr int AcquisitionFrames = 65;
constexpr uint8_t Format = 0x21;

bool printable(std::string_view text)
{
    return std::all_of(text.begin(), text.end(), [](unsigned char c) { return c >= 32 && c <= 126; });
}

uint16_t checksum(const uint8_t* data, int count)
{
    uint16_t crc = 0xffff;
    for (int i = 0; i < count; ++i)
    {
        crc ^= uint16_t(data[i]) << 8;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc & 0x8000) ? uint16_t((crc << 1) ^ 0x1021) : uint16_t(crc << 1);
    }
    return crc;
}

// Hamming(12,8): positions 1, 2, 4 and 8 carry parity bits.
constexpr bool parityPosition(int position) { return (position & (position - 1)) == 0; }

uint16_t protect(uint8_t data)
{
    uint16_t code = 0;
    int parity = 0;
    for (int pos = 1; pos <= CodeBits; ++pos)
    {
        if (parityPosition(pos)) continue;
        if (data & 1)
        {
            code |= uint16_t(1u << (pos - 1));
            parity ^= pos;
        }
        data >>= 1;
    }
    for (int pos = 1; pos <= 8; pos *= 2)
        if (parity & pos) code |= uint16_t(1u << (pos - 1));
    return code;
}

uint8_t recover(uint16_t code)
{
    int error = 0;
    for (int pos = 1; pos <= CodeBits; ++pos)
        if (code & (1u << (pos - 1))) error ^= pos;
    if (error > 0 && error <= CodeBits) code ^= uint16_t(1u << (error - 1));

    uint8_t data = 0;
    for (int pos = CodeBits; pos >= 1; --pos)
        if (!parityPosition(pos)) data = uint8_t((data << 1) | ((code >> (pos - 1)) & 1));
    return data;
}
}

Link modem;

bool Link::queue(std::string_view callsign, std::string_view text)
{
    if (callsign.size() > MaxCallsign || text.empty() || text.size() > MaxLength ||
        !printable(callsign) || !printable(text))
        return false;
    std::lock_guard lock(mutex_);
    if (state_ == State::Queued || state_ == State::Sending) return false;
    tx_[0] = Format;
    // The call occupies a fixed slot. A space-padded, empty slot still allows
    // stations with reporting disabled to exchange text.
    tx_[1] = static_cast<uint8_t>(text.size());
    std::fill_n(tx_.begin() + 2, MaxCallsign, uint8_t(' '));
    std::copy(callsign.begin(), callsign.end(), tx_.begin() + 2);
    std::copy(text.begin(), text.end(), tx_.begin() + 2 + MaxCallsign);
    const int payload = 2 + MaxCallsign + static_cast<int>(text.size());
    const auto crc = checksum(tx_.data(), payload);
    tx_[payload] = static_cast<uint8_t>(crc >> 8);
    tx_[payload + 1] = static_cast<uint8_t>(crc);
    txLength_ = payload + 2;
    txBit_ = 0;
    state_ = State::Queued;
    return true;
}

void Link::beginOver()
{
    std::lock_guard lock(mutex_);
    inOver_ = true;
    warmup_ = AcquisitionFrames;
}

void Link::endOver()
{
    std::lock_guard lock(mutex_);
    inOver_ = false;
    if (state_ == State::Sending) state_ = State::Interrupted;
}

void Link::clear()
{
    std::lock_guard lock(mutex_);
    state_ = State::Idle;
    inOver_ = false;
    warmup_ = 0;
    readyCount_ = 0;
    resetRx();
}

bool Link::pending()
{
    std::lock_guard lock(mutex_);
    return state_ == State::Queued || state_ == State::Sending;
}

State Link::state()
{
    std::lock_guard lock(mutex_);
    return state_;
}

float Link::transmitSymbol()
{
    std::lock_guard lock(mutex_);
    if (!inOver_) return 1.0f;
    if (warmup_ > 0)
    {
        --warmup_;
        return 1.0f;
    }
    if (state_ != State::Queued && state_ != State::Sending) return 1.0f;
    state_ = State::Sending;
    const int index = txBit_++;
    if (index < SyncBits) return ((Sync >> (SyncBits - 1 - index)) & 1u) ? 1.0f : -1.0f;
    const int bit = index - SyncBits;
    const bool one = (protect(tx_[bit / CodeBits]) >> (bit % CodeBits)) & 1u;
    if (bit + 1 == txLength_ * CodeBits) state_ = State::Sent;
    return one ? 1.0f : -1.0f;
}

void Link::resetRx()
{
    receiving_ = false;
    sync_ = 0;
    rxCode_ = 0;
    rxByteCount_ = 0;
    rxBitCount_ = 0;
    rxLimit_ = 0;
}

void Link::receiveSymbol(float symbol, bool end)
{
    std::lock_guard lock(mutex_);
    if (end)
    {
        resetRx();
        return;
    }

    const bool bit = symbol >= 0;
    if (!receiving_)
    {
        sync_ = (sync_ << 1) | uint32_t(bit);
        if (sync_ == Sync) receiving_ = true;
        return;
    }
    if (bit) rxCode_ |= uint16_t(1u << rxBitCount_);
    if (++rxBitCount_ < CodeBits) return;

    rx_[rxByteCount_++] = recover(rxCode_);
    rxCode_ = 0;
    rxBitCount_ = 0;
    if (rxByteCount_ == 1 && rx_[0] != Format)
    {
        resetRx();
        return;
    }
    if (rxByteCount_ == 2)
    {
        if (rx_[1] < 1 || rx_[1] > MaxLength)
        {
            resetRx();
            return;
        }
        rxLimit_ = 2 + MaxCallsign + rx_[1] + 2;
    }
    if (rxByteCount_ != rxLimit_) return;

    const int payload = rxLimit_ - 2;
    const auto crc = uint16_t((rx_[payload] << 8) | rx_[payload + 1]);
    std::string_view call(reinterpret_cast<const char*>(rx_.data() + 2), MaxCallsign);
    if (const auto last = call.find_last_not_of(' '); last == std::string_view::npos)
        call = {};
    else
        call = call.substr(0, last + 1);
    const std::string_view text(reinterpret_cast<const char*>(rx_.data() + 2 + MaxCallsign), rx_[1]);
    if (crc == checksum(rx_.data(), payload) && printable(call) && printable(text))
    {
        if (readyCount_ == ready_.size())
        {
            ready_[0] = ready_[1];
            --readyCount_;
        }
        auto& message = ready_[readyCount_++];
        message = {};
        std::copy(call.begin(), call.end(), message.callsign.begin());
        std::copy(text.begin(), text.end(), message.text.begin());
    }
    resetRx();
}

bool Link::take(Message& message)
{
    std::lock_guard lock(mutex_);
    if (!readyCount_) return false;
    message = ready_[0];
    if (--readyCount_) ready_[0] = ready_[1];
    return true;
}
}
