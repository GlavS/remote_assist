#include "ra/relay/session_registry.hpp"

#include <random>
#include <utility>

namespace ra::relay {
    namespace {
        std::uint32_t uniformDigit(std::random_device &rd) {
            // Rejection sampling устраняет modulo bias (аналог SecureRandom.nextInt(10)).
            constexpr std::uint32_t kBound = 10U;
            constexpr std::uint32_t kLimit =
                    (std::random_device::max() - std::random_device::min()) -
                    ((std::random_device::max() - std::random_device::min() + 1U) % kBound);

            for (;;) {
                const std::uint32_t raw = rd() - std::random_device::min();
                if (raw <= kLimit) {
                    return raw % kBound;
                }
            }
        }
    } // namespace

    SessionRegistry::SessionRegistry(
        std::chrono::seconds pairingTtl,
        TokenGenerator tokenGenerator)
        : pairingTtl_(pairingTtl),
          tokenGenerator_(tokenGenerator
                              ? std::move(tokenGenerator)
                              : TokenGenerator{&SessionRegistry::generateDefaultToken}) {
    }

    std::string SessionRegistry::generateDefaultToken() {
        std::random_device rd;
        std::string token;
        token.reserve(11U);

        for (std::size_t i = 0U; i < 9U; ++i) {
            if (i == 3U || i == 6U) {
                token.push_back('-');
            }
            const auto digit = static_cast<char>('0' + static_cast<char>(uniformDigit(rd)));
            token.push_back(digit);
        }
        return token;
    }

    std::string SessionRegistry::issueToken(Clock::time_point now) {
        purgeExpired(now);

        for (std::size_t attempt = 0U; attempt < 16U; ++attempt) {
            std::string token = tokenGenerator_();
            if (token.empty() || token.size() > proto::kMaxTokenLength) {
                continue;
            }
            if (entries_.contains(token)) {
                continue;
            }

            Entry entry{};
            entry.expiresAt = now + pairingTtl_;
            entry.state = EntryState::Created;
            entries_.emplace(token, entry);
            return token;
        }

        return {};
    }

    AttachResult SessionRegistry::attach(
        const std::string &token,
        proto::ClientRole role,
        SessionId sessionId,
        Clock::time_point now) {
        const auto it = entries_.find(token);
        if (it == entries_.end()) {
            return AttachResult{AttachStatus::TokenNotFound, std::nullopt};
        }

        Entry &entry = it->second;
        if (entry.state == EntryState::Closed) {
            entries_.erase(it);
            return AttachResult{AttachStatus::SessionClosed, std::nullopt};
        }

        if (entry.state != EntryState::Paired && now >= entry.expiresAt) {
            entries_.erase(it);
            return AttachResult{AttachStatus::TokenExpired, std::nullopt};
        }

        if (role == proto::ClientRole::Agent) {
            if (entry.agentSessionId.has_value()) {
                return AttachResult{AttachStatus::RoleAlreadyConnected, std::nullopt};
            }
            entry.agentSessionId = sessionId;
            entry.state = entry.viewerSessionId.has_value()
                              ? EntryState::Paired
                              : EntryState::AgentConnected;
            return AttachResult{AttachStatus::Attached, entry.viewerSessionId};
        }

        if (entry.viewerSessionId.has_value()) {
            return AttachResult{AttachStatus::RoleAlreadyConnected, std::nullopt};
        }
        entry.viewerSessionId = sessionId;
        entry.state = entry.agentSessionId.has_value()
                          ? EntryState::Paired
                          : EntryState::ViewerConnected;
        return AttachResult{AttachStatus::Attached, entry.agentSessionId};
    }

    std::optional<SessionId> SessionRegistry::closeByToken(const std::string &token) {
        const auto it = entries_.find(token);
        if (it == entries_.end()) {
            return std::nullopt;
        }

        const Entry entry = it->second;
        entries_.erase(it);

        if (entry.agentSessionId.has_value() && entry.viewerSessionId.has_value()) {
            return entry.agentSessionId;
        }
        return std::nullopt;
    }

    std::size_t SessionRegistry::purgeExpired(Clock::time_point now) {
        std::size_t removed = 0U;
        for (auto it = entries_.begin(); it != entries_.end();) {
            const Entry &entry = it->second;
            const bool isUnpairedAndExpired =
                    entry.state != EntryState::Paired && now >= entry.expiresAt;
            if (entry.state == EntryState::Closed || isUnpairedAndExpired) {
                it = entries_.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
        return removed;
    }

    std::size_t SessionRegistry::activeEntryCount() const noexcept {
        return entries_.size();
    }
} // namespace ra::relay
