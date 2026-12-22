#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"
#include "ra/relay/relay_server.hpp"
#include "ra/relay/session_registry.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <boost/system/error_code.hpp>

#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <span>
#include <string>
#include <thread>
#include <vector>
#include <variant>

namespace {
    using ra::proto::ClientRole;
    using ra::proto::DecodeFrameResult;
    using ra::proto::DecodeFrameStatus;
    using ra::proto::HandshakeMessage;
    using ra::proto::MessageType;
    using ra::proto::PingMessage;
    using ra::proto::PongMessage;
    using ra::proto::ProtocolError;
    using ra::proto::ProtocolMessage;
    using ra::relay::AttachStatus;
    using ra::relay::Clock;
    using ra::relay::RelayConfig;
    using ra::relay::RelayServer;
    using ra::relay::SessionRegistry;

    std::vector<std::uint8_t> buildWireFrame(const ProtocolMessage &msg) {
        std::vector<std::uint8_t> wire;
        const ProtocolError serErr = ra::proto::serializeMessage(msg, wire);
        assert(serErr == ProtocolError::None);
        return wire;
    }

    std::vector<std::uint8_t> readSingleFrame(boost::asio::ip::tcp::socket &sock) {
        std::vector<std::uint8_t> buf;
        std::uint8_t byte = 0U;
        for (;;) {
            const std::size_t n = boost::asio::read(sock, boost::asio::buffer(&byte, 1U));
            assert(n == 1U);
            buf.push_back(byte);

            const DecodeFrameResult res =
                    ra::proto::tryDecodeFrame(std::span<const std::uint8_t>(buf));
            if (res.status == DecodeFrameStatus::Ok) {
                return buf;
            }
            assert(res.status == DecodeFrameStatus::NeedMoreData);
        }
    }

    void testRegistryLifecycle() {
        const auto base = Clock::now();
        SessionRegistry registry(
            std::chrono::seconds{180},
            []() { return std::string{"111-222-333"}; });

        const std::string token = registry.issueToken(base);
        assert(token == "111-222-333");

        // Viewer подключается раньше Agent — допустимо.
        const auto viewerFirst = registry.attach(token, ClientRole::Viewer, 10U, base);
        assert(viewerFirst.status == AttachStatus::Attached);
        assert(!viewerFirst.peerSessionId.has_value());

        // Повторный Viewer на тот же токен отклонён.
        const auto dupViewer = registry.attach(token, ClientRole::Viewer, 11U, base);
        assert(dupViewer.status == AttachStatus::RoleAlreadyConnected);

        // Agent спаривается с Viewer.
        const auto agentSecond = registry.attach(token, ClientRole::Agent, 20U, base);
        assert(agentSecond.status == AttachStatus::Attached);
        assert(agentSecond.peerSessionId.has_value());
        assert(*agentSecond.peerSessionId == 10U);

        // Закрытие немедленно удаляет токен.
        (void) registry.closeByToken(token);
        assert(registry.activeEntryCount() == 0U);
        const auto reuse = registry.attach(token, ClientRole::Agent, 30U, base);
        assert(reuse.status == AttachStatus::TokenNotFound);
    }

    void testRegistryExpiration() {
        const auto base = Clock::now();
        SessionRegistry registry(
            std::chrono::seconds{5},
            []() { return std::string{"999-888-777"}; });

        const std::string token = registry.issueToken(base);
        const auto expired =
                registry.attach(token, ClientRole::Agent, 1U, base + std::chrono::seconds{6});
        assert(expired.status == AttachStatus::TokenExpired);
        assert(registry.activeEntryCount() == 0U);
    }

    void testRelayEndToEnd() {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});
        const std::string token = registry.issueToken();
        assert(!token.empty());

        RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        RelayServer server(serverIo, registry, cfg);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);
        server.start();

        std::thread serverThread([&serverIo]() { serverIo.run(); });

        {
            boost::asio::io_context clientIo;
            boost::asio::ip::tcp::endpoint ep(
                boost::asio::ip::make_address("127.0.0.1"),
                port);

            boost::asio::ip::tcp::socket agentSock(clientIo);
            boost::asio::ip::tcp::socket viewerSock(clientIo);
            agentSock.connect(ep);
            viewerSock.connect(ep);

            const auto agentHs = buildWireFrame(
                HandshakeMessage{ClientRole::Agent, token});
            const auto viewerHs = buildWireFrame(
                HandshakeMessage{ClientRole::Viewer, token});

            boost::asio::write(agentSock, boost::asio::buffer(agentHs));
            boost::asio::write(viewerSock, boost::asio::buffer(viewerHs));

            // Viewer -> Agent (Ping)
            const auto pingWire = buildWireFrame(PingMessage{});
            boost::asio::write(viewerSock, boost::asio::buffer(pingWire));
            const auto agentReceived = readSingleFrame(agentSock);
            const auto agentDecoded = ra::proto::tryDecodeFrame(agentReceived);
            assert(agentDecoded.status == DecodeFrameStatus::Ok);
            assert(agentDecoded.frame.header.type == MessageType::Ping);

            // Agent -> Viewer (Pong)
            const auto pongWire = buildWireFrame(PongMessage{});
            boost::asio::write(agentSock, boost::asio::buffer(pongWire));
            const auto viewerReceived = readSingleFrame(viewerSock);
            const auto viewerDecoded = ra::proto::tryDecodeFrame(viewerReceived);
            assert(viewerDecoded.status == DecodeFrameStatus::Ok);
            assert(viewerDecoded.frame.header.type == MessageType::Pong);

            // Закрытие агента -> оператор получает CloseSession.
            boost::system::error_code ignored;
            agentSock.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ignored);
            agentSock.close(ignored);

            const auto closeWire = readSingleFrame(viewerSock);
            const auto closeDecoded = ra::proto::tryDecodeFrame(closeWire);
            assert(closeDecoded.status == DecodeFrameStatus::Ok);
            assert(closeDecoded.frame.header.type == MessageType::CloseSession);
            const auto closeMsg = ra::proto::deserializeMessage(closeDecoded.frame);
            assert(closeMsg.error == ProtocolError::None);
            assert(std::holds_alternative<ra::proto::CloseSessionMessage>(closeMsg.value));

            // Повторное использование старого токена невозможно.
            boost::asio::ip::tcp::socket retrySock(clientIo);
            retrySock.connect(ep);
            boost::asio::write(retrySock, boost::asio::buffer(agentHs));
            std::uint8_t dummy = 0U;
            boost::system::error_code readEc;
            (void) boost::asio::read(retrySock, boost::asio::buffer(&dummy, 1U), readEc);
            assert(readEc);
        }

        server.stop();
        serverThread.join();
    }
} // namespace

int main() {
    testRegistryLifecycle();
    testRegistryExpiration();
    testRelayEndToEnd();
    std::cout << "All relay tests passed.\n";
    return 0;
}
