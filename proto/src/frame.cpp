#include "ra/proto/frame.hpp"

#include <array>
#include <cstring>

namespace ra::proto {
    namespace {
        void writeBe16(std::uint8_t *dst, std::uint16_t value) noexcept {
            dst[0] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
            dst[1] = static_cast<std::uint8_t>(value & 0xFFU);
        }

        void writeBe32(std::uint8_t *dst, std::uint32_t value) noexcept {
            dst[0] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
            dst[1] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
            dst[2] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
            dst[3] = static_cast<std::uint8_t>(value & 0xFFU);
        }

        [[nodiscard]] std::uint16_t readBe16(const std::uint8_t *src) noexcept {
            const std::uint32_t b0 = src[0];
            const std::uint32_t b1 = src[1];
            return static_cast<std::uint16_t>((b0 << 8U) | b1);
        }

        [[nodiscard]] std::uint32_t readBe32(const std::uint8_t *src) noexcept {
            const std::uint32_t b0 = src[0];
            const std::uint32_t b1 = src[1];
            const std::uint32_t b2 = src[2];
            const std::uint32_t b3 = src[3];
            return (b0 << 24U) | (b1 << 16U) | (b2 << 8U) | b3;
        }

        [[nodiscard]] DecodeFrameResult makeError(ProtocolError err) noexcept {
            return DecodeFrameResult{
                .status = DecodeFrameStatus::Error,
                .error = err,
                .frame = {},
                .bytesConsumed = 0,
            };
        }
    } // namespace

    bool isValidMessageType(std::uint8_t raw) noexcept {
        switch (static_cast<MessageType>(raw)) {
            case MessageType::Handshake:
            case MessageType::FrameUpdate:
            case MessageType::InputEvent:
            case MessageType::Ping:
            case MessageType::Pong:
            case MessageType::CloseSession:
            case MessageType::FrameMove:
                return true;
        }
        return false;
    }

    ProtocolError encodeFrame(
        MessageType type,
        std::span<const std::uint8_t> payload,
        std::vector<std::uint8_t> &outBuffer) {
        if (!isValidMessageType(static_cast<std::uint8_t>(type))) {
            return ProtocolError::UnknownMessageType;
        }
        if (payload.size() > kMaxPayloadSize) {
            return ProtocolError::PayloadTooLarge;
        }

        std::array<std::uint8_t, kFrameHeaderSize> headerBytes{};
        writeBe16(headerBytes.data(), kFrameMagic);
        headerBytes[2] = kProtocolVersion;
        headerBytes[3] = static_cast<std::uint8_t>(type);
        writeBe32(headerBytes.data() + 4U, static_cast<std::uint32_t>(payload.size()));

        const std::size_t oldSize = outBuffer.size();
        outBuffer.resize(oldSize + kFrameHeaderSize + payload.size());
        std::memcpy(outBuffer.data() + oldSize, headerBytes.data(), kFrameHeaderSize);
        if (!payload.empty()) {
            std::memcpy(
                outBuffer.data() + oldSize + kFrameHeaderSize,
                payload.data(),
                payload.size());
        }
        return ProtocolError::None;
    }

    DecodeFrameResult tryDecodeFrame(std::span<const std::uint8_t> input) noexcept {
        if (input.size() < kFrameHeaderSize) {
            return DecodeFrameResult{
                .status = DecodeFrameStatus::NeedMoreData,
                .error = ProtocolError::None,
                .frame = {},
                .bytesConsumed = 0,
            };
        }

        const std::uint16_t magic = readBe16(input.data());
        if (magic != kFrameMagic) {
            return makeError(ProtocolError::InvalidMagic);
        }

        const std::uint8_t version = input[2];
        if (version != kProtocolVersion) {
            return makeError(ProtocolError::UnsupportedVersion);
        }

        const std::uint8_t rawType = input[3];
        if (!isValidMessageType(rawType)) {
            return makeError(ProtocolError::UnknownMessageType);
        }

        const std::uint32_t payloadLen = readBe32(input.data() + 4U);
        if (static_cast<std::size_t>(payloadLen) > kMaxPayloadSize) {
            return makeError(ProtocolError::PayloadTooLarge);
        }

        const std::size_t totalSize = kFrameHeaderSize + static_cast<std::size_t>(payloadLen);
        if (input.size() < totalSize) {
            return DecodeFrameResult{
                .status = DecodeFrameStatus::NeedMoreData,
                .error = ProtocolError::None,
                .frame = {},
                .bytesConsumed = 0,
            };
        }

        FrameHeader header{
            .magic = magic,
            .version = version,
            .type = static_cast<MessageType>(rawType),
            .payloadLength = payloadLen,
        };

        return DecodeFrameResult{
            .status = DecodeFrameStatus::Ok,
            .error = ProtocolError::None,
            .frame = FrameView{
                .header = header,
                .payload = input.subspan(kFrameHeaderSize, static_cast<std::size_t>(payloadLen)),
            },
            .bytesConsumed = totalSize,
        };
    }
} // namespace ra::proto
