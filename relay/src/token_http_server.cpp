#include "ra/relay/token_http_server.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/streambuf.hpp>
#include <boost/asio/write.hpp>
#include <boost/system/error_code.hpp>

#include <cstdlib>
#include <istream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>

namespace ra::relay {
    namespace net = boost::asio;
    using tcp = net::ip::tcp;

    namespace {
        std::string buildHttpResponse(
            const std::string &status,
            const std::string &contentType,
            const std::string &body) {
            std::ostringstream out;
            out << "HTTP/1.1 " << status << "\r\n"
                    << "Content-Type: " << contentType << "\r\n"
                    << "Content-Length: " << body.size() << "\r\n"
                    << "Cache-Control: no-store\r\n"
                    << "Connection: close\r\n\r\n"
                    << body;
            return out.str();
        }

        std::string buildLandingHtml(const std::string &token) {
            std::string uri = "remotehelper://start?token=" + token;
            if (const char *pubHost = std::getenv("RA_PUBLIC_HOST");
                pubHost != nullptr && pubHost[0] != '\0') {
                uri += "&host=";
                uri += pubHost;
                }
            if (const char *pubPort = std::getenv("RA_PUBLIC_PORT");
                pubPort != nullptr && pubPort[0] != '\0') {
                uri += "&port=";
                uri += pubPort;
                }
            std::ostringstream html;
            html << R"(<!doctype html><html lang="ru"><head><meta charset="utf-8">)"
                    << "<title>Remote Assist</title>"
                    << R"(<meta http-equiv="refresh" content="0;url=remotehelper://start?token=)"
                    << token << "\">"
                    << "</head><body>"
                    << "<h1>Код доступа: " << token << "</h1>"
                    << "<p><a href=\"remotehelper://start?token=" << token
                    << "\">Запустить агент</a></p>"
                    << "</body></html>";
            return html.str();
        }

        class HttpConnection : public std::enable_shared_from_this<HttpConnection> {
        public:
            HttpConnection(
                tcp::socket socket,
                SessionRegistry &registry,
                RateLimiter &limiter)
                : socket_(std::move(socket)),
                  registry_(registry),
                  limiter_(limiter) {
            }

            void start() {
                auto self = shared_from_this();
                net::async_read_until(
                    socket_,
                    requestBuf_,
                    "\r\n\r\n",
                    [self](const boost::system::error_code &ec, std::size_t) {
                        if (ec) {
                            return;
                        }
                        self->handleRequest();
                    });
            }

        private:
            void handleRequest() {
                std::istream in(&requestBuf_);
                std::string method;
                std::string target;
                std::string version;
                in >> method >> target >> version;

                boost::system::error_code epEc;
                const auto remoteEp = socket_.remote_endpoint(epEc);
                const std::string clientIp =
                        epEc ? std::string{"unknown"} : remoteEp.address().to_string();

                std::string response;
                if ((method == "POST" && target == "/api/token") ||
                    (method == "GET" && target == "/")) {
                    if (!limiter_.allow(clientIp)) {
                        response = buildHttpResponse(
                            "429 Too Many Requests",
                            "text/plain; charset=utf-8",
                            "Too Many Requests\n");
                    } else if (method == "POST") {
                        const std::string token = registry_.issueToken();
                        response = buildHttpResponse(
                            "200 OK",
                            "application/json; charset=utf-8",
                            R"({"token":")" + token + "\"}");
                    } else {
                        const std::string token = registry_.issueToken();
                        response = buildHttpResponse(
                            "200 OK",
                            "text/html; charset=utf-8",
                            buildLandingHtml(token));
                    }
                } else {
                    response = buildHttpResponse(
                        "404 Not Found",
                        "text/plain; charset=utf-8",
                        "Not Found\n");
                }

                auto payload = std::make_shared<std::string>(std::move(response));
                auto self = shared_from_this();
                net::async_write(
                    socket_,
                    net::buffer(*payload),
                    [self, payload](const boost::system::error_code &, std::size_t) {
                        boost::system::error_code ignored;
                        self->socket_.shutdown(tcp::socket::shutdown_both, ignored);
                        self->socket_.close(ignored);
                    });
            }

            tcp::socket socket_;
            SessionRegistry &registry_;
            RateLimiter &limiter_;
            net::streambuf requestBuf_{8192U};
        };
    } // namespace
    TokenHttpServer::TokenHttpServer(
        net::io_context &io,
        SessionRegistry &registry,
        const std::string &bindAddress,
        std::uint16_t port)
        : io_(io),
          registry_(registry),
          acceptor_(io) {
        const auto address = net::ip::make_address(bindAddress);
        const tcp::endpoint endpoint(address, port);
        acceptor_.open(endpoint.protocol());
        acceptor_.set_option(tcp::acceptor::reuse_address(true));
        acceptor_.bind(endpoint);
        acceptor_.listen();
    }

    void TokenHttpServer::start() {
        stopped_ = false;
        doAccept();
    }

    void TokenHttpServer::stop() {
        net::post(io_, [this]() {
            stopped_ = true;
            boost::system::error_code ignored;
            acceptor_.close(ignored);
        });
    }

    std::uint16_t TokenHttpServer::localPort() const noexcept {
        boost::system::error_code ec;
        const auto ep = acceptor_.local_endpoint(ec);
        return ec ? 0U : ep.port();
    }

    void TokenHttpServer::doAccept() {
        if (stopped_) {
            return;
        }

        acceptor_.async_accept(
            [this](const boost::system::error_code &ec, tcp::socket socket) {
                if (stopped_) {
                    return;
                }
                if (!ec) {
                    std::make_shared<HttpConnection>(
                                std::move(socket), registry_, tokenLimiter_)
                            ->start();
                }
                doAccept();
            });
    }
} // namespace ra::relay
