#pragma once

#include <cstdint>

namespace ra::agent {
    enum class MappedKeyKind : std::uint8_t {
        None = 0,
        VirtualKey,
        Unicode,
    };

    struct MappedKey {
        MappedKeyKind kind{MappedKeyKind::None};
        std::uint16_t code{0U};
    };

    inline constexpr std::uint32_t kSdlScancodeMask = 0x40000000U;

    [[nodiscard]] constexpr MappedKey mapSdlKey(std::uint32_t sdlKey) noexcept {
        if (sdlKey >= static_cast<std::uint32_t>('a') &&
            sdlKey <= static_cast<std::uint32_t>('z')) {
            return MappedKey{
                .kind = MappedKeyKind::VirtualKey,
                .code = static_cast<std::uint16_t>(
                    'A' + (sdlKey - static_cast<std::uint32_t>('a'))),
            };
        }
        if (sdlKey >= static_cast<std::uint32_t>('0') &&
            sdlKey <= static_cast<std::uint32_t>('9')) {
            return MappedKey{
                .kind = MappedKeyKind::VirtualKey,
                .code = static_cast<std::uint16_t>(sdlKey),
            };
        }

        switch (sdlKey) {
            case 8U: return {MappedKeyKind::VirtualKey, 0x08U};    // VK_BACK
            case 9U: return {MappedKeyKind::VirtualKey, 0x09U};    // VK_TAB
            case 13U: return {MappedKeyKind::VirtualKey, 0x0DU};   // VK_RETURN
            case 27U: return {MappedKeyKind::VirtualKey, 0x1BU};   // VK_ESCAPE
            case 32U: return {MappedKeyKind::VirtualKey, 0x20U};   // VK_SPACE
            case 127U: return {MappedKeyKind::VirtualKey, 0x2EU};  // VK_DELETE

            // Физические OEM-клавиши US-раскладки (Shift передаётся отдельно)
            case static_cast<std::uint32_t>(';'):
                return {MappedKeyKind::VirtualKey, 0xBAU};         // VK_OEM_1
            case static_cast<std::uint32_t>('='):
                return {MappedKeyKind::VirtualKey, 0xBBU};         // VK_OEM_PLUS
            case static_cast<std::uint32_t>(','):
                return {MappedKeyKind::VirtualKey, 0xBCU};         // VK_OEM_COMMA
            case static_cast<std::uint32_t>('-'):
                return {MappedKeyKind::VirtualKey, 0xBDU};         // VK_OEM_MINUS
            case static_cast<std::uint32_t>('.'):
                return {MappedKeyKind::VirtualKey, 0xBEU};         // VK_OEM_PERIOD
            case static_cast<std::uint32_t>('/'):
                return {MappedKeyKind::VirtualKey, 0xBFU};         // VK_OEM_2
            case static_cast<std::uint32_t>('`'):
                return {MappedKeyKind::VirtualKey, 0xC0U};         // VK_OEM_3
            case static_cast<std::uint32_t>('['):
                return {MappedKeyKind::VirtualKey, 0xDBU};         // VK_OEM_4
            case static_cast<std::uint32_t>('\\'):
                return {MappedKeyKind::VirtualKey, 0xDCU};         // VK_OEM_5
            case static_cast<std::uint32_t>(']'):
                return {MappedKeyKind::VirtualKey, 0xDDU};         // VK_OEM_6
            case static_cast<std::uint32_t>('\''):
                return {MappedKeyKind::VirtualKey, 0xDEU};         // VK_OEM_7

            // Навигация и редактирование
            case 0x40000049U: return {MappedKeyKind::VirtualKey, 0x2DU}; // VK_INSERT
            case 0x4000004AU: return {MappedKeyKind::VirtualKey, 0x24U}; // VK_HOME
            case 0x4000004BU: return {MappedKeyKind::VirtualKey, 0x21U}; // VK_PRIOR
            case 0x4000004CU: return {MappedKeyKind::VirtualKey, 0x2EU}; // SDLK_DELETE -> VK_DELETE
            case 0x4000004DU: return {MappedKeyKind::VirtualKey, 0x23U}; // VK_END
            case 0x4000004EU: return {MappedKeyKind::VirtualKey, 0x22U}; // VK_NEXT
            case 0x4000004FU: return {MappedKeyKind::VirtualKey, 0x27U}; // VK_RIGHT
            case 0x40000050U: return {MappedKeyKind::VirtualKey, 0x25U}; // VK_LEFT
            case 0x40000051U: return {MappedKeyKind::VirtualKey, 0x28U}; // VK_DOWN
            case 0x40000052U: return {MappedKeyKind::VirtualKey, 0x26U}; // VK_UP

            // Numpad
            case 0x40000054U: return {MappedKeyKind::VirtualKey, 0x6FU}; // SDLK_KP_DIVIDE -> VK_DIVIDE
            case 0x40000055U: return {MappedKeyKind::VirtualKey, 0x6AU}; // SDLK_KP_MULTIPLY -> VK_MULTIPLY
            case 0x40000056U: return {MappedKeyKind::VirtualKey, 0x6DU}; // SDLK_KP_MINUS -> VK_SUBTRACT
            case 0x40000057U: return {MappedKeyKind::VirtualKey, 0x6BU}; // SDLK_KP_PLUS -> VK_ADD
            case 0x40000058U: return {MappedKeyKind::VirtualKey, 0x0DU}; // SDLK_KP_ENTER -> VK_RETURN
            case 0x40000062U: return {MappedKeyKind::VirtualKey, 0x60U}; // SDLK_KP_0 -> VK_NUMPAD0
            case 0x40000063U: return {MappedKeyKind::VirtualKey, 0x6EU}; // SDLK_KP_PERIOD -> VK_DECIMAL

            // Модификаторы
            case 0x400000E0U: return {MappedKeyKind::VirtualKey, 0xA2U}; // VK_LCONTROL
            case 0x400000E1U: return {MappedKeyKind::VirtualKey, 0xA0U}; // VK_LSHIFT
            case 0x400000E2U: return {MappedKeyKind::VirtualKey, 0xA4U}; // VK_LMENU
            case 0x400000E4U: return {MappedKeyKind::VirtualKey, 0xA3U}; // VK_RCONTROL
            case 0x400000E5U: return {MappedKeyKind::VirtualKey, 0xA1U}; // VK_RSHIFT
            case 0x400000E6U: return {MappedKeyKind::VirtualKey, 0xA5U}; // VK_RMENU
            default:
                break;
        }

        // SDLK_KP_1..SDLK_KP_9 идут подряд (0x40000059..0x40000061)
        if (sdlKey >= 0x40000059U && sdlKey <= 0x40000061U) {
            return {
                MappedKeyKind::VirtualKey,
                static_cast<std::uint16_t>(0x61U + (sdlKey - 0x40000059U)), // VK_NUMPAD1..9
            };
        }

        // F1..F12
        if (sdlKey >= 0x4000003AU && sdlKey <= 0x40000045U) {
            return {
                MappedKeyKind::VirtualKey,
                static_cast<std::uint16_t>(0x70U + (sdlKey - 0x4000003AU)), // VK_F1..F12
            };
        }

        // Не-ASCII BMP Unicode (например, кириллица 0x0410..0x044F, 'Ё'/'ё') без SDLK_SCANCODE_MASK
        if ((sdlKey & kSdlScancodeMask) == 0U &&
            sdlKey > 0x7FU && sdlKey <= 0xFFFFU &&
            !(sdlKey >= 0xD800U && sdlKey <= 0xDFFFU)) {
            return {
                MappedKeyKind::Unicode,
                static_cast<std::uint16_t>(sdlKey),
            };
        }

        return {};
    }
} // namespace ra::agent
