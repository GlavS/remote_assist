#include "ra/proto/messages.hpp"

#include <bit>
#include <cstring>
#include <type_traits>

namespace ra::proto {
    namespace {
        enum class InputEventKind : std::uint8_t {
            MouseMove = 1,
            MouseButton = 2,
            KeyEvent = 3,
        };

        class ByteWriter {
        public:
            explicit ByteWriter(std::vector<std::uint8_t> &buffer) noexcept : buf_(buffer) {
            }

            void writeU8(std::uint8_t v) const {
                buf_.push_back(v);
            }

            void writeBool(bool v) const {
                writeU8(v ? 1U : 0U);
            }

            void writeBe16(std::uint16_t v) const {
                writeU8(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
                writeU8(static_cast<std::uint8_t>(v & 0xFFU));
            }

            void writeBe32(std::uint32_t v) const {
                writeU8(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
                writeU8(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
                writeU8(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
                writeU8(static_cast<std::uint8_t>(v & 0xFFU));
            }

            void writeBeI32(std::int32_t v) const {
                writeBe32(std::bit_cast<std::uint32_t>(v));
            }

            void writeBe64(std::uint64_t v) const {
                for (unsigned shift = 56U;; shift -= 8U) {
                    writeU8(static_cast<std::uint8_t>((v >> shift) & 0xFFU));
                    if (shift == 0U) {
                        break;
                    }
                }
            }

            void writeBytes(std::span<const std::uint8_t> bytes) const {
                if (bytes.empty()) {
                    return;
                }
                const std::size_t oldSize = buf_.size();
                buf_.resize(oldSize + bytes.size());
                std::memcpy(buf_.data() + oldSize, bytes.data(), bytes.size());
            }

        private:
            std::vector<std::uint8_t> &buf_;
        };

        class ByteReader {
        public:
            explicit ByteReader(std::span<const std::uint8_t> data) noexcept : data_(data) {
            }

            [[nodiscard]] bool empty() const noexcept {
                return offset_ == data_.size();
            }

            [[nodiscard]] std::size_t remaining() const noexcept {
                return data_.size() - offset_;
            }

            [[nodiscard]] bool readU8(std::uint8_t &out) noexcept {
                if (remaining() < 1U) {
                    return false;
                }
                out = data_[offset_];
                offset_ += 1U;
                return true;
            }

            [[nodiscard]] bool readBool(bool &out, ProtocolError &err) noexcept {
                std::uint8_t raw = 0U;
                if (!readU8(raw)) {
                    err = ProtocolError::TruncatedPayload;
                    return false;
                }
                if (raw > 1U) {
                    err = ProtocolError::InvalidEnumValue;
                    return false;
                }
                out = (raw == 1U);
                return true;
            }

            [[nodiscard]] bool readBe16(std::uint16_t &out) noexcept {
                if (remaining() < 2U) {
                    return false;
                }
                const std::uint32_t b0 = data_[offset_];
                const std::uint32_t b1 = data_[offset_ + 1U];
                out = static_cast<std::uint16_t>((b0 << 8U) | b1);
                offset_ += 2U;
                return true;
            }

            [[nodiscard]] bool readBe32(std::uint32_t &out) noexcept {
                if (remaining() < 4U) {
                    return false;
                }
                const std::uint32_t b0 = data_[offset_];
                const std::uint32_t b1 = data_[offset_ + 1U];
                const std::uint32_t b2 = data_[offset_ + 2U];
                const std::uint32_t b3 = data_[offset_ + 3U];
                out = (b0 << 24U) | (b1 << 16U) | (b2 << 8U) | b3;
                offset_ += 4U;
                return true;
            }

            [[nodiscard]] bool readBeI32(std::int32_t &out) noexcept {
                std::uint32_t raw = 0U;
                if (!readBe32(raw)) {
                    return false;
                }
                out = std::bit_cast<std::int32_t>(raw);
                return true;
            }

            [[nodiscard]] bool readBe64(std::uint64_t &out) noexcept {
                if (remaining() < 8U) {
                    return false;
                }
                std::uint64_t acc = 0U;
                for (std::size_t i = 0; i < 8U; ++i) {
                    acc = (acc << 8U) | static_cast<std::uint64_t>(data_[offset_ + i]);
                }
                out = acc;
                offset_ += 8U;
                return true;
            }

            [[nodiscard]] bool readBytes(std::size_t count, std::span<const std::uint8_t> &out) noexcept {
                if (remaining() < count) {
                    return false;
                }
                out = data_.subspan(offset_, count);
                offset_ += count;
                return true;
            }

        private:
            std::span<const std::uint8_t> data_{};
            std::size_t offset_{0};
        };

        [[nodiscard]] bool isValidRole(std::uint8_t raw) noexcept {
            return raw == static_cast<std::uint8_t>(ClientRole::Agent) ||
                   raw == static_cast<std::uint8_t>(ClientRole::Viewer);
        }

        [[nodiscard]] bool isValidCodec(std::uint8_t raw) noexcept {
            return raw == static_cast<std::uint8_t>(CompressionCodec::None) ||
                   raw == static_cast<std::uint8_t>(CompressionCodec::Lz4) ||
                   raw == static_cast<std::uint8_t>(CompressionCodec::Zstd) ||
                   raw == static_cast<std::uint8_t>(CompressionCodec::Jpeg);
        }

        [[nodiscard]] bool isValidMouseButtonId(std::uint8_t raw) noexcept {
            return raw == static_cast<std::uint8_t>(ra::core::MouseButtonId::Left) ||
                   raw == static_cast<std::uint8_t>(ra::core::MouseButtonId::Right) ||
                   raw == static_cast<std::uint8_t>(ra::core::MouseButtonId::Middle);
        }

        [[nodiscard]] DecodeResult<ProtocolMessage> decodeHandshake(ByteReader &reader) {
            std::uint8_t rawRole = 0U;
            std::uint16_t tokenLen = 0U;
            if (!reader.readU8(rawRole) || !reader.readBe16(tokenLen)) {
                return {ProtocolError::TruncatedPayload, {}};
            }
            if (!isValidRole(rawRole)) {
                return {ProtocolError::InvalidEnumValue, {}};
            }
            const auto tokenSize = static_cast<std::size_t>(tokenLen);
            if (tokenSize > kMaxTokenLength) {
                return {ProtocolError::TokenTooLong, {}};
            }
            std::span<const std::uint8_t> tokenBytes{};
            if (!reader.readBytes(tokenSize, tokenBytes)) {
                return {ProtocolError::TruncatedPayload, {}};
            }
            if (!reader.empty()) {
                return {ProtocolError::TrailingBytes, {}};
            }
            HandshakeMessage msg{
                .role = static_cast<ClientRole>(rawRole),
                .token = std::string(
                    reinterpret_cast<const char *>(tokenBytes.data()),
                    tokenBytes.size()),
            };
            return {ProtocolError::None, msg};
        }

        [[nodiscard]] bool isValidMoveRect(
            const ra::core::MoveRect &mv,
            std::uint16_t screenWidth,
            std::uint16_t screenHeight) noexcept {
            constexpr auto maxDim = static_cast<std::int32_t>(kMaxDimension);
            const auto &dst = mv.dstRect;
            if (dst.width <= 0 || dst.height <= 0 ||
                dst.width > maxDim || dst.height > maxDim) {
                return false;
            }
            const auto maxW = static_cast<std::int64_t>(screenWidth);
            const auto maxH = static_cast<std::int64_t>(screenHeight);
            const auto srcX = static_cast<std::int64_t>(mv.srcX);
            const auto srcY = static_cast<std::int64_t>(mv.srcY);
            const auto dstX = static_cast<std::int64_t>(dst.x);
            const auto dstY = static_cast<std::int64_t>(dst.y);
            const auto w = static_cast<std::int64_t>(dst.width);
            const auto h = static_cast<std::int64_t>(dst.height);

            return srcX >= 0 && srcY >= 0 && srcX + w <= maxW && srcY + h <= maxH &&
                   dstX >= 0 && dstY >= 0 && dstX + w <= maxW && dstY + h <= maxH;
        }

        [[nodiscard]] DecodeResult<ProtocolMessage> decodeFrameMove(ByteReader &reader) {
            FrameMoveMessage msg{};
            std::uint16_t moveCount = 0U;
            if (!reader.readBe16(msg.screenWidth) ||
                !reader.readBe16(msg.screenHeight) ||
                !reader.readBe16(moveCount)) {
                return {ProtocolError::TruncatedPayload, {}};
            }
            if (msg.screenWidth == 0U || msg.screenHeight == 0U ||
                msg.screenWidth > kMaxDimension || msg.screenHeight > kMaxDimension ||
                moveCount == 0U || static_cast<std::size_t>(moveCount) > kMaxMoveRects) {
                return {ProtocolError::InvalidDimensions, {}};
            }

            msg.moves.reserve(static_cast<std::size_t>(moveCount));
            for (std::uint16_t i = 0U; i < moveCount; ++i) {
                ra::core::MoveRect mv{};
                if (!reader.readBeI32(mv.srcX) ||
                    !reader.readBeI32(mv.srcY) ||
                    !reader.readBeI32(mv.dstRect.x) ||
                    !reader.readBeI32(mv.dstRect.y) ||
                    !reader.readBeI32(mv.dstRect.width) ||
                    !reader.readBeI32(mv.dstRect.height)) {
                    return {ProtocolError::TruncatedPayload, {}};
                }
                if (!isValidMoveRect(mv, msg.screenWidth, msg.screenHeight)) {
                    return {ProtocolError::InvalidDimensions, {}};
                }
                msg.moves.push_back(mv);
            }
            if (!reader.empty()) {
                return {ProtocolError::TrailingBytes, {}};
            }
            return {ProtocolError::None, std::move(msg)};
        }

        [[nodiscard]] DecodeResult<ProtocolMessage> decodeFrameUpdate(ByteReader &reader) {
            FrameUpdateMessage msg{};
            std::uint8_t rawCodec = 0U;
            std::uint32_t dataLen = 0U;
            if (!reader.readBe16(msg.screenWidth) ||
                !reader.readBe16(msg.screenHeight) ||
                !reader.readU8(rawCodec) ||
                !reader.readBeI32(msg.update.dirtyRect.x) ||
                !reader.readBeI32(msg.update.dirtyRect.y) ||
                !reader.readBeI32(msg.update.dirtyRect.width) ||
                !reader.readBeI32(msg.update.dirtyRect.height) ||
                !reader.readBe32(dataLen)) {
                return {ProtocolError::TruncatedPayload, {}};
            }
            if (!isValidCodec(rawCodec)) {
                return {ProtocolError::InvalidEnumValue, {}};
            }
            msg.compression = static_cast<CompressionCodec>(rawCodec);

            constexpr auto maxDim = static_cast<std::int32_t>(kMaxDimension);
            const auto &r = msg.update.dirtyRect;
            if (msg.screenWidth == 0U || msg.screenHeight == 0U ||
                msg.screenWidth > kMaxDimension || msg.screenHeight > kMaxDimension ||
                r.width < 0 || r.height < 0 || r.width > maxDim || r.height > maxDim) {
                return {ProtocolError::InvalidDimensions, {}};
            }

            std::span<const std::uint8_t> pixelSpan{};
            if (!reader.readBytes(static_cast<std::size_t>(dataLen), pixelSpan)) {
                return {ProtocolError::TruncatedPayload, {}};
            }
            if (!reader.empty()) {
                return {ProtocolError::TrailingBytes, {}};
            }

            if (msg.compression == CompressionCodec::None) {
                const auto w = static_cast<std::size_t>(r.width);
                const auto h = static_cast<std::size_t>(r.height);
                if (pixelSpan.size() != w * h * 4U) {
                    return {ProtocolError::PixelBufferSizeMismatch, {}};
                }
            }

            msg.update.pixelsBgra.assign(pixelSpan.begin(), pixelSpan.end());
            return {ProtocolError::None, msg};
        }

        [[nodiscard]] DecodeResult<ProtocolMessage> decodeInputEvent(ByteReader &reader) {
            std::uint8_t rawKind = 0U;
            if (!reader.readU8(rawKind)) {
                return {ProtocolError::TruncatedPayload, {}};
            }
            switch (static_cast<InputEventKind>(rawKind)) {
                case InputEventKind::MouseMove: {
                    ra::core::MouseMove ev{};
                    if (!reader.readBeI32(ev.x) || !reader.readBeI32(ev.y)) {
                        return {ProtocolError::TruncatedPayload, {}};
                    }
                    if (!reader.empty()) {
                        return {ProtocolError::TrailingBytes, {}};
                    }
                    return {ProtocolError::None, InputEventMessage{.event = ev}};
                }
                case InputEventKind::MouseButton: {
                    std::uint8_t rawBtn = 0U;
                    bool pressed = false;
                    ProtocolError err = ProtocolError::None;
                    if (!reader.readU8(rawBtn)) {
                        return {ProtocolError::TruncatedPayload, {}};
                    }
                    if (!isValidMouseButtonId(rawBtn)) {
                        return {ProtocolError::InvalidEnumValue, {}};
                    }
                    if (!reader.readBool(pressed, err)) {
                        return {err, {}};
                    }
                    if (!reader.empty()) {
                        return {ProtocolError::TrailingBytes, {}};
                    }
                    ra::core::MouseButton ev{
                        .button = static_cast<ra::core::MouseButtonId>(rawBtn),
                        .pressed = pressed,
                    };
                    return {ProtocolError::None, InputEventMessage{.event = ev}};
                }
                case InputEventKind::KeyEvent: {
                    ra::core::KeyEvent ev{};
                    ProtocolError err = ProtocolError::None;
                    if (!reader.readBe32(ev.keyCode)) {
                        return {ProtocolError::TruncatedPayload, {}};
                    }
                    if (!reader.readBool(ev.pressed, err)) {
                        return {err, {}};
                    }
                    if (!reader.empty()) {
                        return {ProtocolError::TrailingBytes, {}};
                    }
                    return {ProtocolError::None, InputEventMessage{.event = ev}};
                }
            }
            return {ProtocolError::InvalidEnumValue, {}};
        }
    } // namespace
    ProtocolError serializeMessage(
        const ProtocolMessage &message,
        std::vector<std::uint8_t> &outFrameBytes) {
        std::vector<std::uint8_t> payload;
        ByteWriter writer(payload);
        MessageType msgType = MessageType::Ping;
        ProtocolError validationErr = ProtocolError::None;

        std::visit(
            [&]<typename T0>(const T0 &msg) {
                using T = std::decay_t<T0>;
                if constexpr (std::is_same_v<T, HandshakeMessage>) {
                    msgType = MessageType::Handshake;
                    if (!isValidRole(static_cast<std::uint8_t>(msg.role))) {
                        validationErr = ProtocolError::InvalidEnumValue;
                        return;
                    }
                    if (msg.token.size() > kMaxTokenLength) {
                        validationErr = ProtocolError::TokenTooLong;
                        return;
                    }
                    writer.writeU8(static_cast<std::uint8_t>(msg.role));
                    writer.writeBe16(static_cast<std::uint16_t>(msg.token.size()));
                    const auto tokenSpan = std::span<const std::uint8_t>(
                        reinterpret_cast<const std::uint8_t *>(msg.token.data()),
                        msg.token.size());
                    writer.writeBytes(tokenSpan);
                } else if constexpr (std::is_same_v<T, FrameUpdateMessage>) {
                    msgType = MessageType::FrameUpdate;
                    if (!isValidCodec(static_cast<std::uint8_t>(msg.compression))) {
                        validationErr = ProtocolError::InvalidEnumValue;
                        return;
                    }
                    constexpr auto maxDim = static_cast<std::int32_t>(kMaxDimension);
                    const auto &r = msg.update.dirtyRect;
                    if (msg.screenWidth == 0U || msg.screenHeight == 0U ||
                        msg.screenWidth > kMaxDimension || msg.screenHeight > kMaxDimension ||
                        r.width < 0 || r.height < 0 || r.width > maxDim || r.height > maxDim) {
                        validationErr = ProtocolError::InvalidDimensions;
                        return;
                    }
                    if (msg.compression == CompressionCodec::None) {
                        const auto w = static_cast<std::size_t>(r.width);
                        const auto h = static_cast<std::size_t>(r.height);
                        if (msg.update.pixelsBgra.size() != w * h * 4U) {
                            validationErr = ProtocolError::PixelBufferSizeMismatch;
                            return;
                        }
                    }
                    if (msg.update.pixelsBgra.size() > kMaxPayloadSize) {
                        validationErr = ProtocolError::PayloadTooLarge;
                        return;
                    }
                    writer.writeBe16(msg.screenWidth);
                    writer.writeBe16(msg.screenHeight);
                    writer.writeU8(static_cast<std::uint8_t>(msg.compression));
                    writer.writeBeI32(r.x);
                    writer.writeBeI32(r.y);
                    writer.writeBeI32(r.width);
                    writer.writeBeI32(r.height);
                    writer.writeBe32(static_cast<std::uint32_t>(msg.update.pixelsBgra.size()));
                    writer.writeBytes(msg.update.pixelsBgra);
                } else if constexpr (std::is_same_v<T, InputEventMessage>) {
                    msgType = MessageType::InputEvent;
                    std::visit(
                        [&](const auto &ev) {
                            using E = std::decay_t<decltype(ev)>;
                            if constexpr (std::is_same_v<E, ra::core::MouseMove>) {
                                writer.writeU8(static_cast<std::uint8_t>(InputEventKind::MouseMove));
                                writer.writeBeI32(ev.x);
                                writer.writeBeI32(ev.y);
                            } else if constexpr (std::is_same_v<E, ra::core::MouseButton>) {
                                if (!isValidMouseButtonId(static_cast<std::uint8_t>(ev.button))) {
                                    validationErr = ProtocolError::InvalidEnumValue;
                                    return;
                                }
                                writer.writeU8(static_cast<std::uint8_t>(InputEventKind::MouseButton));
                                writer.writeU8(static_cast<std::uint8_t>(ev.button));
                                writer.writeBool(ev.pressed);
                            } else if constexpr (std::is_same_v<E, ra::core::KeyEvent>) {
                                writer.writeU8(static_cast<std::uint8_t>(InputEventKind::KeyEvent));
                                writer.writeBe32(ev.keyCode);
                                writer.writeBool(ev.pressed);
                            }
                        },
                        msg.event);
                } else if constexpr (std::is_same_v<T, PingMessage>) {
                    msgType = MessageType::Ping;
                    writer.writeBe64(msg.nonce);
                } else if constexpr (std::is_same_v<T, PongMessage>) {
                    msgType = MessageType::Pong;
                    writer.writeBe64(msg.nonce);
                } else if constexpr (std::is_same_v<T, CloseSessionMessage>) {
                    msgType = MessageType::CloseSession;
                    writer.writeBe16(msg.reasonCode);
                } else if constexpr (std::is_same_v<T, FrameMoveMessage>) {
                    msgType = MessageType::FrameMove;
                    if (msg.screenWidth == 0U || msg.screenHeight == 0U ||
                        msg.screenWidth > kMaxDimension || msg.screenHeight > kMaxDimension ||
                        msg.moves.empty() || msg.moves.size() > kMaxMoveRects) {
                        validationErr = ProtocolError::InvalidDimensions;
                        return;
                    }
                    for (const auto &mv: msg.moves) {
                        if (!isValidMoveRect(mv, msg.screenWidth, msg.screenHeight)) {
                            validationErr = ProtocolError::InvalidDimensions;
                            return;
                        }
                    }
                    writer.writeBe16(msg.screenWidth);
                    writer.writeBe16(msg.screenHeight);
                    writer.writeBe16(static_cast<std::uint16_t>(msg.moves.size()));
                    for (const auto &mv: msg.moves) {
                        writer.writeBeI32(mv.srcX);
                        writer.writeBeI32(mv.srcY);
                        writer.writeBeI32(mv.dstRect.x);
                        writer.writeBeI32(mv.dstRect.y);
                        writer.writeBeI32(mv.dstRect.width);
                        writer.writeBeI32(mv.dstRect.height);
                    }
                }
            },
            message);

        if (validationErr != ProtocolError::None) {
            return validationErr;
        }
        return encodeFrame(msgType, payload, outFrameBytes);
    }

    DecodeResult<ProtocolMessage> deserializeMessage(const FrameView &frame) {
        ByteReader reader(frame.payload);

        switch (frame.header.type) {
            case MessageType::Handshake:
                return decodeHandshake(reader);
            case MessageType::FrameUpdate:
                return decodeFrameUpdate(reader);
            case MessageType::InputEvent:
                return decodeInputEvent(reader);
            case MessageType::Ping: {
                PingMessage msg{};
                if (!reader.readBe64(msg.nonce)) {
                    return {ProtocolError::TruncatedPayload, {}};
                }
                if (!reader.empty()) {
                    return {ProtocolError::TrailingBytes, {}};
                }
                return {ProtocolError::None, msg};
            }
            case MessageType::Pong: {
                PongMessage msg{};
                if (!reader.readBe64(msg.nonce)) {
                    return {ProtocolError::TruncatedPayload, {}};
                }
                if (!reader.empty()) {
                    return {ProtocolError::TrailingBytes, {}};
                }
                return {ProtocolError::None, msg};
            }
            case MessageType::CloseSession: {
                CloseSessionMessage msg{};
                if (!reader.readBe16(msg.reasonCode)) {
                    return {ProtocolError::TruncatedPayload, {}};
                }
                if (!reader.empty()) {
                    return {ProtocolError::TrailingBytes, {}};
                }
                return {ProtocolError::None, msg};
            }
            case MessageType::FrameMove:
                return decodeFrameMove(reader);
        }

        return {ProtocolError::UnknownMessageType, {}};
    }
} // namespace ra::proto
