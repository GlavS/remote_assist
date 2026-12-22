#pragma once

#include "ra/relay/session_registry.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/strand.hpp>

#include <chrono>
#include <cstddef>
#include <memory>
#include <unordered_map>

namespace ra::relay {
    struct RelayConfig {
        std::string bindAddress{"127.0.0.1"};
        std::uint16_t port{0U};
        std::chrono::seconds handshakeTimeout{10};
        std::size_t maxPendingWriteFrames{64U};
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
        boost::asio::ip::tcp::acceptor acceptor_;
        SessionId nextSessionId_{1U};
        bool stopped_{false};
        std::unordered_map<SessionId, std::shared_ptr<RelaySession> > sessions_{};
    };
} // namespace ra::relay
