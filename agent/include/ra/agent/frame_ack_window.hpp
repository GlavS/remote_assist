#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>

namespace ra::agent {
    class FrameAckWindow {
    public:
        static constexpr std::size_t kDefaultMaxInFlight = 6U;
        static constexpr std::uint64_t kNoncePrefix = 0x524141434B000000ULL;
        static constexpr std::uint64_t kNonceMask = 0xFFFFFFFFFF000000ULL;

        explicit FrameAckWindow(
            std::size_t maxInFlight = kDefaultMaxInFlight) noexcept
            : maxInFlight_(maxInFlight) {
        }

        [[nodiscard]] bool canSend() const noexcept {
            return unacked_.size() < maxInFlight_;
        }

        [[nodiscard]] std::size_t inFlight() const noexcept {
            return unacked_.size();
        }

        [[nodiscard]] std::uint64_t nextNonce() {
            const std::uint64_t seq = (++nextSeq_) & 0x00FFFFFFULL;
            const std::uint64_t nonce = kNoncePrefix | seq;
            unacked_.push_back(nonce);
            return nonce;
        }

        [[nodiscard]] bool onPong(std::uint64_t nonce) {
            if ((nonce & kNonceMask) != kNoncePrefix) {
                return false;
            }
            const auto it = std::find(unacked_.begin(), unacked_.end(), nonce);
            if (it == unacked_.end()) {
                return false;
            }
            unacked_.erase(unacked_.begin(), it + 1);
            return true;
        }

        void reset() noexcept {
            unacked_.clear();
        }

    private:
        std::size_t maxInFlight_{kDefaultMaxInFlight};
        std::uint64_t nextSeq_{0ULL};
        std::deque<std::uint64_t> unacked_{};
    };
} // namespace ra::agent
