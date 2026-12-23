#pragma once

#include <chrono>
#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>

namespace ra::relay {
    using RateClock = std::chrono::steady_clock;

    class RateLimiter {
    public:
        RateLimiter(
            std::size_t maxEvents,
            std::chrono::seconds window,
            std::size_t maxTrackedKeys = 16384U);

        // Записывает событие и возвращает true, если лимит не превышен.
        [[nodiscard]] bool allow(
            const std::string &key,
            RateClock::time_point now = RateClock::now());

        // Проверяет, не исчерпан ли лимит прямо сейчас, не добавляя новое событие.
        [[nodiscard]] bool isBlocked(
            const std::string &key,
            RateClock::time_point now = RateClock::now());

        // Регистрирует неудачную попытку (например, неверный токен handshake).
        void recordEvent(
            const std::string &key,
            RateClock::time_point now = RateClock::now());

        std::size_t purgeExpired(RateClock::time_point now = RateClock::now());

        [[nodiscard]] std::size_t trackedKeyCount() const;

    private:
        void pruneDeque(std::deque<RateClock::time_point> &timestamps,
                        RateClock::time_point now) const;

        void purgeExpiredUnlocked(RateClock::time_point now);

        std::size_t maxEvents_{1U};
        std::chrono::seconds window_{60};
        std::size_t maxTrackedKeys_{16384U};
        mutable std::mutex mutex_{};
        std::unordered_map<std::string, std::deque<RateClock::time_point> > buckets_{};
        RateClock::time_point lastSweep_{};
    };
} // namespace ra::relay
