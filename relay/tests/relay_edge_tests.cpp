#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"
#include "ra/relay/relay_server.hpp"
#include "ra/relay/session_registry.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>

#include <cassert>
#include <chrono>
#include <iostream>
#include <span>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace {
    using ra::proto::ClientRole;
    using ra::proto::CloseSessionMessage;
    using ra::proto::DecodeFrameResult;
    using ra::proto::DecodeFrameStatus;
    using ra::proto::HandshakeMessage;
    using ra::proto::MessageType;
    using ra::proto::PingMessage;
    using ra::proto::PongMessage;
    using ra::proto::ProtocolError;
    using ra::proto::ProtocolMessage;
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
            const std::size_t n =
                    boost::asio::read(sock, boost::asio::buffer(&byte, 1U));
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

    void waitUntilClosed(boost::asio::ip::tcp::socket &sock) {
        std::uint8_t scratch[256]{};
        boost::system::error_code ec;
        for (;;) {
            (void) sock.read_some(boost::asio::buffer(scratch), ec);
            if (ec) {
                return;
            }
        }
    }

    void testHandshakeTimeout() {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});

        RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        cfg.handshakeTimeout = std::chrono::seconds{1};

        RelayServer server(serverIo, registry, cfg);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);
        server.start();

        std::thread serverThread([&serverIo]() { serverIo.run(); });

        {
            boost::asio::io_context clientIo;
            boost::asio::ip::tcp::socket silentSock(clientIo);
            silentSock.connect(boost::asio::ip::tcp::endpoint(
                boost::asio::ip::make_address("127.0.0.1"),
                port));

            const auto startedAt = std::chrono::steady_clock::now();
            const auto closeWire = readSingleFrame(silentSock);
            const auto elapsed = std::chrono::steady_clock::now() - startedAt;
            assert(elapsed >= std::chrono::milliseconds{800});

            const auto decoded = ra::proto::tryDecodeFrame(closeWire);
            assert(decoded.status == DecodeFrameStatus::Ok);
            assert(decoded.frame.header.type == MessageType::CloseSession);

            const auto msg = ra::proto::deserializeMessage(decoded.frame);
            assert(msg.error == ProtocolError::None);
            assert(std::holds_alternative<CloseSessionMessage>(msg.value));

            waitUntilClosed(silentSock);
        }

        server.stop();
        serverThread.join();
    }

    void testNonHandshakeFirstFrameRejected() {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});
        const std::string token = registry.issueToken();
        assert(!token.empty());

        RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        cfg.handshakeTimeout = std::chrono::seconds{5};

        RelayServer server(serverIo, registry, cfg);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);
        server.start();

        std::thread serverThread([&serverIo]() { serverIo.run(); });

        {
            boost::asio::io_context clientIo;
            const boost::asio::ip::tcp::endpoint ep(
                boost::asio::ip::make_address("127.0.0.1"),
                port);

            boost::asio::ip::tcp::socket badSock(clientIo);
            badSock.connect(ep);
            const auto pingWire = buildWireFrame(PingMessage{});
            boost::asio::write(badSock, boost::asio::buffer(pingWire));
            waitUntilClosed(badSock);

            // Токен не должен быть израсходован ошибочным подключением.
            boost::asio::ip::tcp::socket agentSock(clientIo);
            boost::asio::ip::tcp::socket viewerSock(clientIo);
            agentSock.connect(ep);
            viewerSock.connect(ep);

            const auto agentHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Agent, token});
            const auto viewerHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Viewer, token});
            boost::asio::write(agentSock, boost::asio::buffer(agentHs));
            boost::asio::write(viewerSock, boost::asio::buffer(viewerHs));
            boost::asio::write(viewerSock, boost::asio::buffer(pingWire));

            const auto received = readSingleFrame(agentSock);
            const auto decoded = ra::proto::tryDecodeFrame(received);
            assert(decoded.status == DecodeFrameStatus::Ok);
            assert(decoded.frame.header.type == MessageType::Ping);
        }

        server.stop();
        serverThread.join();
    }

    void testWriteQueueOverflowClosesSlowPeer() {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});
        const std::string token = registry.issueToken();
        assert(!token.empty());

        RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        cfg.handshakeTimeout = std::chrono::seconds{5};
        cfg.maxPendingWriteFrames = 2U;

        RelayServer server(serverIo, registry, cfg);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);
        server.start();

        std::thread serverThread([&serverIo]() { serverIo.run(); });

        {
            boost::asio::io_context clientIo;
            const boost::asio::ip::tcp::endpoint ep(
                boost::asio::ip::make_address("127.0.0.1"),
                port);

            boost::asio::ip::tcp::socket agentSock(clientIo);
            boost::asio::ip::tcp::socket slowViewerSock(clientIo);
            agentSock.connect(ep);
            slowViewerSock.connect(ep);

            // Минимальный приёмный буфер на стороне получателя, чтобы TCP быстрее застопорился.
            boost::system::error_code optEc;
            slowViewerSock.set_option(
                boost::asio::socket_base::receive_buffer_size(1024),
                optEc);

            const auto agentHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Agent, token});
            const auto viewerHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Viewer, token});
            boost::asio::write(agentSock, boost::asio::buffer(agentHs));
            boost::asio::write(slowViewerSock, boost::asio::buffer(viewerHs));

            // Сначала убеждаемся, что пара уже связана.
            const auto pingWire = buildWireFrame(PingMessage{});
            boost::asio::write(slowViewerSock, boost::asio::buffer(pingWire));
            (void) readSingleFrame(agentSock);

            // Один батч из множества PongMessage гарантированно забивает очередь длиной 2.
            const auto pongWire = buildWireFrame(PongMessage{});
            std::vector<std::uint8_t> burst;
            burst.reserve(pongWire.size() * 256U);
            for (std::size_t i = 0U; i < 256U; ++i) {
                burst.insert(burst.end(), pongWire.begin(), pongWire.end());
            }

            boost::system::error_code writeEc;
            (void) boost::asio::write(
                agentSock,
                boost::asio::buffer(burst),
                writeEc);

            // После переполнения очереди получателя релей закрывает обе стороны и удаляет токен.
            waitUntilClosed(agentSock);
        }

        server.stop();
        serverThread.join();
        assert(registry.activeEntryCount() == 0U);
    }

    constexpr std::uint64_t kRequestFullFrameNonce = 0x524146554C4C4652ULL;

    void verifyFullFramePingOnPair(bool agentFirst) {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});
        const std::string token = registry.issueToken();
        assert(!token.empty());

        RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        cfg.handshakeTimeout = std::chrono::seconds{5};

        RelayServer server(serverIo, registry, cfg);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);
        server.start();

        std::thread serverThread([&serverIo]() { serverIo.run(); });

        {
            boost::asio::io_context clientIo;
            const boost::asio::ip::tcp::endpoint ep(
                boost::asio::ip::make_address("127.0.0.1"),
                port);

            boost::asio::ip::tcp::socket agentSock(clientIo);
            boost::asio::ip::tcp::socket viewerSock(clientIo);
            agentSock.connect(ep);
            viewerSock.connect(ep);

            const auto agentHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Agent, token});
            const auto viewerHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Viewer, token});

            if (agentFirst) {
                boost::asio::write(agentSock, boost::asio::buffer(agentHs));
                boost::asio::write(viewerSock, boost::asio::buffer(viewerHs));
            } else {
                boost::asio::write(viewerSock, boost::asio::buffer(viewerHs));
                boost::asio::write(agentSock, boost::asio::buffer(agentHs));
            }

            const auto pingWire = readSingleFrame(agentSock);
            const auto decoded = ra::proto::tryDecodeFrame(pingWire);
            assert(decoded.status == DecodeFrameStatus::Ok);
            assert(decoded.frame.header.type == MessageType::Ping);

            const auto msg = ra::proto::deserializeMessage(decoded.frame);
            assert(msg.error == ProtocolError::None);
            const auto *ping = std::get_if<PingMessage>(&msg.value);
            assert(ping != nullptr);
            assert(ping->nonce == kRequestFullFrameNonce);
        }

        server.stop();
        serverThread.join();
    }

    void testPendingPrePairRingBufferEviction() {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});
        const std::string token = registry.issueToken();
        assert(!token.empty());

        RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        cfg.handshakeTimeout = std::chrono::seconds{5};
        cfg.maxPendingWriteFrames = 4U;

        RelayServer server(serverIo, registry, cfg);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);
        server.start();

        std::thread serverThread([&serverIo]() { serverIo.run(); });

        {
            boost::asio::io_context clientIo;
            const boost::asio::ip::tcp::endpoint ep(
                boost::asio::ip::make_address("127.0.0.1"),
                port);

            boost::asio::ip::tcp::socket agentSock(clientIo);
            agentSock.connect(ep);
            const auto agentHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Agent, token});
            boost::asio::write(agentSock, boost::asio::buffer(agentHs));

            // Отправляем 6 фреймов до прихода Viewer при лимите 4:
            // nonce 1 и 2 должны вытесниться, останутся 3, 4, 5, 6.
            for (std::uint64_t nonce = 1ULL; nonce <= 6ULL; ++nonce) {
                const auto wire = buildWireFrame(PongMessage{.nonce = nonce});
                boost::asio::write(agentSock, boost::asio::buffer(wire));
            }

            boost::asio::ip::tcp::socket viewerSock(clientIo);
            viewerSock.connect(ep);
            const auto viewerHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Viewer, token});
            boost::asio::write(viewerSock, boost::asio::buffer(viewerHs));

            for (std::uint64_t expected = 3ULL; expected <= 6ULL; ++expected) {
                const auto wire = readSingleFrame(viewerSock);
                const auto decoded = ra::proto::tryDecodeFrame(wire);
                assert(decoded.status == DecodeFrameStatus::Ok);
                const auto msg = ra::proto::deserializeMessage(decoded.frame);
                assert(msg.error == ProtocolError::None);
                const auto *pong = std::get_if<PongMessage>(&msg.value);
                assert(pong != nullptr);
                assert(pong->nonce == expected);
            }
        }

        server.stop();
        serverThread.join();
    }

        void testAgentAutoTokenIssueAndViewerPairing() {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});

        RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        cfg.handshakeTimeout = std::chrono::seconds{5};

        RelayServer server(serverIo, registry, cfg);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);
        server.start();

        std::thread serverThread([&serverIo]() { serverIo.run(); });

        {
            boost::asio::io_context clientIo;
            const boost::asio::ip::tcp::endpoint ep(
                boost::asio::ip::make_address("127.0.0.1"),
                port);

            boost::asio::ip::tcp::socket agentSock(clientIo);
            agentSock.connect(ep);
            const auto emptyAgentHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Agent, ""});
            boost::asio::write(agentSock, boost::asio::buffer(emptyAgentHs));

            const auto ackWire = readSingleFrame(agentSock);
            const auto ackDecoded = ra::proto::tryDecodeFrame(ackWire);
            assert(ackDecoded.status == DecodeFrameStatus::Ok);
            assert(ackDecoded.frame.header.type == MessageType::Handshake);

            const auto ackMsg = ra::proto::deserializeMessage(ackDecoded.frame);
            assert(ackMsg.error == ProtocolError::None);
            const auto *ackHs = std::get_if<HandshakeMessage>(&ackMsg.value);
            assert(ackHs != nullptr);
            assert(ackHs->role == ClientRole::Agent);
            assert(ackHs->token.size() == 11U);
            const std::string issuedToken = ackHs->token;

            boost::asio::ip::tcp::socket viewerSock(clientIo);
            viewerSock.connect(ep);
            const auto viewerHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Viewer, issuedToken});
            boost::asio::write(viewerSock, boost::asio::buffer(viewerHs));

            // При спаривании Agent получает служебный PingMessage запроса полного кадра.
            const auto fullFrameWire = readSingleFrame(agentSock);
            const auto fullFrameDecoded = ra::proto::tryDecodeFrame(fullFrameWire);
            assert(fullFrameDecoded.status == DecodeFrameStatus::Ok);
            assert(fullFrameDecoded.frame.header.type == MessageType::Ping);

            const auto pingWire = buildWireFrame(PingMessage{.nonce = 42ULL});
            boost::asio::write(viewerSock, boost::asio::buffer(pingWire));

            const auto forwardedWire = readSingleFrame(agentSock);
            const auto forwardedDecoded = ra::proto::tryDecodeFrame(forwardedWire);
            assert(forwardedDecoded.status == DecodeFrameStatus::Ok);
            const auto forwardedMsg = ra::proto::deserializeMessage(forwardedDecoded.frame);
            assert(forwardedMsg.error == ProtocolError::None);
            const auto *ping = std::get_if<PingMessage>(&forwardedMsg.value);
            assert(ping != nullptr);
            assert(ping->nonce == 42ULL);
            (void) ackHs;
            (void) ping;
        }

        server.stop();
        serverThread.join();
    }

    void testViewerEmptyTokenRejected() {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});

        RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        cfg.handshakeTimeout = std::chrono::seconds{5};

        RelayServer server(serverIo, registry, cfg);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);
        server.start();

        std::thread serverThread([&serverIo]() { serverIo.run(); });

        {
            boost::asio::io_context clientIo;
            boost::asio::ip::tcp::socket viewerSock(clientIo);
            viewerSock.connect(boost::asio::ip::tcp::endpoint(
                boost::asio::ip::make_address("127.0.0.1"),
                port));

            const auto emptyViewerHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Viewer, ""});
            boost::asio::write(viewerSock, boost::asio::buffer(emptyViewerHs));
            waitUntilClosed(viewerSock);
        }

        server.stop();
        serverThread.join();
        assert(registry.activeEntryCount() == 0U);
    }

    void testTokenIssueRateLimiter() {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});

        RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        cfg.handshakeTimeout = std::chrono::seconds{5};
        cfg.maxIssuedTokensPerIp = 2U;
        cfg.tokenIssueWindow = std::chrono::seconds{60};

        RelayServer server(serverIo, registry, cfg);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);
        server.start();

        std::thread serverThread([&serverIo]() { serverIo.run(); });

        {
            boost::asio::io_context clientIo;
            const boost::asio::ip::tcp::endpoint ep(
                boost::asio::ip::make_address("127.0.0.1"),
                port);
            const auto emptyAgentHs =
                    buildWireFrame(HandshakeMessage{ClientRole::Agent, ""});

            boost::asio::ip::tcp::socket s1(clientIo);
            s1.connect(ep);
            boost::asio::write(s1, boost::asio::buffer(emptyAgentHs));
            const auto ack1 = readSingleFrame(s1);
            assert(ra::proto::tryDecodeFrame(ack1).frame.header.type == MessageType::Handshake);
            (void) ack1;

            boost::asio::ip::tcp::socket s2(clientIo);
            s2.connect(ep);
            boost::asio::write(s2, boost::asio::buffer(emptyAgentHs));
            const auto ack2 = readSingleFrame(s2);
            assert(ra::proto::tryDecodeFrame(ack2).frame.header.type == MessageType::Handshake);
            (void) ack2;

            // Третий запрос в том же окне обязан получить закрытие соединения без ответа.
            boost::asio::ip::tcp::socket s3(clientIo);
            s3.connect(ep);
            boost::asio::write(s3, boost::asio::buffer(emptyAgentHs));
            waitUntilClosed(s3);
        }

        server.stop();
        serverThread.join();
    }

} // namespace

int main() {
    testHandshakeTimeout();
    testNonHandshakeFirstFrameRejected();
    testWriteQueueOverflowClosesSlowPeer();
    verifyFullFramePingOnPair(true);
    verifyFullFramePingOnPair(false);
    testPendingPrePairRingBufferEviction();
    testAgentAutoTokenIssueAndViewerPairing();
    testViewerEmptyTokenRejected();
    testTokenIssueRateLimiter();
    std::cout << "All relay edge tests passed.\n";
    return 0;
}
