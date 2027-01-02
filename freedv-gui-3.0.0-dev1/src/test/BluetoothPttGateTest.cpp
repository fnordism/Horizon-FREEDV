// SPDX-License-Identifier: LGPL-2.1-only
#include "../rig_control/BluetoothPttGate.h"
#include <iostream>
#include <cstdlib>

using namespace std::chrono_literals;
static void check(bool result, const char* message)
{
    if (!result)
    {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
    std::cout << "PASS: " << message << '\n';
}

int main()
{
    auto t = BluetoothPttGate::Time{};
    BluetoothPttGate gate;
    gate.message("PRESS", true, t);
    check(!gate.wantsTx(), "No TX before GATT subscription");
    gate.message("READY", true, t);
    gate.message("PRESS", true, t);
    check(gate.wantsTx(), "Press requests TX");
    gate.message("PRESS", true, t + 10ms);
    check(gate.wantsTx(), "Duplicate press does not toggle");
    gate.message("RELEASE", true, t + 20ms);
    check(!gate.wantsTx(), "Release returns to RX");
    gate.message("PRESS", false, t + 30ms);
    gate.message("PRESS", true, t + 40ms);
    check(!gate.wantsTx(), "Press during other TX or disabled modem is ignored until release");
    gate.message("RELEASE", true, t + 50ms);
    gate.message("PRESS", true, t + 60ms);
    check(gate.wantsTx(), "Next fresh press can start TX");
    gate.forceStop();
    gate.message("PRESS", true, t + 70ms);
    check(!gate.wantsTx(), "Forced stop blocks held press");
    gate.message("RELEASE", true, t + 80ms);
    gate.message("PRESS", true, t + 90ms);
    gate.message("LOST", true, t + 100ms);
    check(!gate.wantsTx() && !gate.ready(), "Disconnect immediately releases BLE-owned TX");
    gate.message("READY", true, t + 110ms);
    gate.message("PRESS", true, t + 120ms);
    check(!gate.wantsTx(), "Reconnect while previously held cannot re-key");
    gate.message("RELEASE", true, t + 130ms);
    gate.message("PRESS", true, t + 140ms);
    check(gate.wantsTx(), "Release re-arms after reconnect");
    gate.message("HEARTBEAT", true, t + 1s);
    check(!gate.expire(t + 2s), "Fresh heartbeat keeps transport healthy");
    check(gate.expire(t + 3s) && !gate.wantsTx(), "Missed heartbeat forces RX and transport restart");

    gate = BluetoothPttGate{};
    gate.message("READY", true, t);
    gate.message("PRESS", true, t);
    for (int i = 1; i <= 180; ++i)
    {
        const auto now = t + std::chrono::seconds(i);
        gate.message("HEARTBEAT", true, now);
        gate.expire(now);
    }
    check(!gate.wantsTx() && gate.ready(), "Independent 180-second maximum BLE hold");
    gate.message("PRESS", true, t + 180s);
    check(!gate.wantsTx(), "Maximum hold cannot be bypassed by duplicate press");
    gate.message("RELEASE", true, t + 180s);
    gate.message("PRESS", true, t + 180s);
    check(gate.wantsTx(), "Fresh press after maximum hold works");
    gate.message("RELEASE", true, t + 180s);
    gate.message("PRESS", true, t + 180s);
    gate.message("RELEASE", true, t + 180s);
    check(!gate.wantsTx(), "Complete tap in one UI poll does not leave PTT on");
    gate.message("UNKNOWN", true, t + 180s);
    check(!gate.wantsTx(), "Unknown input cannot key radio");
    return 0;
}
