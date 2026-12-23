#pragma once

#include "ra/relay/rate_limiter.hpp"
#include "ra/relay/session_registry.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <chrono>
#include <cstdint>
#include <string>

namespace ra::relay {
    class TokenHttpServer {
    public:
        TokenHttpServer(
            boost::asio::io_context &io,
            SessionRegistry &registry,
            const std::string &bindAddress = "127.0.0.1",
            std::uint16_t port = 0U);

        void start();

        void stop();

        [[nodiscard]] std::uint16_t localPort() const noexcept;

    private:
        void doAccept();

        boost::asio::io_context &io_;
        SessionRegistry &registry_;
        RateLimiter tokenLimiter_{20U, std::chrono::seconds{60}};
        boost::asio::ip::tcp::acceptor acceptor_;
        bool stopped_{false};
    };
} // namespace ra::relay
