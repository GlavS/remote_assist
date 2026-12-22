#pragma once

#include "ra/proto/messages.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>

namespace ra::relay {

    using SessionId = std::uint64_t;
    using Clock = std::chrono::steady_clock;

    enum class AttachStatus : std::uint8_t {
        Attached,
        TokenNotFound,
        TokenExpired,
        RoleAlreadyConnected,
        SessionClosed
    };

    struct AttachResult {
        AttachStatus status{AttachStatus::TokenNotFound};
        std::optional<SessionId> peerSessionId{};
    };

    class SessionRegistry {
    public:
        using TokenGenerator = std::function<std::string()>;

        explicit SessionRegistry(
            std::chrono::seconds pairingTtl = std::chrono::seconds{180},
            TokenGenerator tokenGenerator = {});

        [[nodiscard]] std::string issueToken(Clock::time_point now = Clock::now());

        [[nodiscard]] AttachResult attach(
            const std::string& token,
            proto::ClientRole role,
            SessionId sessionId,
            Clock::time_point now = Clock::now());

        [[nodiscard]] std::optional<SessionId> closeByToken(const std::string& token);

        std::size_t purgeExpired(Clock::time_point now = Clock::now());

        [[nodiscard]] std::size_t activeEntryCount() const noexcept;

        [[nodiscard]] static std::string generateDefaultToken();

    private:
        enum class EntryState : std::uint8_t {
            Created,
            AgentConnected,
            ViewerConnected,
            Paired,
            Closed
        };

        struct Entry {
            Clock::time_point expiresAt{};
            EntryState state{EntryState::Created};
            std::optional<SessionId> agentSessionId{};
            std::optional<SessionId> viewerSessionId{};
        };

        std::chrono::seconds pairingTtl_{180};
        TokenGenerator tokenGenerator_{};
        std::unordered_map<std::string, Entry> entries_{};
    };

} // namespace ra::relay
