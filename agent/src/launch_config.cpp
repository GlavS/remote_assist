#include "ra/agent/launch_config.hpp"

#include <charconv>
#include <string>

#include "ra/proto/messages.hpp"

namespace ra::agent {
    namespace {
        [[nodiscard]] bool isAsciiDigit(char ch) noexcept {
            return ch >= '0' && ch <= '9';
        }

        [[nodiscard]] bool isAllowedTokenChar(char ch) noexcept {
            return (ch >= '0' && ch <= '9') ||
                   (ch >= 'A' && ch <= 'Z') ||
                   (ch >= 'a' && ch <= 'z') ||
                   ch == '-' || ch == '_';
        }

        [[nodiscard]] bool isValidPortString(std::string_view port) noexcept {
            if (port.empty() || port.size() > 5U) {
                return false;
            }
            for (const char ch: port) {
                if (!isAsciiDigit(ch)) {
                    return false;
                }
            }
            std::uint32_t value = 0U;
            const auto [ptr, ec] = std::from_chars(port.data(), port.data() + port.size(), value);
            return ec == std::errc{} && ptr == port.data() + port.size() &&
                   value >= 1U && value <= 65535U;
        }

        [[nodiscard]] bool isValidHostString(std::string_view host) noexcept {
            if (host.empty() || host.size() > 253U) {
                return false;
            }
            for (const char ch: host) {
                const bool ok = (ch >= '0' && ch <= '9') ||
                                (ch >= 'A' && ch <= 'Z') ||
                                (ch >= 'a' && ch <= 'z') ||
                                ch == '.' || ch == '-' || ch == ':';
                if (!ok) {
                    return false;
                }
            }
            return true;
        }
    } // namespace

    bool isValidToken(std::string_view token) noexcept {
        if (token.empty() || token.size() > ra::proto::kMaxTokenLength) {
            return false;
        }
        for (const char ch: token) {
            if (!isAllowedTokenChar(ch)) {
                return false;
            }
        }
        return true;
    }

    LaunchParseResult parseLaunchUri(std::string_view uri) {
        constexpr std::string_view kScheme = "remotehelper://";
        if (!uri.starts_with(kScheme)) {
            return {.error = LaunchParseError::InvalidScheme, .config = {}};
        }

        const std::string_view rest = uri.substr(kScheme.size());
        const std::size_t qPos = rest.find('?');
        std::string_view authorityAndPath =
                (qPos == std::string_view::npos) ? rest : rest.substr(0U, qPos);
        if (authorityAndPath.ends_with('/')) {
            authorityAndPath.remove_suffix(1U);
        }
        if (authorityAndPath != "start") {
            return {.error = LaunchParseError::InvalidHostPath, .config = {}};
        }
        if (qPos == std::string_view::npos) {
            return {.error = LaunchParseError::MissingToken, .config = {}};
        }

        LaunchConfig cfg{};
        std::string_view query = rest.substr(qPos + 1U);
        while (!query.empty()) {
            const std::size_t ampPos = query.find('&');
            const std::string_view pair =
                    (ampPos == std::string_view::npos) ? query : query.substr(0U, ampPos);
            query = (ampPos == std::string_view::npos)
                        ? std::string_view{}
                        : query.substr(ampPos + 1U);

            if (pair.empty()) {
                continue;
            }
            const std::size_t eqPos = pair.find('=');
            if (eqPos == std::string_view::npos) {
                return {.error = LaunchParseError::InvalidQuery, .config = {}};
            }

            const std::string_view key = pair.substr(0U, eqPos);
            const std::string_view val = pair.substr(eqPos + 1U);

            if (key == "token") {
                if (!isValidToken(val)) {
                    return {.error = LaunchParseError::InvalidToken, .config = {}};
                }
                cfg.token = std::string{val};
            } else if (key == "host") {
                if (!isValidHostString(val)) {
                    return {.error = LaunchParseError::InvalidQuery, .config = {}};
                }
                cfg.host = std::string{val};
            } else if (key == "port") {
                if (!isValidPortString(val)) {
                    return {.error = LaunchParseError::InvalidPort, .config = {}};
                }
                cfg.port = std::string{val};
            }
        }

        if (cfg.token.empty()) {
            return {.error = LaunchParseError::MissingToken, .config = {}};
        }
        return {.error = LaunchParseError::None, .config = std::move(cfg)};
    }

    LaunchParseResult parseLaunchArgs(std::span<const std::string_view> args) {
        LaunchConfig cfg{};
        for (std::size_t i = 0U; i < args.size(); ++i) {
            const std::string_view arg = args[i];
            if (arg.starts_with("remotehelper://")) {
                auto uriRes = parseLaunchUri(arg);
                if (!uriRes.ok()) {
                    return uriRes;
                }
                cfg.host = std::move(uriRes.config.host);
                cfg.port = std::move(uriRes.config.port);
                cfg.token = std::move(uriRes.config.token);
            } else if (arg == "--host" && i + 1U < args.size()) {
                const std::string_view val = args[++i];
                if (!isValidHostString(val)) {
                    return {.error = LaunchParseError::InvalidArgument, .config = {}};
                }
                cfg.host = std::string{val};
            } else if (arg == "--port" && i + 1U < args.size()) {
                const std::string_view val = args[++i];
                if (!isValidPortString(val)) {
                    return {.error = LaunchParseError::InvalidPort, .config = {}};
                }
                cfg.port = std::string{val};
            } else if (arg == "--token" && i + 1U < args.size()) {
                const std::string_view val = args[++i];
                if (!isValidToken(val)) {
                    return {.error = LaunchParseError::InvalidToken, .config = {}};
                }
                cfg.token = std::string{val};
            } else if (arg == "--tls-ca" && i + 1U < args.size()) {
                cfg.tlsCaFile = std::string{args[++i]};
            } else if (arg == "--insecure-plain") {
                cfg.insecurePlain = true;
            } else {
                return {.error = LaunchParseError::InvalidArgument, .config = {}};
            }
        }

        if (cfg.token.empty()) {
            return {.error = LaunchParseError::MissingToken, .config = {}};
        }
        return {.error = LaunchParseError::None, .config = std::move(cfg)};
    }
} // namespace ra::agent
