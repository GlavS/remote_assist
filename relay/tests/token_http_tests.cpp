#include "ra/proto/messages.hpp"
#include "ra/relay/session_registry.hpp"
#include "ra/relay/token_http_server.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>

#include <cstdlib>
#include <cassert>
#include <chrono>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

namespace {
    using ra::proto::ClientRole;
    using ra::relay::AttachStatus;
    using ra::relay::SessionRegistry;
    using ra::relay::TokenHttpServer;

    std::string sendRawHttpRequest(
        std::uint16_t port,
        std::string_view method,
        std::string_view target) {
        boost::asio::io_context clientIo;
        boost::asio::ip::tcp::socket socket(clientIo);
        const boost::asio::ip::tcp::endpoint endpoint(
            boost::asio::ip::make_address("127.0.0.1"),
            port);
        socket.connect(endpoint);

        std::string request;
        request.append(method);
        request.push_back(' ');
        request.append(target);
        request.append(" HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");

        boost::asio::write(socket, boost::asio::buffer(request));

        std::string response;
        char chunk[1024]{};
        boost::system::error_code ec;
        for (;;) {
            const std::size_t bytesRead =
                    socket.read_some(boost::asio::buffer(chunk), ec);
            if (bytesRead > 0U) {
                response.append(chunk, bytesRead);
            }
            if (ec == boost::asio::error::eof) {
                break;
            }
            assert(!ec);
        }
        return response;
    }

    std::string_view extractHttpBody(std::string_view response) {
        constexpr std::string_view kSeparator = "\r\n\r\n";
        const std::size_t pos = response.find(kSeparator);
        assert(pos != std::string_view::npos);
        return response.substr(pos + kSeparator.size());
    }

    void testHttpEndpoints() {
        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});
        TokenHttpServer server(serverIo, registry, "127.0.0.1", 0U);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);

        server.start();

        {
            std::thread serverThread([&serverIo]() { serverIo.run(); });
            // 1. POST /api/token
            const std::string apiResponse =
                    sendRawHttpRequest(port, "POST", "/api/token");
            assert(apiResponse.find("HTTP/1.1 200 OK\r\n") == 0U);
            assert(apiResponse.find("application/json") != std::string::npos);

            const std::string_view apiBody = extractHttpBody(apiResponse);
            constexpr std::string_view kJsonPrefix = R"({"token":")";
            constexpr std::string_view kJsonSuffix = "\"}";
            assert(apiBody.starts_with(kJsonPrefix));
            assert(apiBody.ends_with(kJsonSuffix));

            const std::string jsonToken(
                apiBody.substr(
                    kJsonPrefix.size(),
                    apiBody.size() - kJsonPrefix.size() - kJsonSuffix.size()));
            assert(jsonToken.size() == 11U);

            // 2. GET /
            const std::string htmlResponse = sendRawHttpRequest(port, "GET", "/");
            assert(htmlResponse.find("HTTP/1.1 200 OK\r\n") == 0U);
            assert(htmlResponse.find("text/html") != std::string::npos);

            const std::string_view htmlBody = extractHttpBody(htmlResponse);
            constexpr std::string_view kDeepLinkPrefix = "remotehelper://start?token=";
            const std::size_t linkPos = htmlBody.find(kDeepLinkPrefix);
            assert(linkPos != std::string_view::npos);

            const std::size_t tokenStart = linkPos + kDeepLinkPrefix.size();
            const std::size_t tokenEnd = htmlBody.find('"', tokenStart);
            assert(tokenEnd != std::string_view::npos);

            const std::string htmlToken(
                htmlBody.substr(tokenStart, tokenEnd - tokenStart));
            assert(htmlToken.size() == 11U);
            assert(htmlToken != jsonToken);

            // 3. Неизвестный маршрут -> 404 без создания токена
            const std::string notFoundResponse =
                    sendRawHttpRequest(port, "GET", "/unknown");
            assert(notFoundResponse.find("HTTP/1.1 404 Not Found\r\n") == 0U);

            server.stop();
            serverThread.join();

            // После остановки io_context безопасно проверяем реестр из main-потока
            assert(registry.activeEntryCount() == 2U);
            const auto attachJson = registry.attach(jsonToken, ClientRole::Agent, 1U);
            assert(attachJson.status == AttachStatus::Attached);
            const auto attachHtml = registry.attach(htmlToken, ClientRole::Viewer, 2U);
            assert(attachHtml.status == AttachStatus::Attached);
        }
    }

        struct ScopedEnvVar {
        const char *name{nullptr};

        ScopedEnvVar(const char *varName, const char *value) noexcept
            : name(varName) {
            ::setenv(name, value, 1);
        }

        ~ScopedEnvVar() {
            if (name != nullptr) {
                ::unsetenv(name);
            }
        }

        ScopedEnvVar(const ScopedEnvVar &) = delete;
        ScopedEnvVar &operator=(const ScopedEnvVar &) = delete;
    };

    void testLandingHtmlPublicEndpoint() {
        ScopedEnvVar hostGuard{"RA_PUBLIC_HOST", "192.168.0.158"};
        ScopedEnvVar portGuard{"RA_PUBLIC_PORT", "8443"};

        boost::asio::io_context serverIo;
        SessionRegistry registry(std::chrono::seconds{60});
        TokenHttpServer server(serverIo, registry, "127.0.0.1", 0U);
        const std::uint16_t port = server.localPort();
        assert(port != 0U);

        server.start();
        std::thread serverThread([&serverIo]() { serverIo.run(); });

        const std::string htmlResponse = sendRawHttpRequest(port, "GET", "/");
        server.stop();
        serverThread.join();

        assert(htmlResponse.find("HTTP/1.1 200 OK\r\n") == 0U);
        const std::string_view body = extractHttpBody(htmlResponse);

        constexpr std::string_view kPrefix = "remotehelper://start?token=";
        const std::size_t metaPos = body.find(kPrefix);
        assert(metaPos != std::string_view::npos);
        const std::size_t metaEnd = body.find('"', metaPos);
        assert(metaEnd != std::string_view::npos);
        const std::string_view metaUri = body.substr(metaPos, metaEnd - metaPos);
        assert(metaUri.ends_with("&host=192.168.0.158&port=8443"));

        const std::size_t hrefPos = body.find(kPrefix, metaEnd);
        assert(hrefPos != std::string_view::npos);
        const std::size_t hrefEnd = body.find('"', hrefPos);
        assert(hrefEnd != std::string_view::npos);
        const std::string_view hrefUri = body.substr(hrefPos, hrefEnd - hrefPos);
        assert(hrefUri == metaUri);
    }

} // namespace

int main() {
    testHttpEndpoints();
    testLandingHtmlPublicEndpoint();
    std::cout << "All token HTTP tests passed.\n";
    return 0;
}
