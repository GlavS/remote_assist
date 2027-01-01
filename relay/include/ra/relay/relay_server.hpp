#pragma once

#include "ra/relay/rate_limiter.hpp"
#include "ra/relay/session_registry.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/strand.hpp>
#if RA_ENABLE_TLS
#include <boost/asio/ssl/context.hpp>
#endif

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

namespace ra::relay {
    struct RelayConfig {
        std::string bindAddress{"127.0.0.1"};
        std::uint16_t port{0U};
        std::chrono::seconds handshakeTimeout{10};
        std::size_t maxPendingWriteFrames{256U};
        bool useTls{false};
        std::string tlsCertFile{};
        std::string tlsKeyFile{};
        std::size_t maxFailedHandshakesPerIp{10U};
        std::chrono::seconds failedHandshakeWindow{60};
        std::size_t maxIssuedTokensPerIp{20U};
        std::chrono::seconds tokenIssueWindow{60};
    };

    class RelaySession;

    class RelayServer {
    public:
        RelayServer(
            boost::asio::io_context &io,
            SessionRegistry &registry,
            RelayConfig config = {});

        void start();

        void stop();

        [[nodiscard]] std::uint16_t localPort() const noexcept;

    private:
        friend class RelaySession;

        void doAccept();

        void removeSession(SessionId id);

        [[nodiscard]] std::shared_ptr<RelaySession> findSession(SessionId id) const;

        void onSessionClosed(SessionId id, const std::string &token, std::optional<SessionId> peerId);

        boost::asio::io_context &io_;
        boost::asio::strand<boost::asio::io_context::executor_type> strand_;
        SessionRegistry &registry_;
        RelayConfig config_{};
        RateLimiter failedHandshakeLimiter_;
        RateLimiter tokenIssueLimiter_;
#if RA_ENABLE_TLS
        std::unique_ptr<boost::asio::ssl::context> sslContext_{};
#endif
        boost::asio::ip::tcp::acceptor acceptor_;
        SessionId nextSessionId_{1U};
        bool stopped_{false};
        std::unordered_map<SessionId, std::shared_ptr<RelaySession> > sessions_{};
    };
} // namespace ra::relay
