#pragma once

#include "ra/core/input_injector.hpp"
#include "ra/core/screen_capturer.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <type_traits>
#include <variant>

namespace ra::agent {
    class MockScreenCapturer final : public ra::core::IScreenCapturer {
    public:
        [[nodiscard]] std::optional<ra::core::FrameUpdate> captureNext(
            std::chrono::milliseconds /*timeoutMs*/) override {
            constexpr std::int32_t kWidth = 2;
            constexpr std::int32_t kHeight = 2;
            constexpr std::size_t kBytesPerPixel = 4;

            ra::core::FrameUpdate frame{};
            frame.dirtyRect = ra::core::Rect{
                .x = 0,
                .y = 0,
                .width = kWidth,
                .height = kHeight,
            };
            frame.pixelsBgra.assign(
                static_cast<std::size_t>(kWidth * kHeight) * kBytesPerPixel,
                static_cast<std::uint8_t>(counter_++));
            return frame;
        }

    private:
        std::uint8_t counter_{1};
    };

    class MockInputInjector final : public ra::core::IInputInjector {
    public:
        void inject(const ra::core::InputEvent &event) override {
            std::visit(
                [](const auto &payload) {
                    using T = std::decay_t<decltype(payload)>;
                    if constexpr (std::is_same_v<T, ra::core::MouseMove>) {
                        std::cout << "[mock-input] MouseMove(" << payload.x << ", " << payload.y << ")\n";
                    } else if constexpr (std::is_same_v<T, ra::core::MouseButton>) {
                        std::cout << "[mock-input] MouseButton(pressed=" << payload.pressed << ")\n";
                    } else if constexpr (std::is_same_v<T, ra::core::KeyEvent>) {
                        std::cout << "[mock-input] KeyEvent(code=" << payload.keyCode
                                << ", pressed=" << payload.pressed << ")\n";
                    }
                },
                event);
        }
    };
} // namespace ra::agent
