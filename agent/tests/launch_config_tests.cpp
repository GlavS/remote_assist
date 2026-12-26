#include <array>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

#include "ra/agent/launch_config.hpp"
#include "ra/proto/messages.hpp"

namespace {
    void require(bool condition, const char *expr, int line) {
        if (!condition) {
            std::cerr << "ra_agent_launch_tests failed at line " << line << ": " << expr << '\n';
            std::exit(1);
        }
    }

#define RA_REQUIRE(cond) require((cond), #cond, __LINE__)
} // namespace

int main() {
    const auto uriDefault = ra::agent::parseLaunchUri("remotehelper://start?token=123-456-789");
    RA_REQUIRE(uriDefault.ok());
    RA_REQUIRE(uriDefault.config.token == "123-456-789");
    RA_REQUIRE(uriDefault.config.host == "127.0.0.1");
    RA_REQUIRE(uriDefault.config.port == "7443");

    const auto uriCustom = ra::agent::parseLaunchUri(
        "remotehelper://start?host=10.0.0.15&port=9443&token=987-654-321");
    RA_REQUIRE(uriCustom.ok());
    RA_REQUIRE(uriCustom.config.host == "10.0.0.15");
    RA_REQUIRE(uriCustom.config.port == "9443");
    RA_REQUIRE(uriCustom.config.token == "987-654-321");

    const std::string tooLong(ra::proto::kMaxTokenLength + 1U, 'A');
    RA_REQUIRE(!ra::agent::parseLaunchUri("remotehelper://start?token=" + tooLong).ok());
    RA_REQUIRE(!ra::agent::parseLaunchUri("http://start?token=123-456-789").ok());
    RA_REQUIRE(!ra::agent::parseLaunchUri("remotehelper://stop?token=123-456-789").ok());
    RA_REQUIRE(!ra::agent::parseLaunchUri("remotehelper://start?token=bad$char").ok());
    RA_REQUIRE(!ra::agent::parseLaunchUri("remotehelper://start?token=123-456-789&port=99999").ok());

    const std::array<std::string_view, 1U> positional{"remotehelper://start?token=555-666-777"};
    const auto cliPositional = ra::agent::parseLaunchArgs(positional);
    RA_REQUIRE(cliPositional.ok() && cliPositional.config.token == "555-666-777");

    const std::array<std::string_view, 4U> tlsBeforeUri{
        "--tls-ca",
        "ca.pem",
        "--insecure-plain",
        "remotehelper://start?host=10.0.0.20&port=8443&token=555-666-777",
    };
    const auto cliTlsPreserved = ra::agent::parseLaunchArgs(tlsBeforeUri);
    RA_REQUIRE(cliTlsPreserved.ok());
    RA_REQUIRE(cliTlsPreserved.config.tlsCaFile == "ca.pem");
    RA_REQUIRE(cliTlsPreserved.config.insecurePlain);
    RA_REQUIRE(cliTlsPreserved.config.host == "10.0.0.20");
    RA_REQUIRE(cliTlsPreserved.config.port == "8443");
    RA_REQUIRE(cliTlsPreserved.config.token == "555-666-777");

    constexpr std::array<std::string_view, 4U> autoTokenArgs{
        "--host",
        "203.0.113.10",
        "--port",
        "7443",
    };
    const auto cliAutoToken = ra::agent::parseLaunchArgs(autoTokenArgs);
    RA_REQUIRE(cliAutoToken.ok());
    RA_REQUIRE(cliAutoToken.config.token.empty());
    RA_REQUIRE(cliAutoToken.config.host == "203.0.113.10");
    RA_REQUIRE(cliAutoToken.config.port == "7443");


    std::cout << "All ra_agent_launch tests passed.\n";
    return 0;
}
