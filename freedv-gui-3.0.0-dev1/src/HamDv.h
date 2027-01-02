#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class FreeDVReporter;

namespace HamDv
{
inline constexpr char Host[] = "hamdv.rfcake.com";
inline constexpr char Origin[] = "https://hamdv.rfcake.com/";
inline constexpr char ReportKey[] = "/Horizon/HamDv/ReportEnabled";

std::string_view band(uint64_t hz);
std::string_view modeFilter(std::string_view mode);
std::string mapUrl(uint64_t hz, std::string_view mode);

struct Spot
{
    std::string id;
    std::string callsign;
    std::string locator;
    std::string mode;
    std::string version;
    std::string message;
    uint64_t frequency = 0;
    uint64_t activityMilliseconds = 0;
    uint64_t connectedMilliseconds = 0;
    uint64_t lastTxMilliseconds = 0;
    bool transmitting = false;
    bool receiveOnly = false;
};

bool readSpots(std::string_view json, std::vector<Spot>& spots);

struct Station
{
    std::string callsign;
    std::string locator;
    std::string mode;
    bool rxOnly = false;
    bool operator==(const Station&) const = default;
};

class Reporter
{
public:
    explicit Reporter(std::string version = {}, std::string host = Host, bool tls = true);
    ~Reporter();
    void stop();
    void update(const Station& station, uint64_t frequency, bool tx, bool sync, float snr,
        const std::string& heard, std::chrono::steady_clock::time_point now);

private:
    std::string version_, host_;
    bool tls_;
    Station station_;
    std::unique_ptr<FreeDVReporter> client_;
    uint64_t sentFrequency_ = 0, pendingFrequency_ = 0;
    bool transmitting_ = false;
    bool reportedRx_ = false;
    std::string lastHeard_;
    std::chrono::steady_clock::time_point frequencyChanged_{}, lastRx_{}, resumeRx_{};
};
}
