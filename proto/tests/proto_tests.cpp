#include <cstdlib>
#include <iostream>
#include <span>
#include <variant>
#include <vector>

#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"

namespace {
    void require(bool condition, const char *expr, int line) {
        if (!condition) {
            std::cerr << "Test failed at line " << line << ": " << expr << '\n';
            std::exit(1);
        }
    }

#define RA_REQUIRE(cond) require((cond), #cond, __LINE__)

    void testRoundTripAllMessages() {
        std::vector<std::uint8_t> stream;

        const ra::proto::HandshakeMessage hs{
            .role = ra::proto::ClientRole::Agent,
            .token = "948-210-773",
        };
        const ra::proto::FrameUpdateMessage frameMsg{
            .screenWidth = 1920U,
            .screenHeight = 1080U,
            .compression = ra::proto::CompressionCodec::None,
            .update = ra::core::FrameUpdate{
                .dirtyRect = ra::core::Rect{.x = -10, .y = 20, .width = 2, .height = 2},
                .pixelsBgra = {
                    1, 2, 3, 255, 4, 5, 6, 255,
                    7, 8, 9, 255, 10, 11, 12, 255,
                },
            },
        };
        const ra::proto::InputEventMessage moveMsg{
            .event = ra::core::MouseMove{.x = -120, .y = 640},
        };
        const ra::proto::InputEventMessage btnMsg{
            .event = ra::core::MouseButton{
                .button = ra::core::MouseButtonId::Right,
                .pressed = true,
            },
        };
        const ra::proto::InputEventMessage keyMsg{
            .event = ra::core::KeyEvent{.keyCode = 0x0DU, .pressed = false},
        };
        const ra::proto::PingMessage pingMsg{.nonce = 0x0102030405060708ULL};
        const ra::proto::PongMessage pongMsg{.nonce = 0x0102030405060708ULL};
        const ra::proto::CloseSessionMessage closeMsg{.reasonCode = 42U};

        RA_REQUIRE(ra::proto::serializeMessage(hs, stream) == ra::proto::ProtocolError::None);
        RA_REQUIRE(ra::proto::serializeMessage(frameMsg, stream) == ra::proto::ProtocolError::None);
        RA_REQUIRE(ra::proto::serializeMessage(moveMsg, stream) == ra::proto::ProtocolError::None);
        RA_REQUIRE(ra::proto::serializeMessage(btnMsg, stream) == ra::proto::ProtocolError::None);
        RA_REQUIRE(ra::proto::serializeMessage(keyMsg, stream) == ra::proto::ProtocolError::None);
        RA_REQUIRE(ra::proto::serializeMessage(pingMsg, stream) == ra::proto::ProtocolError::None);
        RA_REQUIRE(ra::proto::serializeMessage(pongMsg, stream) == ra::proto::ProtocolError::None);
        RA_REQUIRE(ra::proto::serializeMessage(closeMsg, stream) == ra::proto::ProtocolError::None);

        std::vector<ra::proto::ProtocolMessage> decoded;
        std::span<const std::uint8_t> remaining(stream);
        while (!remaining.empty()) {
            const auto res = ra::proto::tryDecodeFrame(remaining);
            RA_REQUIRE(res.status == ra::proto::DecodeFrameStatus::Ok);
            const auto msgRes = ra::proto::deserializeMessage(res.frame);
            RA_REQUIRE(msgRes.ok());
            decoded.push_back(msgRes.value);
            remaining = remaining.subspan(res.bytesConsumed);
        }

        RA_REQUIRE(decoded.size() == 8U);

        const auto &outHs = std::get<ra::proto::HandshakeMessage>(decoded.at(0));
        RA_REQUIRE(outHs.role == ra::proto::ClientRole::Agent);
        RA_REQUIRE(outHs.token == "948-210-773");

        const auto &outFrame = std::get<ra::proto::FrameUpdateMessage>(decoded.at(1));
        RA_REQUIRE(outFrame.screenWidth == 1920U);
        RA_REQUIRE(outFrame.screenHeight == 1080U);
        RA_REQUIRE(outFrame.update.dirtyRect.x == -10);
        RA_REQUIRE(outFrame.update.pixelsBgra == frameMsg.update.pixelsBgra);

        const auto &outMove =
                std::get<ra::core::MouseMove>(std::get<ra::proto::InputEventMessage>(decoded.at(2)).event);
        RA_REQUIRE(outMove.x == -120 && outMove.y == 640);

        const auto &outBtn =
                std::get<ra::core::MouseButton>(std::get<ra::proto::InputEventMessage>(decoded.at(3)).event);
        RA_REQUIRE(outBtn.button == ra::core::MouseButtonId::Right && outBtn.pressed);

        const auto &outKey =
                std::get<ra::core::KeyEvent>(std::get<ra::proto::InputEventMessage>(decoded.at(4)).event);
        RA_REQUIRE(outKey.keyCode == 0x0DU && !outKey.pressed);

        RA_REQUIRE(std::get<ra::proto::PingMessage>(decoded.at(5)).nonce == 0x0102030405060708ULL);
        RA_REQUIRE(std::get<ra::proto::PongMessage>(decoded.at(6)).nonce == 0x0102030405060708ULL);
        RA_REQUIRE(std::get<ra::proto::CloseSessionMessage>(decoded.at(7)).reasonCode == 42U);
    }

    void testByteByBytePartialReads() {
        std::vector<std::uint8_t> wire;
        const ra::proto::HandshakeMessage hs{
            .role = ra::proto::ClientRole::Viewer,
            .token = "abc123",
        };
        RA_REQUIRE(ra::proto::serializeMessage(hs, wire) == ra::proto::ProtocolError::None);

        std::vector<std::uint8_t> rxBuffer;
        bool gotFrame = false;

        for (std::size_t i = 0; i < wire.size(); ++i) {
            rxBuffer.push_back(wire.at(i));
            const auto res = ra::proto::tryDecodeFrame(rxBuffer);
            if (i + 1U < wire.size()) {
                RA_REQUIRE(res.status == ra::proto::DecodeFrameStatus::NeedMoreData);
            } else {
                RA_REQUIRE(res.status == ra::proto::DecodeFrameStatus::Ok);
                RA_REQUIRE(res.bytesConsumed == wire.size());
                const auto msg = ra::proto::deserializeMessage(res.frame);
                RA_REQUIRE(msg.ok());
                gotFrame = true;
            }
        }
        RA_REQUIRE(gotFrame);
    }

    void testCorruptedHeadersAndEnums() {
        const std::vector<std::uint8_t> badMagic{0x00, 0x01, 1, 4, 0, 0, 0, 0};
        const auto r1 = ra::proto::tryDecodeFrame(badMagic);
        RA_REQUIRE(r1.status == ra::proto::DecodeFrameStatus::Error);
        RA_REQUIRE(r1.error == ra::proto::ProtocolError::InvalidMagic);

        const std::vector<std::uint8_t> badVersion{0x52, 0x41, 99, 4, 0, 0, 0, 0};
        const auto r2 = ra::proto::tryDecodeFrame(badVersion);
        RA_REQUIRE(r2.status == ra::proto::DecodeFrameStatus::Error);
        RA_REQUIRE(r2.error == ra::proto::ProtocolError::UnsupportedVersion);

        const std::vector<std::uint8_t> hugeLen{0x52, 0x41, 1, 2, 0x02, 0x00, 0x00, 0x00};
        const auto r3 = ra::proto::tryDecodeFrame(hugeLen);
        RA_REQUIRE(r3.status == ra::proto::DecodeFrameStatus::Error);
        RA_REQUIRE(r3.error == ra::proto::ProtocolError::PayloadTooLarge);

        std::vector<std::uint8_t> badEnumWire;
        const std::vector<std::uint8_t> badInputPayload{2U, 99U, 1U};
        RA_REQUIRE(
            ra::proto::encodeFrame(ra::proto::MessageType::InputEvent, badInputPayload, badEnumWire) ==
            ra::proto::ProtocolError::None);
        const auto r4 = ra::proto::tryDecodeFrame(badEnumWire);
        RA_REQUIRE(r4.status == ra::proto::DecodeFrameStatus::Ok);
        const auto msg4 = ra::proto::deserializeMessage(r4.frame);
        RA_REQUIRE(!msg4.ok());
        RA_REQUIRE(msg4.error == ra::proto::ProtocolError::InvalidEnumValue);
    }

    void testJpegCodecRoundTrip() {
        const ra::proto::FrameUpdateMessage jpegMsg{
            .screenWidth = 1920U,
            .screenHeight = 1080U,
            .compression = ra::proto::CompressionCodec::Jpeg,
            .update = ra::core::FrameUpdate{
                .dirtyRect = ra::core::Rect{.x = 0, .y = 0, .width = 64, .height = 64},
                .pixelsBgra = {0x00, 0x00, 0x40, 0x00, 0xFF, 0xD8, 0xFF, 0xD9},
            },
        };
        std::vector<std::uint8_t> wire;
        RA_REQUIRE(ra::proto::serializeMessage(jpegMsg, wire) == ra::proto::ProtocolError::None);

        const auto decoded = ra::proto::tryDecodeFrame(wire);
        RA_REQUIRE(decoded.status == ra::proto::DecodeFrameStatus::Ok);
        const auto msg = ra::proto::deserializeMessage(decoded.frame);
        RA_REQUIRE(msg.ok());
        const auto &out = std::get<ra::proto::FrameUpdateMessage>(msg.value);
        RA_REQUIRE(out.compression == ra::proto::CompressionCodec::Jpeg);
        RA_REQUIRE(out.update.pixelsBgra == jpegMsg.update.pixelsBgra);
    }

        void testFrameMoveValidationAndRoundTrip() {
        const ra::proto::FrameMoveMessage moveMsg{
            .screenWidth = 1920U,
            .screenHeight = 1080U,
            .moves = {
                ra::core::MoveRect{
                    .srcX = 100,
                    .srcY = 200,
                    .dstRect = ra::core::Rect{.x = 120, .y = 160, .width = 640, .height = 480},
                },
                ra::core::MoveRect{
                    .srcX = 0,
                    .srcY = 40,
                    .dstRect = ra::core::Rect{.x = 0, .y = 0, .width = 1920, .height = 1040},
                },
            },
        };

        std::vector<std::uint8_t> wire;
        RA_REQUIRE(ra::proto::serializeMessage(moveMsg, wire) == ra::proto::ProtocolError::None);

        const auto decoded = ra::proto::tryDecodeFrame(wire);
        RA_REQUIRE(decoded.status == ra::proto::DecodeFrameStatus::Ok);
        RA_REQUIRE(decoded.frame.header.type == ra::proto::MessageType::FrameMove);

        const auto parsed = ra::proto::deserializeMessage(decoded.frame);
        RA_REQUIRE(parsed.ok());
        const auto &out = std::get<ra::proto::FrameMoveMessage>(parsed.value);
        RA_REQUIRE(out.screenWidth == 1920U && out.screenHeight == 1080U);
        RA_REQUIRE(out.moves.size() == 2U);
        RA_REQUIRE(out.moves[0].srcX == 100 && out.moves[0].srcY == 200);
        RA_REQUIRE(out.moves[0].dstRect.x == 120 && out.moves[0].dstRect.y == 160);
        RA_REQUIRE(out.moves[0].dstRect.width == 640 && out.moves[0].dstRect.height == 480);

        // TrailingBytes после валидного payload
        std::vector<std::uint8_t> payloadWithTail(
            decoded.frame.payload.begin(), decoded.frame.payload.end());
        payloadWithTail.push_back(0xAAU);
        std::vector<std::uint8_t> tailWire;
        RA_REQUIRE(
            ra::proto::encodeFrame(
                ra::proto::MessageType::FrameMove, payloadWithTail, tailWire) ==
            ra::proto::ProtocolError::None);
        const auto tailFrame = ra::proto::tryDecodeFrame(tailWire);
        RA_REQUIRE(tailFrame.status == ra::proto::DecodeFrameStatus::Ok);
        RA_REQUIRE(
            ra::proto::deserializeMessage(tailFrame.frame).error ==
            ra::proto::ProtocolError::TrailingBytes);

        // Превышение kMaxMoveRects
        ra::proto::FrameMoveMessage tooMany{
            .screenWidth = 1920U,
            .screenHeight = 1080U,
            .moves = std::vector<ra::core::MoveRect>(
                ra::proto::kMaxMoveRects + 1U,
                ra::core::MoveRect{
                    .srcX = 0,
                    .srcY = 0,
                    .dstRect = ra::core::Rect{.x = 0, .y = 0, .width = 16, .height = 16},
                }),
        };
        std::vector<std::uint8_t> dummy;
        RA_REQUIRE(
            ra::proto::serializeMessage(tooMany, dummy) ==
            ra::proto::ProtocolError::InvalidDimensions);

        // Выход dstRect за пределы экрана
        const ra::proto::FrameMoveMessage outOfBounds{
            .screenWidth = 640U,
            .screenHeight = 360U,
            .moves = {
                ra::core::MoveRect{
                    .srcX = 0,
                    .srcY = 0,
                    .dstRect = ra::core::Rect{.x = 600, .y = 0, .width = 64, .height = 32},
                },
            },
        };
        RA_REQUIRE(
            ra::proto::serializeMessage(outOfBounds, dummy) ==
            ra::proto::ProtocolError::InvalidDimensions);
    }


} // namespace

int main() {
    testRoundTripAllMessages();
    testByteByBytePartialReads();
    testCorruptedHeadersAndEnums();
    testJpegCodecRoundTrip();
    testFrameMoveValidationAndRoundTrip();
    std::cout << "All ra_proto tests passed.\n";
    return 0;
}
