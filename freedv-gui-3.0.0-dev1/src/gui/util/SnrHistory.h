#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <optional>
#include <utility>

class SnrHistory
{
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto Window = std::chrono::seconds(30);
    struct Point { Clock::time_point time; std::optional<float> db; };

    bool Update(Clock::time_point now, float db)
    {
        const std::optional<float> value = std::isfinite(db) ? std::optional<float>(db) : std::nullopt;
        if (!points_.empty() && points_.back().db.has_value() == value.has_value() &&
            now - points_.back().time < std::chrono::milliseconds(200))
            return false;
        points_.push_back({now, value});
        while (points_.front().time < now - Window) points_.pop_front();
        return true;
    }

    void Clear() { points_.clear(); }
    const auto& Points() const { return points_; }
    std::optional<std::pair<float, float>> Range(Clock::time_point now) const
    {
        std::optional<std::pair<float, float>> range;
        for (const auto& point : points_)
        {
            if (!point.db || point.time < now - Window) continue;
            if (!range) range = {*point.db, *point.db};
            else
            {
                range->first = std::min(range->first, *point.db);
                range->second = std::max(range->second, *point.db);
            }
        }
        return range;
    }

private:
    std::deque<Point> points_;
};
