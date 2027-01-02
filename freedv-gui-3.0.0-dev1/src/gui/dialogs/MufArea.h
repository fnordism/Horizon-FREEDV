#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <optional>
#include <vector>

namespace MufArea
{
struct Crossing
{
    double longitude;
    double mhz;
    bool higherToEast;
};

// KC2G publishes directed isolines. The higher values lie to their left.
// A horizontal slice retains the bounds from both sides of each interval.
template<class Lines>
std::vector<Crossing> Slice(const Lines& lines, double latitude, bool vertical = false)
{
    std::vector<Crossing> result;
    for (const auto& line : lines)
        for (size_t i = 1; i < line.coordinates.size(); ++i)
        {
            auto [x1, y1] = line.coordinates[i - 1];
            auto [x2, y2] = line.coordinates[i];
            if (std::abs(x2 - x1) > 180) continue;
            if (vertical)
            {
                // Rotate, preserving the winding and higher-on-left rule.
                std::swap(x1, y1);
                std::swap(x2, y2);
                y1 = -y1;
                y2 = -y2;
            }
            if ((y1 > latitude) == (y2 > latitude)) continue;
            result.push_back({x1 + (x2 - x1) * (latitude - y1) / (y2 - y1), line.mhz, y2 < y1});
        }
    std::sort(result.begin(), result.end(), [](const Crossing& a, const Crossing& b) {
        return a.longitude < b.longitude;
    });
    return result;
}

class Scan
{
public:
    explicit Scan(const std::vector<Crossing>& crossings) : crossings_(crossings)
    {
        for (const auto& crossing : crossings_)
            sides_.try_emplace(crossing.mhz, !crossing.higherToEast);
    }

    std::optional<double> At(double longitude)
    {
        while (next_ < crossings_.size() && crossings_[next_].longitude <= longitude)
        {
            const auto& crossing = crossings_[next_++];
            sides_.at(crossing.mhz) = crossing.higherToEast;
        }
        std::optional<double> lower, upper;
        for (const auto& [level, higher] : sides_)
        {
            if (higher) lower = level;
            else if (!upper) upper = level;
        }
        if (!lower || (upper && *upper < *lower)) return {};
        if (!upper) return lower;

        if (next_ > 0 && next_ < crossings_.size())
        {
            const auto& west = crossings_[next_ - 1];
            const auto& east = crossings_[next_];
            if (west.mhz != east.mhz && east.longitude > west.longitude)
                return std::clamp(std::lerp(west.mhz, east.mhz,
                    (longitude - west.longitude) / (east.longitude - west.longitude)), *lower, *upper);
        }
        return std::midpoint(*lower, *upper);
    }

private:
    const std::vector<Crossing>& crossings_;
    std::map<double, bool> sides_;
    size_t next_ = 0;
};
}
