#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <string_view>

namespace RadioText
{
inline constexpr int MaxLength = 32;
inline constexpr int MaxCallsign = 9;
inline constexpr int MaxDrainMilliseconds = 27500;

struct Message
{
    std::array<char, MaxCallsign + 1> callsign{};
    std::array<char, MaxLength + 1> text{};
};

enum class State { Idle, Queued, Sending, Sent, Interrupted };

class Link
{
public:
    bool queue(std::string_view callsign, std::string_view text);
    void beginOver();
    void endOver();
    void clear();
    bool pending();
    State state();
    float transmitSymbol();
    void receiveSymbol(float symbol, bool end);
    bool take(Message& message);
    static float next(void* link) { return static_cast<Link*>(link)->transmitSymbol(); }
    static void receive(void* link, float symbol, int end)
    {
        static_cast<Link*>(link)->receiveSymbol(symbol, end != 0);
    }

private:
    static constexpr int MaxPacket = 2 + MaxCallsign + MaxLength + 2;
    std::mutex mutex_;
    State state_ = State::Idle;
    std::array<uint8_t, MaxPacket> tx_{}, rx_{};
    int txLength_ = 0;
    int txBit_ = 0;
    int warmup_ = 0;
    bool inOver_ = false;
    int rxByteCount_ = 0;
    int rxBitCount_ = 0;
    int rxLimit_ = 0;
    uint16_t rxCode_ = 0;
    uint32_t sync_ = 0;
    bool receiving_ = false;
    // Two completed messages allow the UI to drain without losing the first.
    std::array<Message, 2> ready_{};
    unsigned readyCount_ = 0;
    void resetRx();
};

extern Link modem;
}
