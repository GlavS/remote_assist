#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ra::relay {
    struct RelayCliOptions {
        std::string bindAddress{"127.0.0.1"};
        std::uint16_t port{7443U};
        std::string httpBindAddress{"127.0.0.1"};
        std::uint16_t httpPort{8080U};
        std::string tlsCertFile{};
        std::string tlsKeyFile{};
        bool insecurePlain{false};
    };

    struct RelayCliParseResult {
        bool ok{false};
        std::string error{};
        RelayCliOptions options{};
    };

    [[nodiscard]] RelayCliParseResult parseRelayCliArgs(
        std::span<const std::string_view> args);
} // namespace ra::relay
