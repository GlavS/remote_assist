#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ra::agent {
    struct LaunchConfig {
        std::string host{"127.0.0.1"};
        std::string port{"7443"};
        std::string token{};
        std::string tlsCaFile{};
        bool insecurePlain{false};
    };

    enum class LaunchParseError : std::uint8_t {
        None = 0,
        MissingToken,
        InvalidArgument,
        InvalidScheme,
        InvalidHostPath,
        InvalidToken,
        InvalidPort,
        InvalidQuery,
    };

    struct LaunchParseResult {
        LaunchParseError error{LaunchParseError::None};
        LaunchConfig config{};

        [[nodiscard]] bool ok() const noexcept {
            return error == LaunchParseError::None;
        }
    };

    [[nodiscard]] bool isValidToken(std::string_view token) noexcept;

    [[nodiscard]] LaunchParseResult parseLaunchUri(std::string_view uri);

    [[nodiscard]] LaunchParseResult parseLaunchArgs(std::span<const std::string_view> args);
} // namespace ra::agent
