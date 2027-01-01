#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

namespace ra::core {
    struct ScreenSize {
        std::int32_t width{0};
        std::int32_t height{0};

        [[nodiscard]] friend bool operator==(const ScreenSize &, const ScreenSize &) = default;
    };

    struct Rect {
        std::int32_t x{0};
        std::int32_t y{0};
        std::int32_t width{0};
        std::int32_t height{0};
    };

    struct MoveRect {
        std::int32_t srcX{0};
        std::int32_t srcY{0};
        Rect dstRect{};
    };

    struct FrameUpdate {
        Rect dirtyRect{};
        std::vector<std::uint8_t> pixelsBgra{};
        std::vector<MoveRect> moveRects{};
    };

    class IScreenCapturer {
    public:
        virtual ~IScreenCapturer() = default;

        [[nodiscard]] virtual ScreenSize screenSize() const noexcept {
            return ScreenSize{};
        }

        virtual void requestFullFrame() noexcept {
        }

        [[nodiscard]] virtual std::optional<FrameUpdate> captureNext(
            std::chrono::milliseconds timeoutMs) = 0;
    };
} // namespace ra::core
