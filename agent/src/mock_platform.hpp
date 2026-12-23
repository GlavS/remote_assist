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

#include "ra/core/dirty_region.hpp"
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

            std::int32_t cursorX = 0;
            std::int32_t cursorY = 0;
            bool leftDown = false;
            {
                std::lock_guard<std::mutex> lock(pointerState_.mutex);
                cursorX = pointerState_.x;
                cursorY = pointerState_.y;
                leftDown = pointerState_.leftDown;
            }

            constexpr std::int32_t kBoxSize = 56;
            constexpr std::int32_t kCursorRadius = 8;
            constexpr std::int32_t kMaxBoxX = kWidth - kBoxSize;
            constexpr std::int32_t kMaxBoxY = kHeight - kBoxSize;

            const auto boxX =
                    static_cast<std::int32_t>((tick_ * 6U) % static_cast<std::uint64_t>(kMaxBoxX));
            const auto boxY =
                    static_cast<std::int32_t>((tick_ * 3U) % static_cast<std::uint64_t>(kMaxBoxY));

            const ra::core::Rect currentBox{boxX, boxY, kBoxSize, kBoxSize};
            const ra::core::Rect currentCursor{
                cursorX - kCursorRadius,
                cursorY - kCursorRadius,
                kCursorRadius * 2 + 1,
                kCursorRadius * 2 + 1,
            };

            ra::core::Rect dirty{};
            if (!initialized_) {
                dirty = ra::core::Rect{0, 0, kWidth, kHeight};
                initialized_ = true;
            } else {
                ra::core::DirtyRegionAccumulator acc{};
                acc.addClamped(prevBox_, kWidth, kHeight);
                acc.addClamped(currentBox, kWidth, kHeight);
                acc.addClamped(prevCursor_, kWidth, kHeight);
                acc.addClamped(currentCursor, kWidth, kHeight);
                dirty = acc.take().value_or(ra::core::Rect{0, 0, kWidth, kHeight});
            }

            prevBox_ = currentBox;
            prevCursor_ = currentCursor;

            ra::core::FrameUpdate update{};
            update.dirtyRect = dirty;
            const auto byteCount =
                    static_cast<std::size_t>(dirty.width) *
                    static_cast<std::size_t>(dirty.height) * 4U;
            update.pixelsBgra.resize(byteCount);

            for (std::int32_t localY = 0; localY < dirty.height; ++localY) {
                const std::int32_t y = dirty.y + localY;
                for (std::int32_t localX = 0; localX < dirty.width; ++localX) {
                    const std::int32_t x = dirty.x + localX;
                    const auto idx =
                            (static_cast<std::size_t>(localY) *
                             static_cast<std::size_t>(dirty.width) +
                             static_cast<std::size_t>(localX)) *
                            4U;

                    // Спокойный фон с редкой сеткой хорошо сжимается LZ4.
                    const bool isGrid = (x % 32 == 0) || (y % 32 == 0);
                    auto b = isGrid ? std::uint8_t{68U} : std::uint8_t{36U};
                    auto g = isGrid ? std::uint8_t{72U} : std::uint8_t{42U};
                    auto r = isGrid ? std::uint8_t{82U} : std::uint8_t{50U};

                    if (x >= boxX && x < boxX + kBoxSize && y >= boxY && y < boxY + kBoxSize) {
                        b = 40U;
                        g = 210U;
                        r = 250U;
                    }

                    const std::int32_t dx = x - cursorX;
                    const std::int32_t dy = y - cursorY;
                    if (dx * dx + dy * dy <= kCursorRadius * kCursorRadius) {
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

        [[nodiscard]] ra::core::ScreenSize screenSize() const noexcept override {
            return ra::core::ScreenSize{.width = kWidth, .height = kHeight};
        }

    private:
        SharedPointerState &pointerState_;
        std::uint64_t tick_{0};
        bool initialized_{false};
        ra::core::Rect prevBox_{};
        ra::core::Rect prevCursor_{};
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
