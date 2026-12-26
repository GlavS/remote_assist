#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

namespace ra::viewer {
    enum class ScaleMode : std::uint8_t {
        Fit,
        PixelToPixel,
    };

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

    struct PanOffset {
        std::int32_t x{0};
        std::int32_t y{0};
    };

    struct ViewportMapping {
        ViewportRect src{};
        ViewportRect dst{};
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

    [[nodiscard]] inline PanOffset clampPan(std::int32_t panX,
                                            std::int32_t panY,
                                            std::int32_t windowWidth,
                                            std::int32_t windowHeight,
                                            std::int32_t remoteWidth,
                                            std::int32_t remoteHeight) noexcept {
        const std::int32_t maxPanX = std::max(0, remoteWidth - std::max(0, windowWidth));
        const std::int32_t maxPanY = std::max(0, remoteHeight - std::max(0, windowHeight));
        return PanOffset{
            .x = std::clamp(panX, 0, maxPanX),
            .y = std::clamp(panY, 0, maxPanY),
        };
    }

    [[nodiscard]] inline ViewportMapping computeViewportMapping(
        ScaleMode mode,
        std::int32_t windowWidth,
        std::int32_t windowHeight,
        std::int32_t remoteWidth,
        std::int32_t remoteHeight,
        PanOffset pan = {}) noexcept {
        if (windowWidth <= 0 || windowHeight <= 0 || remoteWidth <= 0 || remoteHeight <= 0) {
            return ViewportMapping{};
        }

        if (mode == ScaleMode::Fit) {
            return ViewportMapping{
                .src = ViewportRect{0, 0, remoteWidth, remoteHeight},
                .dst = computeLetterboxRect(windowWidth, windowHeight, remoteWidth, remoteHeight),
            };
        }

        const PanOffset clamped =
                clampPan(pan.x, pan.y, windowWidth, windowHeight, remoteWidth, remoteHeight);
        const std::int32_t visibleW = std::min(windowWidth, remoteWidth);
        const std::int32_t visibleH = std::min(windowHeight, remoteHeight);
        const std::int32_t dstX = (windowWidth - visibleW) / 2;
        const std::int32_t dstY = (windowHeight - visibleH) / 2;

        return ViewportMapping{
            .src = ViewportRect{clamped.x, clamped.y, visibleW, visibleH},
            .dst = ViewportRect{dstX, dstY, visibleW, visibleH},
        };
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

    [[nodiscard]] inline std::optional<RemotePoint> mapWindowToRemote(
        std::int32_t windowX,
        std::int32_t windowY,
        const ViewportMapping &mapping,
        std::int32_t remoteWidth,
        std::int32_t remoteHeight) noexcept {
        const auto local = mapWindowToRemote(
            windowX,
            windowY,
            mapping.dst,
            mapping.src.width,
            mapping.src.height);
        if (!local.has_value() || remoteWidth <= 0 || remoteHeight <= 0) {
            return std::nullopt;
        }
        return RemotePoint{
            .x = std::clamp(mapping.src.x + local->x, 0, remoteWidth - 1),
            .y = std::clamp(mapping.src.y + local->y, 0, remoteHeight - 1),
        };
    }

    [[nodiscard]] inline std::int32_t computeEdgePanAxisDelta(
        std::int32_t cursorPos,
        std::int32_t windowExtent,
        std::int32_t edgeMargin = 28,
        std::int32_t maxStepPerTick = 18) noexcept {
        if (windowExtent <= 0 || edgeMargin <= 0 || maxStepPerTick <= 0 ||
            cursorPos < 0 || cursorPos >= windowExtent) {
            return 0;
        }
        if (cursorPos < edgeMargin) {
            const std::int32_t depth = edgeMargin - cursorPos;
            return -std::max(1, (depth * maxStepPerTick) / edgeMargin);
        }
        const std::int32_t distFromEnd = (windowExtent - 1) - cursorPos;
        if (distFromEnd < edgeMargin) {
            const std::int32_t depth = edgeMargin - distFromEnd;
            return std::max(1, (depth * maxStepPerTick) / edgeMargin);
        }
        return 0;
    }
} // namespace ra::viewer
