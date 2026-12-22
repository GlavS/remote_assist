#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <optional>
#include <thread>
#include <variant>
#include <vector>

#include "ra/core/input_injector.hpp"
#include "ra/core/screen_capturer.hpp"

namespace ra::agent {
    struct SharedPointerState {
        std::mutex mutex{};
        std::int32_t x{320};
        std::int32_t y{180};
        bool leftDown{false};
    };

    class MockScreenCapturer final : public ra::core::IScreenCapturer {
    public:
        static constexpr std::int32_t kWidth = 640;
        static constexpr std::int32_t kHeight = 360;

        explicit MockScreenCapturer(SharedPointerState &pointerState) noexcept
            : pointerState_(pointerState) {
        }

        [[nodiscard]] std::optional<ra::core::FrameUpdate> captureNext(
            std::chrono::milliseconds timeoutMs) override {
            if (timeoutMs.count() > 0) {
                std::this_thread::sleep_for(timeoutMs);
            }

            std::int32_t cursorX;
            std::int32_t cursorY;
            bool leftDown;
            {
                std::lock_guard<std::mutex> lock(pointerState_.mutex);
                cursorX = pointerState_.x;
                cursorY = pointerState_.y;
                leftDown = pointerState_.leftDown;
            }

            ra::core::FrameUpdate update{};
            update.dirtyRect = ra::core::Rect{0, 0, kWidth, kHeight};
            constexpr auto byteCount =
                    static_cast<std::size_t>(kWidth) * static_cast<std::size_t>(kHeight) * 4U;
            update.pixelsBgra.resize(byteCount);

            constexpr std::int32_t boxSize = 56;
            constexpr std::int32_t maxBoxX = kWidth - boxSize;
            constexpr std::int32_t maxBoxY = kHeight - boxSize;
            const auto boxX = static_cast<std::int32_t>((tick_ * 6U) % static_cast<std::uint64_t>(maxBoxX));
            const auto boxY = static_cast<std::int32_t>((tick_ * 3U) % static_cast<std::uint64_t>(maxBoxY));

            for (std::int32_t y = 0; y < kHeight; ++y) {
                for (std::int32_t x = 0; x < kWidth; ++x) {
                    const auto idx =
                            (static_cast<std::size_t>(y) * static_cast<std::size_t>(kWidth) +
                             static_cast<std::size_t>(x)) *
                            4U;

                    auto b = static_cast<std::uint8_t>((x * 255) / kWidth);
                    auto g = static_cast<std::uint8_t>((y * 255) / kHeight);
                    auto r = static_cast<std::uint8_t>(40U + (tick_ % 120U));

                    if (x >= boxX && x < boxX + boxSize && y >= boxY && y < boxY + boxSize) {
                        b = 40U;
                        g = 210U;
                        r = 250U;
                    }

                    const std::int32_t dx = x - cursorX;
                    const std::int32_t dy = y - cursorY;
                    if (dx * dx + dy * dy <= 64) {
                        b = leftDown ? std::uint8_t{60U} : std::uint8_t{255U};
                        g = leftDown ? std::uint8_t{60U} : std::uint8_t{255U};
                        r = 255U;
                    }

                    update.pixelsBgra[idx + 0U] = b;
                    update.pixelsBgra[idx + 1U] = g;
                    update.pixelsBgra[idx + 2U] = r;
                    update.pixelsBgra[idx + 3U] = 255U;
                }
            }

            ++tick_;
            return update;
        }

    private:
        SharedPointerState &pointerState_;
        std::uint64_t tick_{0};
    };

    class MockInputInjector final : public ra::core::IInputInjector {
    public:
        explicit MockInputInjector(SharedPointerState &pointerState) noexcept
            : pointerState_(pointerState) {
        }

        void inject(const ra::core::InputEvent &event) override {
            if (const auto *move = std::get_if<ra::core::MouseMove>(&event)) {
                std::lock_guard<std::mutex> lock(pointerState_.mutex);
                pointerState_.x = std::clamp(move->x, 0, MockScreenCapturer::kWidth - 1);
                pointerState_.y = std::clamp(move->y, 0, MockScreenCapturer::kHeight - 1);
                return;
            }

            if (const auto *button = std::get_if<ra::core::MouseButton>(&event)) {
                if (button->button == ra::core::MouseButtonId::Left) {
                    std::lock_guard<std::mutex> lock(pointerState_.mutex);
                    pointerState_.leftDown = button->pressed;
                }
                std::cout << "[agent] MouseButton id=" << static_cast<unsigned>(button->button)
                        << " pressed=" << (button->pressed ? "true" : "false") << '\n';
                return;
            }

            if (const auto *key = std::get_if<ra::core::KeyEvent>(&event)) {
                std::cout << "[agent] KeyEvent code=" << key->keyCode
                        << " pressed=" << (key->pressed ? "true" : "false") << '\n';
            }
        }

    private:
        SharedPointerState &pointerState_;
    };
} // namespace ra::agent
