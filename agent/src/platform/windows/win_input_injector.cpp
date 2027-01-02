#include "platform/windows/win_input_injector.hpp"
#include "ra/agent/key_mapping.hpp"

#include <windows.h>

#include <algorithm>
#include <variant>

namespace ra::agent::win {
    namespace {
        [[nodiscard]] LONG toNormalizedCoord(std::int32_t coord, std::int32_t extent) noexcept {
            if (extent <= 1) {
                return 0;
            }
            const auto clamped = std::clamp<std::int64_t>(coord, 0, extent - 1);
            return static_cast<LONG>((clamped * 65535) / static_cast<std::int64_t>(extent - 1));
        }
    } // namespace

    WinInputInjector::WinInputInjector(
        std::int32_t initialWidth,
        std::int32_t initialHeight) noexcept
        : width_(std::max(initialWidth, 1)),
          height_(std::max(initialHeight, 1)) {
    }

    void WinInputInjector::updateScreenSize(ra::core::ScreenSize size) noexcept {
        if (size.width > 0 && size.height > 0) {
            width_.store(size.width, std::memory_order_relaxed);
            height_.store(size.height, std::memory_order_relaxed);
        }
    }

    void WinInputInjector::inject(const ra::core::InputEvent &event) {
        INPUT input{};

        if (const auto *move = std::get_if<ra::core::MouseMove>(&event)) {
            input.type = INPUT_MOUSE;
            input.mi.dx = toNormalizedCoord(move->x, width_.load(std::memory_order_relaxed));
            input.mi.dy = toNormalizedCoord(move->y, height_.load(std::memory_order_relaxed));
            input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
            (void) SendInput(1U, &input, sizeof(INPUT));
            return;
        }

        if (const auto *btn = std::get_if<ra::core::MouseButton>(&event)) {
            input.type = INPUT_MOUSE;
            switch (btn->button) {
                case ra::core::MouseButtonId::Left:
                    input.mi.dwFlags = btn->pressed ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
                    break;
                case ra::core::MouseButtonId::Right:
                    input.mi.dwFlags = btn->pressed ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
                    break;
                case ra::core::MouseButtonId::Middle:
                    input.mi.dwFlags = btn->pressed ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
                    break;
            }
            (void) SendInput(1U, &input, sizeof(INPUT));
            return;
        }

        if (const auto *key = std::get_if<ra::core::KeyEvent>(&event)) {
            const auto mapped = ra::agent::mapSdlKey(key->keyCode);
            if (mapped.kind == ra::agent::MappedKeyKind::None) {
                return;
            }

            if (mapped.kind == ra::agent::MappedKeyKind::VirtualKey) {
                const WORD vk = static_cast<WORD>(mapped.code);
                std::uint8_t modBit = 0U;
                if (vk == VK_LCONTROL) {
                    modBit = 0x01U;
                } else if (vk == VK_RCONTROL) {
                    modBit = 0x02U;
                } else if (vk == VK_LMENU) {
                    modBit = 0x04U;
                } else if (vk == VK_RMENU) {
                    modBit = 0x08U;
                }
                if (modBit != 0U) {
                    if (key->pressed) {
                        heldModifiers_ = static_cast<std::uint8_t>(heldModifiers_ | modBit);
                    } else {
                        heldModifiers_ = static_cast<std::uint8_t>(heldModifiers_ & ~modBit);
                    }
                }

                input.type = INPUT_KEYBOARD;
                input.ki.wVk = vk;
                input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
                input.ki.dwFlags = key->pressed ? 0U : KEYEVENTF_KEYUP;
                (void) SendInput(1U, &input, sizeof(INPUT));
                return;
            }

            if (heldModifiers_ != 0U) {
                return;
            }
            input.type = INPUT_KEYBOARD;
            input.ki.wVk = 0U;
            input.ki.wScan = static_cast<WORD>(mapped.code);
            input.ki.dwFlags =
                    KEYEVENTF_UNICODE | (key->pressed ? 0U : KEYEVENTF_KEYUP);
            (void) SendInput(1U, &input, sizeof(INPUT));
        }
    }
} // namespace ra::agent::win
