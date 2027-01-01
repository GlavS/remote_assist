#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "ra/core/input_injector.hpp"
#include "ra/core/screen_capturer.hpp"
#include "ra/proto/frame.hpp"

namespace ra::proto {
    inline constexpr std::size_t kMaxTokenLength = 128U;
    inline constexpr std::uint16_t kMaxDimension = 16384U;
    inline constexpr std::size_t kMaxMoveRects = 64U;

    enum class ClientRole : std::uint8_t {
        Agent = 1,
        Viewer = 2,
    };

    enum class CompressionCodec : std::uint8_t {
        None = 0,
        Lz4 = 1,
        Zstd = 2,
        Jpeg = 3
    };

    struct FrameMoveMessage {
        std::uint16_t screenWidth{0};
        std::uint16_t screenHeight{0};
        std::vector<ra::core::MoveRect> moves{};
    };

    struct HandshakeMessage {
        ClientRole role{ClientRole::Viewer};
        std::string token{};
    };

    struct FrameUpdateMessage {
        std::uint16_t screenWidth{0};
        std::uint16_t screenHeight{0};
        CompressionCodec compression{CompressionCodec::None};
        ra::core::FrameUpdate update{};
    };

    struct InputEventMessage {
        ra::core::InputEvent event{};
    };

    struct PingMessage {
        std::uint64_t nonce{0};
    };

    struct PongMessage {
        std::uint64_t nonce{0};
    };

    struct CloseSessionMessage {
        std::uint16_t reasonCode{0};
    };

    using ProtocolMessage = std::variant<
        HandshakeMessage,
        FrameUpdateMessage,
        InputEventMessage,
        PingMessage,
        PongMessage,
        CloseSessionMessage,
        FrameMoveMessage>;

    template<typename T>
    struct DecodeResult {
        ProtocolError error{ProtocolError::None};
        T value{};

        [[nodiscard]] bool ok() const noexcept {
            return error == ProtocolError::None;
        }
    };

    [[nodiscard]] ProtocolError serializeMessage(
        const ProtocolMessage &message,
        std::vector<std::uint8_t> &outFrameBytes);

    [[nodiscard]] DecodeResult<ProtocolMessage> deserializeMessage(
        const FrameView &frame);
} // namespace ra::proto
