#include "ra/relay/relay_cli.hpp"
#include "ra/relay/relay_server.hpp"
#include "ra/relay/session_registry.hpp"
#include "ra/relay/token_http_server.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/signal_set.hpp>

#include <csignal>
#include <exception>
#include <iostream>
#include <string_view>
#include <vector>

int main(int argc, char *argv[]) {
    std::vector<std::string_view> args;
    args.reserve(static_cast<std::size_t>(argc > 1 ? argc - 1 : 0));
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }

    const auto parsed = ra::relay::parseRelayCliArgs(args);
    if (!parsed.ok) {
        std::cerr << parsed.error << '\n'
                << "Usage: ra_relay [--bind 127.0.0.1] [--port 7443] "
                << "[--http-bind 127.0.0.1] [--http-port 8080] "
                << "(--tls-cert cert.pem --tls-key key.pem | --insecure-plain)\n";
        return 1;
    }

    const auto &cli = parsed.options;
    try {
        boost::asio::io_context io;
        ra::relay::SessionRegistry registry(std::chrono::seconds{180});

        ra::relay::RelayConfig relayConfig{};
        relayConfig.bindAddress = cli.bindAddress;
        relayConfig.port = cli.port;
        relayConfig.useTls = !cli.insecurePlain;
        relayConfig.tlsCertFile = cli.tlsCertFile;
        relayConfig.tlsKeyFile = cli.tlsKeyFile;

        ra::relay::RelayServer relayServer(io, registry, relayConfig);
        ra::relay::TokenHttpServer httpServer(io, registry, cli.httpBindAddress, cli.httpPort);

        boost::asio::signal_set signals(io, SIGINT, SIGTERM);
        signals.async_wait([&](const boost::system::error_code &, int) {
            httpServer.stop();
            relayServer.stop();
            io.stop();
        });

        relayServer.start();
        httpServer.start();

        std::cout << "ra_relay TCP (" << (relayConfig.useTls ? "TLS" : "PLAIN") << "): "
                << cli.bindAddress << ':' << relayServer.localPort()
                << ", HTTP: " << cli.httpBindAddress << ':' << httpServer.localPort() << '\n';

        io.run();
        return 0;
    } catch (const std::exception &ex) {
        std::cerr << "[relay] Fatal: " << ex.what() << '\n';
        return 1;
    }
}
