#pragma once

#include <atomic>

#include "ra/core/input_injector.hpp"
#include "ra/core/screen_capturer.hpp"

namespace ra::agent::win {
    class WinInputInjector final : public ra::core::IInputInjector {
    public:
        WinInputInjector(std::int32_t initialWidth, std::int32_t initialHeight) noexcept;

        void updateScreenSize(ra::core::ScreenSize size) noexcept;

        void inject(const ra::core::InputEvent &event) override;

    private:
        std::atomic<std::int32_t> width_{1};
        std::atomic<std::int32_t> height_{1};
        std::uint8_t heldModifiers_{0U};
    };
} // namespace ra::agent::win
