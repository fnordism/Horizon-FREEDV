// SPDX-License-Identifier: LGPL-2.1-only
#pragma once
#include <chrono>
#include <string_view>

// UI-thread-only input state. A Bluetooth press never takes ownership of an
// already active transmission. A forced stop must not re-key a held button.
class BluetoothPttGate
{
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    static constexpr auto HeartbeatTimeout = std::chrono::seconds(2);
    static constexpr auto MaxHold = std::chrono::seconds(180);

    void message(std::string_view line, bool canStart, Time now)
    {
        if (line == "LOST" || line == "ERROR")
            lost();
        else if (line == "READY")
        {
            if (!ready_) { ready_ = true; heartbeat_ = now; }
        }
        else if (ready_ && line == "HEARTBEAT")
            heartbeat_ = now;
        else if (ready_ && line == "PRESS")
        {
            if (!pressed_)
            {
                pressed_ = true;
                if (!blocked_ && canStart)
                {
                    ownsTx_ = true;
                    txStart_ = now;
                }
            }
        }
        else if (ready_ && line == "RELEASE")
        {
            pressed_ = blocked_ = ownsTx_ = false;
        }
    }

    void lost()
    {
        blocked_ = blocked_ || pressed_;
        ready_ = pressed_ = ownsTx_ = false;
    }

    void forceStop()
    {
        blocked_ = blocked_ || pressed_;
        ownsTx_ = false;
    }

    // Returns true if the transport is unresponsive and should be restarted.
    bool expire(Time now)
    {
        if (ready_ && now - heartbeat_ >= HeartbeatTimeout)
        {
            lost();
            return true;
        }
        if (ownsTx_ && now - txStart_ >= MaxHold)
            forceStop();
        return false;
    }

    bool ready() const { return ready_; }
    bool wantsTx() const { return ownsTx_; }

private:
    bool ready_ = false;
    bool pressed_ = false;
    bool blocked_ = false;
    bool ownsTx_ = false;
    Time heartbeat_{};
    Time txStart_{};
};
