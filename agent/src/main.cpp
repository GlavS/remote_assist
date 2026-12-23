#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <iostream>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <boost/asio.hpp>

#include "mock_platform.hpp"
#include "ra/core/dirty_region.hpp"
#include "ra/core/input_injector.hpp"
#include "ra/core/lz4_codec.hpp"
#include "ra/core/screen_capturer.hpp"
#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"

namespace {
    namespace asio = boost::asio;
    using tcp = asio::ip::tcp;

    struct CliOptions {
        std::string host{"127.0.0.1"};
        std::string port{"7443"};
        std::string token{};
    };

    [[nodiscard]] bool parseArgs(int argc, char *argv[], CliOptions &out) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg{argv[i]};
            if (arg == "--host" && i + 1 < argc) {
                out.host = argv[++i];
            } else if (arg == "--port" && i + 1 < argc) {
                out.port = argv[++i];
            } else if (arg == "--token" && i + 1 < argc) {
                out.token = argv[++i];
            } else {
                return false;
            }
        }
        return !out.token.empty();
    }

    class AgentClient final {
    public:
        static constexpr std::size_t kMaxInboundBuffer =
                ra::proto::kFrameHeaderSize + ra::proto::kMaxPayloadSize;
        static constexpr std::size_t kMaxControlQueue = 16U;
        static constexpr auto kFrameInterval = std::chrono::milliseconds{80};

        AgentClient(asio::io_context &io,
                    tcp::socket socket,
                    std::string token,
                    ra::core::IScreenCapturer &capturer,
                    ra::core::IInputInjector &injector)
            : io_(io),
              socket_(std::move(socket)),
              token_(std::move(token)),
              capturer_(capturer),
              injector_(injector),
              shadow_(ra::agent::MockScreenCapturer::kWidth,
                      ra::agent::MockScreenCapturer::kHeight) {
        }

        ~AgentClient() {
            stopCaptureThread();
        }

        void start() {
            ra::proto::HandshakeMessage handshake{};
            handshake.role = ra::proto::ClientRole::Agent;
            handshake.token = token_;
            enqueueControlMessage(ra::proto::ProtocolMessage{std::move(handshake)});

            doRead();
            captureThread_ = std::thread([this]() { captureLoop(); });
        }

        void requestGracefulStop() {
            asio::post(io_, [this]() {
                if (closing_) {
                    return;
                }
                closing_ = true;
                closeAfterWrite_ = true;
                enqueueControlMessage(
                    ra::proto::ProtocolMessage{ra::proto::CloseSessionMessage{}}, true);
            });
        }

    private:
        struct OutboundItem {
            std::vector<std::uint8_t> bytes{};
            bool isFrame{false};
        };

        void captureLoop() {
            while (!stopCapture_.load()) {
                while (!stopCapture_.load()) {
                    auto maybeUpdate = capturer_.captureNext(kFrameInterval);
                    if (stopCapture_.load() || !maybeUpdate.has_value()) {
                        continue;
                    }

                    bool shouldSchedule = false;
                    {
                        std::lock_guard<std::mutex> lock(shadowMutex_);
                        if (shadow_.applyUpdate(*maybeUpdate) && !frameScheduled_) {
                            frameScheduled_ = true;
                            shouldSchedule = true;
                        }
                    }

                    if (shouldSchedule) {
                        asio::post(io_, [this]() { pumpNextCoalescedFrame(); });
                    }
                }
            }
        }

        void pumpNextCoalescedFrame() {
            if (closing_ || frameInFlight_) {
                return;
            }

            ra::core::Rect dirty{};
            {
                std::lock_guard<std::mutex> lock(shadowMutex_);
                frameScheduled_ = false;
                if (!shadow_.takeCoalesced(dirty, rawScratch_)) {
                    return;
                }
            }

            ra::proto::FrameUpdateMessage msg{};
            msg.screenWidth =
                    static_cast<std::uint16_t>(ra::agent::MockScreenCapturer::kWidth);
            msg.screenHeight =
                    static_cast<std::uint16_t>(ra::agent::MockScreenCapturer::kHeight);
            msg.update.dirtyRect = dirty;

            if (ra::core::tryCompressBgraLz4(rawScratch_, compressedScratch_)) {
                msg.compression = ra::proto::CompressionCodec::Lz4;
                msg.update.pixelsBgra = compressedScratch_;
            } else {
                msg.compression = ra::proto::CompressionCodec::None;
                msg.update.pixelsBgra = rawScratch_;
            }

            std::vector<std::uint8_t> encoded{};
            if (ra::proto::serializeMessage(
                    ra::proto::ProtocolMessage{std::move(msg)}, encoded) !=
                ra::proto::ProtocolError::None) {
                return;
            }

            frameInFlight_ = true;
            enqueueRaw(OutboundItem{.bytes = std::move(encoded), .isFrame = true});
        }

        void stopCaptureThread() {
            stopCapture_.store(true);
            if (captureThread_.joinable()) {
                captureThread_.join();
            }
        }

        void enqueueControlMessage(const ra::proto::ProtocolMessage &msg,
                                   bool bypassLimit = false) {
            if (!bypassLimit && writeQueue_.size() >= kMaxControlQueue) {
                return;
            }
            std::vector<std::uint8_t> encoded{};
            if (ra::proto::serializeMessage(msg, encoded) != ra::proto::ProtocolError::None) {
                return;
            }
            enqueueRaw(OutboundItem{.bytes = std::move(encoded), .isFrame = false});
        }

        void enqueueRaw(OutboundItem item) {
            const bool idle = writeQueue_.empty();
            writeQueue_.push_back(std::move(item));
            if (idle) {
                doWrite();
            }
        }

        void doWrite() {
            if (writeQueue_.empty()) {
                if (closeAfterWrite_) {
                    closeSocket();
                    return;
                }
                pumpNextCoalescedFrame();
                return;
            }

            asio::async_write(
                socket_,
                asio::buffer(writeQueue_.front().bytes),
                [this](const boost::system::error_code &ec, std::size_t /*bytesTransferred*/) {
                    if (ec) {
                        closeSocket();
                        return;
                    }
                    const bool finishedFrame = writeQueue_.front().isFrame;
                    writeQueue_.pop_front();
                    if (finishedFrame) {
                        frameInFlight_ = false;
                        if (!closing_) {
                            pumpNextCoalescedFrame();
                        }
                    }
                    doWrite();
                });
        }

        void doRead() {
            socket_.async_read_some(
                asio::buffer(readChunk_),
                [this](const boost::system::error_code &ec, std::size_t bytesRead) {
                    if (ec) {
                        closeSocket();
                        return;
                    }
                    if (inbound_.size() + bytesRead > kMaxInboundBuffer) {
                        closeSocket();
                        return;
                    }
                    inbound_.insert(inbound_.end(),
                                    readChunk_.begin(),
                                    readChunk_.begin() + static_cast<std::ptrdiff_t>(bytesRead));
                    if (!processInbound()) {
                        closeSocket();
                        return;
                    }
                    doRead();
                });
        }

        [[nodiscard]] bool processInbound() {
            std::size_t consumed = 0U;
            while (consumed < inbound_.size()) {
                const std::span<const std::uint8_t> remaining{
                    inbound_.data() + consumed,
                    inbound_.size() - consumed,
                };
                const auto decoded = ra::proto::tryDecodeFrame(remaining);
                if (decoded.status == ra::proto::DecodeFrameStatus::NeedMoreData) {
                    break;
                }
                if (decoded.status == ra::proto::DecodeFrameStatus::Error) {
                    return false;
                }

                consumed += decoded.bytesConsumed;
                const auto parsed = ra::proto::deserializeMessage(decoded.frame);
                if (parsed.error != ra::proto::ProtocolError::None) {
                    return false;
                }

                if (const auto *input = std::get_if<ra::proto::InputEventMessage>(&parsed.value)) {
                    injector_.inject(input->event);
                } else if (std::holds_alternative<ra::proto::PingMessage>(parsed.value)) {
                    enqueueControlMessage(ra::proto::ProtocolMessage{ra::proto::PongMessage{}});
                } else if (std::holds_alternative<ra::proto::CloseSessionMessage>(parsed.value)) {
                    std::cout << "[agent] Peer closed session\n";
                    return false;
                }
            }

            if (consumed > 0U) {
                inbound_.erase(inbound_.begin(),
                               inbound_.begin() + static_cast<std::ptrdiff_t>(consumed));
            }
            return true;
        }

        void closeSocket() {
            closing_ = true;
            stopCapture_.store(true);
            boost::system::error_code ignored{};
            socket_.shutdown(tcp::socket::shutdown_both, ignored);
            socket_.close(ignored);
        }

        asio::io_context &io_;
        tcp::socket socket_;
        std::string token_;
        ra::core::IScreenCapturer &capturer_;
        ra::core::IInputInjector &injector_;

        std::mutex shadowMutex_{};
        ra::core::ShadowFramebuffer shadow_;
        bool frameScheduled_{false};
        std::vector<std::uint8_t> rawScratch_{};
        std::vector<std::uint8_t> compressedScratch_{};

        std::atomic<bool> stopCapture_{false};
        std::thread captureThread_{};

        std::array<std::uint8_t, 16384U> readChunk_{};
        std::vector<std::uint8_t> inbound_{};
        std::deque<OutboundItem> writeQueue_{};
        bool frameInFlight_{false};
        bool closing_{false};
        bool closeAfterWrite_{false};
    };
} // namespace
int main(int argc, char *argv[]) {
    CliOptions options{};
    if (!parseArgs(argc, argv, options)) {
        std::cerr << "Usage: ra_agent --token XXX-XXX-XXX [--host 127.0.0.1] [--port 7443]\n";
        return 1;
    }

    try {
        asio::io_context io{};
        tcp::resolver resolver{io};
        tcp::socket socket{io};
        asio::connect(socket, resolver.resolve(options.host, options.port));
        socket.set_option(tcp::no_delay{true});

        ra::agent::SharedPointerState pointerState{};
        ra::agent::MockScreenCapturer capturer{pointerState};
        ra::agent::MockInputInjector injector{pointerState};

        AgentClient client{io, std::move(socket), options.token, capturer, injector};

        asio::signal_set signals{io, SIGINT, SIGTERM};
        signals.async_wait([&client](const boost::system::error_code &ec, int /*sig*/) {
            if (!ec) {
                client.requestGracefulStop();
            }
        });

        client.start();
        std::cout << "[agent] Connected to " << options.host << ':' << options.port
                << " with token " << options.token << '\n';
        io.run();
        return 0;
    } catch (const std::exception &ex) {
        std::cerr << "[agent] Fatal: " << ex.what() << '\n';
        return 1;
    }
}
