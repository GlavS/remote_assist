#include "ra/relay/relay_cli.hpp"

#include <charconv>

namespace ra::relay {
    namespace {
        [[nodiscard]] bool parsePort(std::string_view raw, std::uint16_t &out) noexcept {
            if (raw.empty() || raw.size() > 5U) {
                return false;
            }
            std::uint32_t value = 0U;
            const auto [ptr, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), value);
            if (ec != std::errc{} || ptr != raw.data() + raw.size() || value > 65535U) {
                return false;
            }
            out = static_cast<std::uint16_t>(value);
            return true;
        }
    } // namespace

    RelayCliParseResult parseRelayCliArgs(std::span<const std::string_view> args) {
        RelayCliOptions opts{};

        for (std::size_t i = 0U; i < args.size(); ++i) {
            const std::string_view arg = args[i];
            if (arg == "--bind" && i + 1U < args.size()) {
                opts.bindAddress = std::string{args[++i]};
            } else if (arg == "--port" && i + 1U < args.size()) {
                if (!parsePort(args[++i], opts.port)) {
                    return {.ok = false, .error = "Invalid --port", .options = {}};
                }
            } else if (arg == "--http-bind" && i + 1U < args.size()) {
                opts.httpBindAddress = std::string{args[++i]};
            } else if (arg == "--http-port" && i + 1U < args.size()) {
                if (!parsePort(args[++i], opts.httpPort)) {
                    return {.ok = false, .error = "Invalid --http-port", .options = {}};
                }
            } else if (arg == "--tls-cert" && i + 1U < args.size()) {
                opts.tlsCertFile = std::string{args[++i]};
            } else if (arg == "--tls-key" && i + 1U < args.size()) {
                opts.tlsKeyFile = std::string{args[++i]};
            } else if (arg == "--insecure-plain") {
                opts.insecurePlain = true;
            } else {
                return {.ok = false, .error = "Unknown or incomplete argument", .options = {}};
            }
        }

        if (!opts.insecurePlain && (opts.tlsCertFile.empty() || opts.tlsKeyFile.empty())) {
            return {
                .ok = false,
                .error = "TLS requires --tls-cert and --tls-key (or pass --insecure-plain)",
                .options = {},
            };
        }

        return {.ok = true, .error = {}, .options = std::move(opts)};
    }
} // namespace ra::relay
