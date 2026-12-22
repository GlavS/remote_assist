#pragma once

#include <cstdint>
#include <variant>

namespace ra::core {
    struct MouseMove {
        std::int32_t x{0};
        std::int32_t y{0};
    };

    enum class MouseButtonId : std::uint8_t {
        Left,
        Right,
        Middle
    };

    struct MouseButton {
        MouseButtonId button{MouseButtonId::Left};
        bool pressed{false};
    };

    struct KeyEvent {
        std::uint32_t keyCode{0};
        bool pressed{false};
    };

    using InputEvent = std::variant<MouseMove, MouseButton, KeyEvent>;

    class IInputInjector {
    public:
        virtual ~IInputInjector() = default;

        virtual void inject(const InputEvent &event) = 0;
    };
} // namespace ra::core
