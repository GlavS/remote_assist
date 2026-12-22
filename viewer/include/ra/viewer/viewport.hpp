#pragma once

#include <algorithm>
#include <optional>
#include <cstdint>

namespace ra::viewer {
    struct ViewportRect {
        std::int32_t x{0};
        std::int32_t y{0};
        std::int32_t width{0};
        std::int32_t height{0};
    };

    struct RemotePoint {
        std::int32_t x{0};
        std::int32_t y{0};
    };

    [[nodiscard]] inline ViewportRect computeLetterboxRect(std::int32_t windowWidth,
                                                           std::int32_t windowHeight,
                                                           std::int32_t remoteWidth,
                                                           std::int32_t remoteHeight) noexcept {
        if (windowWidth <= 0 || windowHeight <= 0 || remoteWidth <= 0 || remoteHeight <= 0) {
            return ViewportRect{};
        }

        const auto lhs =
                static_cast<std::int64_t>(windowWidth) * static_cast<std::int64_t>(remoteHeight);
        const auto rhs =
                static_cast<std::int64_t>(windowHeight) * static_cast<std::int64_t>(remoteWidth);

        if (lhs > rhs) {
            const auto fittedWidth = static_cast<std::int32_t>(rhs / remoteHeight);
            const auto offsetX = (windowWidth - fittedWidth) / 2;
            return ViewportRect{offsetX, 0, fittedWidth, windowHeight};
        }

        const auto fittedHeight = static_cast<std::int32_t>(lhs / remoteWidth);
        const auto offsetY = (windowHeight - fittedHeight) / 2;
        return ViewportRect{0, offsetY, windowWidth, fittedHeight};
    }

    [[nodiscard]] inline std::optional<RemotePoint> mapWindowToRemote(
        std::int32_t windowX,
        std::int32_t windowY,
        const ViewportRect &viewport,
        std::int32_t remoteWidth,
        std::int32_t remoteHeight) noexcept {
        if (viewport.width <= 0 || viewport.height <= 0 || remoteWidth <= 0 || remoteHeight <= 0) {
            return std::nullopt;
        }

        if (windowX < viewport.x || windowX >= viewport.x + viewport.width ||
            windowY < viewport.y || windowY >= viewport.y + viewport.height) {
            return std::nullopt;
        }

        const auto localX = static_cast<std::int64_t>(windowX - viewport.x);
        const auto localY = static_cast<std::int64_t>(windowY - viewport.y);

        const auto rawX =
                (localX * static_cast<std::int64_t>(remoteWidth)) / static_cast<std::int64_t>(viewport.width);
        const auto rawY = (localY * static_cast<std::int64_t>(remoteHeight)) /
                          static_cast<std::int64_t>(viewport.height);

        const auto clampedX =
                std::clamp(static_cast<std::int32_t>(rawX), 0, remoteWidth - 1);
        const auto clampedY =
                std::clamp(static_cast<std::int32_t>(rawY), 0, remoteHeight - 1);

        return RemotePoint{clampedX, clampedY};
    }
} // namespace ra::viewer
