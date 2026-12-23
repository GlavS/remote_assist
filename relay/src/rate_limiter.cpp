#include "ra/relay/rate_limiter.hpp"

#include <algorithm>

namespace ra::relay {
    RateLimiter::RateLimiter(
        std::size_t maxEvents,
        std::chrono::seconds window,
        std::size_t maxTrackedKeys)
        : maxEvents_(std::max<std::size_t>(maxEvents, 1U)),
          window_(std::max(window, std::chrono::seconds{1})),
          maxTrackedKeys_(std::max<std::size_t>(maxTrackedKeys, 1U)) {
    }

    void RateLimiter::pruneDeque(
        std::deque<RateClock::time_point> &timestamps,
        RateClock::time_point now) const {
        while (!timestamps.empty() && (now - timestamps.front()) >= window_) {
            timestamps.pop_front();
        }
    }

    void RateLimiter::purgeExpiredUnlocked(RateClock::time_point now) {
        for (auto it = buckets_.begin(); it != buckets_.end();) {
            pruneDeque(it->second, now);
            if (it->second.empty()) {
                it = buckets_.erase(it);
            } else {
                ++it;
            }
        }
        lastSweep_ = now;
    }

    bool RateLimiter::allow(const std::string &key, RateClock::time_point now) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (buckets_.size() >= maxTrackedKeys_ || (now - lastSweep_) >= window_) {
            purgeExpiredUnlocked(now);
        }

        auto &dq = buckets_[key];
        pruneDeque(dq, now);
        if (dq.size() >= maxEvents_) {
            return false;
        }
        dq.push_back(now);
        return true;
    }

    bool RateLimiter::isBlocked(const std::string &key, RateClock::time_point now) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = buckets_.find(key);
        if (it == buckets_.end()) {
            return false;
        }
        pruneDeque(it->second, now);
        if (it->second.empty()) {
            buckets_.erase(it);
            return false;
        }
        return it->second.size() >= maxEvents_;
    }

    void RateLimiter::recordEvent(const std::string &key, RateClock::time_point now) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (buckets_.size() >= maxTrackedKeys_ || (now - lastSweep_) >= window_) {
            purgeExpiredUnlocked(now);
        }
        auto &dq = buckets_[key];
        pruneDeque(dq, now);
        if (dq.size() <= maxEvents_) {
            dq.push_back(now);
        }
    }

    std::size_t RateLimiter::purgeExpired(RateClock::time_point now) {
        std::lock_guard<std::mutex> lock(mutex_);
        const std::size_t before = buckets_.size();
        purgeExpiredUnlocked(now);
        return before - buckets_.size();
    }

    std::size_t RateLimiter::trackedKeyCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return buckets_.size();
    }
} // namespace ra::relay
