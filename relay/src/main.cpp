#include "ra/relay/relay_cli.hpp"
#include "ra/relay/relay_server.hpp"
#include "ra/relay/session_registry.hpp"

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

        boost::asio::signal_set signals(io, SIGINT, SIGTERM);
        signals.async_wait([&](const boost::system::error_code &, int) {
            relayServer.stop();
            io.stop();
        });

        relayServer.start();

        std::cout << "ra_relay TCP (" << (relayConfig.useTls ? "TLS" : "PLAIN") << "): "
                << cli.bindAddress << ':' << relayServer.localPort() << '\n' << std::flush;

        io.run();
        return 0;
    } catch (const std::exception &ex) {
        std::cerr << "[relay] Fatal: " << ex.what() << '\n';
        return 1;
    }
}
