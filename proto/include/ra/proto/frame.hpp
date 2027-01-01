#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ra::proto {
    inline constexpr std::uint16_t kFrameMagic = 0x5241U; // "RA"
    inline constexpr std::uint8_t kProtocolVersion = 1U;
    inline constexpr std::size_t kFrameHeaderSize = 8U;
    inline constexpr std::size_t kMaxPayloadSize = 16U * 1024U * 1024U; // 16 MiB

    enum class MessageType : std::uint8_t {
        Handshake = 1,
        FrameUpdate = 2,
        InputEvent = 3,
        Ping = 4,
        Pong = 5,
        CloseSession = 6,
        FrameMove = 7
    };

    enum class ProtocolError : std::uint8_t {
        None = 0,
        InvalidMagic,
        UnsupportedVersion,
        UnknownMessageType,
        PayloadTooLarge,
        TruncatedPayload,
        TrailingBytes,
        InvalidEnumValue,
        TokenTooLong,
        InvalidDimensions,
        PixelBufferSizeMismatch,
    };

    struct FrameHeader {
        std::uint16_t magic{kFrameMagic};
        std::uint8_t version{kProtocolVersion};
        MessageType type{MessageType::Ping};
        std::uint32_t payloadLength{0};
    };

    struct FrameView {
        FrameHeader header{};
        std::span<const std::uint8_t> payload{};
    };

    enum class DecodeFrameStatus : std::uint8_t {
        Ok,
        NeedMoreData,
        Error,
    };

    struct DecodeFrameResult {
        DecodeFrameStatus status{DecodeFrameStatus::NeedMoreData};
        ProtocolError error{ProtocolError::None};
        FrameView frame{};
        std::size_t bytesConsumed{0};
    };

    [[nodiscard]] bool isValidMessageType(std::uint8_t raw) noexcept;

    [[nodiscard]] ProtocolError encodeFrame(
        MessageType type,
        std::span<const std::uint8_t> payload,
        std::vector<std::uint8_t> &outBuffer);

    [[nodiscard]] DecodeFrameResult tryDecodeFrame(
        std::span<const std::uint8_t> input) noexcept;
} // namespace ra::proto
