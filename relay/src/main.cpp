#include "ra/relay/relay_server.hpp"
#include "ra/relay/session_registry.hpp"
#include "ra/relay/token_http_server.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/signal_set.hpp>

#include <csignal>
#include <iostream>

int main() {
    boost::asio::io_context io;
    ra::relay::SessionRegistry registry(std::chrono::seconds{180});

    ra::relay::RelayConfig relayConfig{};
    relayConfig.bindAddress = "127.0.0.1";
    relayConfig.port = 7443U;

    ra::relay::RelayServer relayServer(io, registry, relayConfig);
    ra::relay::TokenHttpServer httpServer(io, registry, "127.0.0.1", 8080U);

    boost::asio::signal_set signals(io, SIGINT, SIGTERM);
    signals.async_wait([&](const boost::system::error_code&, int) {
        httpServer.stop();
        relayServer.stop();
        io.stop();
    });

    relayServer.start();
    httpServer.start();

    std::cout << "ra_relay TCP: 127.0.0.1:" << relayServer.localPort()
              << ", HTTP: 127.0.0.1:" << httpServer.localPort() << '\n';

    io.run();
    return 0;
}
