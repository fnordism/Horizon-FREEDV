#include "HamDv.h"
#include "NeuralModem.h"
#include "defines.h"
#include "reporting/FreeDVReporter.h"
#include "yyjson.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <utility>

namespace HamDv
{
std::string_view band(uint64_t hz)
{
    // Match the frequency ranges accepted by the public map.
    struct Band { std::string_view name; uint64_t low, high; };
    constexpr Band ranges[] = {
        {"160m", 1800000, 2000000}, {"80m", 3500000, 4000000},
        {"60m", 5200000, 5500000}, {"40m", 7000000, 7300000},
        {"20m", 14000000, 14350000}, {"17m", 18068000, 18168000},
        {"15m", 21000000, 21450000}, {"12m", 24890000, 24990000},
        {"10m", 28000000, 29700000}, {"6m", 50000000, 54000000},
        {"2m", 144000000, 148000000}, {"70cm", 420000000, 450000000}
    };
    if (!hz) return {};
    for (const auto& range : ranges)
        if (range.low <= hz && hz <= range.high) return range.name;
    return "other";
}

std::string_view modeFilter(std::string_view mode)
{
    if (mode == NeuralModem::NoraV1 || mode == NeuralModem::NoraV2) return "nora";
    if (mode == NeuralModem::Mondrian) return "mondrian";
    if (mode == NeuralModem::PaceV1) return "pace";
    if (mode == NeuralModem::Escher) return "escher";
    return {};
}

std::string mapUrl(uint64_t hz, std::string_view mode)
{
    const auto bandKey = band(hz);
    std::string url = Origin;
    if (!bandKey.empty())
        url += std::string("?band=") + std::string(bandKey);
    if (const auto filter = modeFilter(mode); !filter.empty())
        url += std::string(bandKey.empty() ? "?mode=" : "&mode=") + std::string(filter);
    return url;
}

bool readSpots(std::string_view json, std::vector<Spot>& spots)
{
    constexpr size_t limit = 4 * 1024 * 1024;
    if (json.empty() || json.size() > limit) return false;
    const std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)> doc(
        yyjson_read(json.data(), json.size(), 0), yyjson_doc_free);
    auto* root = yyjson_doc_get_root(doc.get());
    auto* stations = yyjson_obj_get(root, "stations");
    if (!yyjson_is_arr(stations)) return false;
    const auto field = [](yyjson_val* station, const char* name) {
        const auto* value = yyjson_get_str(yyjson_obj_get(station, name));
        return value ? std::string(value) : std::string{};
    };
    const auto upper = [](std::string& text) {
        std::transform(text.begin(), text.end(), text.begin(),
            [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
    };
    std::vector<Spot> parsed;
    size_t index, count;
    yyjson_val* station;
    yyjson_arr_foreach(stations, index, count, station)
    {
        Spot spot;
        auto* id = yyjson_obj_get(station, "id");
        spot.id = yyjson_is_uint(id) ? std::to_string(yyjson_get_uint(id)) : field(station, "id");
        spot.mode = field(station, "mode");
        upper(spot.mode);
        if (spot.mode == "NORA") spot.mode = NeuralModem::NoraV1;
        if (spot.mode == "MONDRIAN1") spot.mode = NeuralModem::Mondrian;
        if (modeFilter(spot.mode).empty()) continue;
        spot.callsign = field(station, "call");
        spot.locator = field(station, "grid");
        if (spot.callsign.empty() || spot.callsign.size() > 16) continue;
        if (spot.locator.size() != 4 && spot.locator.size() != 6) spot.locator.clear();
        spot.version = field(station, "ver").substr(0, 120);
        spot.message = field(station, "msg").substr(0, 256);
        spot.frequency = yyjson_get_uint(yyjson_obj_get(station, "freq"));
        if (spot.frequency > 300000000000ULL) continue;
        spot.activityMilliseconds = yyjson_get_uint(yyjson_obj_get(station, "act"));
        spot.connectedMilliseconds = yyjson_get_uint(yyjson_obj_get(station, "conn"));
        spot.lastTxMilliseconds = yyjson_get_uint(yyjson_obj_get(station, "lastTx"));
        auto* transmitting = yyjson_obj_get(station, "tx");
        spot.transmitting = yyjson_get_bool(transmitting) || yyjson_get_int(transmitting) == 1;
        spot.receiveOnly = yyjson_get_bool(yyjson_obj_get(station, "rxo"));
        upper(spot.callsign);
        upper(spot.locator);
        parsed.push_back(std::move(spot));
    }
    spots = std::move(parsed);
    return true;
}

Reporter::Reporter(std::string version, std::string host, bool tls)
    : version_(version.empty() ? "Horizon FREEDV " HORIZON_DISPLAY_VERSION : std::move(version)),
      host_(std::move(host)), tls_(tls)
{
}

Reporter::~Reporter() = default;

void Reporter::stop()
{
    client_.reset();
}

void Reporter::update(const Station& station, uint64_t frequency, bool tx, bool sync, float snr,
    const std::string& heard, std::chrono::steady_clock::time_point now)
{
    using namespace std::chrono_literals;
    const auto& id = station.locator;
    const bool validLocator = (id.size() == 4 || id.size() == 6) &&
        id[0] >= 'A' && id[0] <= 'R' && id[1] >= 'A' && id[1] <= 'R' &&
        id[2] >= '0' && id[2] <= '9' && id[3] >= '0' && id[3] <= '9' &&
        (id.size() == 4 || (id[4] >= 'A' && id[4] <= 'X' && id[5] >= 'A' && id[5] <= 'X'));
    if (!frequency || station.callsign.empty() || !validLocator || modeFilter(station.mode).empty())
    {
        stop();
        return;
    }
    tx = tx && !station.rxOnly;
    if (!client_ || station_ != station)
    {
        stop();
        station_ = station;
        client_ = std::make_unique<FreeDVReporter>(host_, station.callsign, station.locator, version_,
            station.rxOnly, true, tls_);
        if (station.mode != NeuralModem::Escher) client_->sidebandChange(IReporter::Sideband::USB);
        client_->publishDigitalStation(frequency, station.mode, false);
        client_->connect();
        sentFrequency_ = pendingFrequency_ = frequency;
        frequencyChanged_ = now;
        transmitting_ = false;
        reportedRx_ = false;
        lastHeard_.clear();
        resumeRx_ = now;
        return;
    }
    if (!client_->connectedForReporting())
    {
        reportedRx_ = false;
        return;
    }
    if (frequency != pendingFrequency_)
    {
        pendingFrequency_ = frequency;
        frequencyChanged_ = now;
    }
    if (pendingFrequency_ != sentFrequency_ && (tx || now - frequencyChanged_ >= 500ms))
    {
        client_->freqChange(pendingFrequency_);
        sentFrequency_ = pendingFrequency_;
        reportedRx_ = false;
    }
    if (tx != transmitting_)
    {
        client_->transmit(station.mode, tx);
        transmitting_ = tx;
        if (!tx) resumeRx_ = now + 2s;
    }
    if (tx || !sync || frequency != sentFrequency_ || now < resumeRx_)
    {
        reportedRx_ = false;
        return;
    }
    // Escher reports C/N0 in dB-Hz. HamDV wants SNR referenced to 3 kHz.
    if (!std::isfinite(snr)) return;
    const double snr3k = static_cast<double>(snr) - (station.mode == NeuralModem::Escher ? NeuralModem::EscherNoiseBandwidthDb : 0.0);
    const bool newCall = !heard.empty() && heard != lastHeard_;
    const bool urgent = (newCall && now - lastRx_ >= 200ms);
    const std::string reportCall = reportedRx_ ? heard : std::string{};
    if ((!reportedRx_ || urgent || now - lastRx_ >= 2s) &&
        client_->addDigitalReceiveRecord(reportCall, station.mode, std::clamp(snr3k, -127.0, 127.0)))
    {
        reportedRx_ = true;
        lastHeard_ = reportCall;
        lastRx_ = now;
    }
}
}
