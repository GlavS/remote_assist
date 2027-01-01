#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <exception>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>
#include <algorithm>

#ifdef _WIN32
#include <windows.h>
#endif

#include <boost/asio.hpp>
#if RA_ENABLE_TLS
#include <boost/asio/ssl.hpp>
#include <openssl/ssl.h>
#endif

#include "ra/agent/launch_config.hpp"
#include "ra/core/dirty_region.hpp"
#include "ra/core/input_injector.hpp"
#include "ra/core/jpeg_codec.hpp"
#include "ra/core/lz4_codec.hpp"
#include "ra/core/screen_capturer.hpp"
#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"

#ifdef _WIN32
#include "platform/windows/code_window.hpp"
#include "platform/windows/dxgi_capturer.hpp"
#include "platform/windows/win_input_injector.hpp"
#else
#include "mock_platform.hpp"
#endif

namespace {
    namespace asio = boost::asio;
    using tcp = asio::ip::tcp;

#ifdef _WIN32
    LONG WINAPI raCrashFilter(EXCEPTION_POINTERS *ep) noexcept {
        char buf[512]{};
        const DWORD code =
                ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0U;
        void *addr =
                ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : nullptr;
        HMODULE mod = nullptr;
        char modName[MAX_PATH]{"unknown"};
        std::uintptr_t offset = 0U;
        if (addr != nullptr &&
            GetModuleHandleExA(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCSTR>(addr),
                &mod) &&
            mod != nullptr) {
            GetModuleFileNameA(mod, modName, MAX_PATH);
            offset = reinterpret_cast<std::uintptr_t>(addr) -
                     reinterpret_cast<std::uintptr_t>(mod);
        }
        const ULONG_PTR accessKind =
                (ep && ep->ExceptionRecord && ep->ExceptionRecord->NumberParameters >= 2U)
                    ? ep->ExceptionRecord->ExceptionInformation[0]
                    : 0U;
        const ULONG_PTR faultAddr =
                (ep && ep->ExceptionRecord && ep->ExceptionRecord->NumberParameters >= 2U)
                    ? ep->ExceptionRecord->ExceptionInformation[1]
                    : 0U;
        std::snprintf(
            buf,
            sizeof(buf),
            "[CRASH] code=0x%08lX addr=%p mod=%s offset=0x%llX access=%llu fault=%p\n",
            static_cast<unsigned long>(code),
            addr,
            modName,
            static_cast<unsigned long long>(offset),
            static_cast<unsigned long long>(accessKind),
            reinterpret_cast<void *>(faultAddr));
        std::fputs(buf, stderr);
        std::fflush(stderr);

        wchar_t exePath[MAX_PATH]{};
        const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len > 0U && len < MAX_PATH) {
            std::wstring logPath(exePath, len);
            const std::size_t slash = logPath.find_last_of(L"\\/");
            logPath = (slash == std::wstring::npos)
                          ? L"ra_agent.log"
                          : logPath.substr(0U, slash + 1U) + L"ra_agent.log";
            if (FILE *fp = _wfopen(logPath.c_str(), L"ab")) {
                std::fputs(buf, fp);
                std::fclose(fp);
            }
        }
        return EXCEPTION_EXECUTE_HANDLER;
    }
#endif
    class AgentClient final {
    public:
        static constexpr std::size_t kMaxInboundBuffer =
                ra::proto::kFrameHeaderSize + ra::proto::kMaxPayloadSize;
        static constexpr std::size_t kMaxControlQueue = 16U;
        static constexpr std::size_t kMaxInFlightFrames = 6U;
        static constexpr std::uint64_t kRequestFullFrameNonce = 0x524146554C4C4652ULL;
        static constexpr std::uint64_t kFrameAckNoncePrefix = 0x524141434B000000ULL; // "RAACK\0\0\0"
        static constexpr std::uint64_t kFrameAckNonceMask = 0xFFFFFFFFFF000000ULL;
        static constexpr auto kFrameInterval = std::chrono::milliseconds{16};


        AgentClient(asio::io_context &io,
                    tcp::socket socket,
                    std::string token,
                    ra::core::IScreenCapturer &capturer,
                    ra::core::IInputInjector &injector)
            : io_(io),
              plainSocket_(std::move(socket)),
              token_(std::move(token)),
              capturer_(capturer),
              injector_(injector),
              shadow_(initialWidth(capturer), initialHeight(capturer)) {
        }

#if RA_ENABLE_TLS
        AgentClient(asio::io_context &io,
                    std::unique_ptr<asio::ssl::stream<tcp::socket> > tlsStream,
                    std::string token,
                    ra::core::IScreenCapturer &capturer,
                    ra::core::IInputInjector &injector)
            : io_(io),
              tlsStream_(std::move(tlsStream)),
              token_(std::move(token)),
              capturer_(capturer),
              injector_(injector),
              shadow_(initialWidth(capturer), initialHeight(capturer)) {
        }
#endif

        ~AgentClient() {
#ifdef _WIN32
            codeWindow_.close();
#endif
            stopCaptureThread();
        }


        void start() {
            ra::proto::HandshakeMessage handshake{};
            handshake.role = ra::proto::ClientRole::Agent;
            handshake.token = token_;
            if (!token_.empty()) {
                presentAccessCode(token_);
            }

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

        [[nodiscard]] static std::int32_t initialWidth(const ra::core::IScreenCapturer &cap) {
            const auto sz = cap.screenSize();
            return sz.width > 0 ? sz.width : 640;
        }

        [[nodiscard]] static std::int32_t initialHeight(const ra::core::IScreenCapturer &cap) {
            const auto sz = cap.screenSize();
            return sz.height > 0 ? sz.height : 360;
        }

        void captureLoop() {
            while (!stopCapture_.load()) {
                auto maybeUpdate = capturer_.captureNext(kFrameInterval);
                if (stopCapture_.load() || !maybeUpdate.has_value()) {
                    continue;
                }

                const auto currentSize = capturer_.screenSize();
                bool shouldSchedule = false;
                {
                    std::lock_guard<std::mutex> lock(shadowMutex_);
                    if (currentSize.width > 0 && currentSize.height > 0 &&
                        (currentSize.width != shadow_.width() ||
                         currentSize.height != shadow_.height())) {
                        shadow_ = ra::core::ShadowFramebuffer{
                            currentSize.width, currentSize.height
                        };
                        pendingMoves_.clear();
                    }
#ifdef _WIN32
                    static_cast<ra::agent::win::WinInputInjector &>(injector_)
                            .updateScreenSize(currentSize);
#endif
                    if (shadow_.applyUpdate(*maybeUpdate)) {
                        if (!maybeUpdate->moveRects.empty()) {
                            if (pendingMoves_.size() + maybeUpdate->moveRects.size() >
                                ra::proto::kMaxMoveRects) {
                                pendingMoves_.clear();
                                shadow_.markFullDirty();
                            } else {
                                pendingMoves_.insert(
                                    pendingMoves_.end(),
                                    maybeUpdate->moveRects.begin(),
                                    maybeUpdate->moveRects.end());
                            }
                        }
                        if (!frameScheduled_) {
                            frameScheduled_ = true;
                            shouldSchedule = true;
                        }
                    }
                }

                if (shouldSchedule) {
                    asio::post(io_, [this]() { pumpNextCoalescedFrame(); });
                }
            }
        }

        void enqueueFrameAckPing() {
            const std::uint64_t seq = (++nextFrameAckSeq_) & 0x00FFFFFFULL;
            const std::uint64_t nonce = kFrameAckNoncePrefix | seq;
            unackedFrameNonces_.push_back(nonce);
            enqueueControlMessage(
                ra::proto::ProtocolMessage{ra::proto::PingMessage{.nonce = nonce}},
                true);
        }

        void pumpNextCoalescedFrame() {
            if (closing_ || writeInFlight_ ||
                unackedFrameNonces_.size() >= kMaxInFlightFrames) {
                return;
            }

            ra::core::Rect dirty{};
            std::vector<ra::core::MoveRect> moves{};
            std::int32_t screenW = 0;
            std::int32_t screenH = 0;
            bool hasDirty = false;
            {
                std::lock_guard<std::mutex> lock(shadowMutex_);
                frameScheduled_ = false;
                moves.swap(pendingMoves_);
                hasDirty = shadow_.takeCoalesced(dirty, rawScratch_);
                if (!hasDirty && moves.empty()) {
                    return;
                }
                screenW = shadow_.width();
                screenH = shadow_.height();
            }

            if (!moves.empty()) {
                ra::proto::FrameMoveMessage moveMsg{};
                moveMsg.screenWidth = static_cast<std::uint16_t>(screenW);
                moveMsg.screenHeight = static_cast<std::uint16_t>(screenH);
                moveMsg.moves = std::move(moves);

                std::vector<std::uint8_t> encodedMove{};
                if (ra::proto::serializeMessage(
                        ra::proto::ProtocolMessage{std::move(moveMsg)}, encodedMove) ==
                    ra::proto::ProtocolError::None) {
                    enqueueRaw(OutboundItem{
                        .bytes = std::move(encodedMove),
                        .isFrame = !hasDirty,
                    });
                    if (!hasDirty) {
                        writeInFlight_ = true;
                        enqueueFrameAckPing();
                        return;
                    }
                }
            }

            if (!hasDirty) {
                return;
            }

            ra::proto::FrameUpdateMessage msg{};
            msg.screenWidth = static_cast<std::uint16_t>(screenW);
            msg.screenHeight = static_cast<std::uint16_t>(screenH);
            msg.update.dirtyRect = dirty;

            const bool hasJpeg = ra::core::tryCompressBgraJpeg(
                dirty, rawScratch_, jpegScratch_, ra::core::kDefaultJpegQuality);
            const bool hasLz4 =
                    ra::core::tryCompressBgraLz4(rawScratch_, lz4Scratch_);

            auto *activeBuf = &rawScratch_;
            msg.compression = ra::proto::CompressionCodec::None;
            if (hasJpeg && (!hasLz4 || jpegScratch_.size() <= lz4Scratch_.size())) {
                activeBuf = &jpegScratch_;
                msg.compression = ra::proto::CompressionCodec::Jpeg;
            } else if (hasLz4) {
                activeBuf = &lz4Scratch_;
                msg.compression = ra::proto::CompressionCodec::Lz4;
            }
            msg.update.pixelsBgra.swap(*activeBuf);

            ra::proto::ProtocolMessage protoMsg{std::move(msg)};
            std::vector<std::uint8_t> encoded{};
            const auto serErr = ra::proto::serializeMessage(protoMsg, encoded);
            activeBuf->swap(
                std::get<ra::proto::FrameUpdateMessage>(protoMsg).update.pixelsBgra);
            if (serErr != ra::proto::ProtocolError::None) {
                return;
            }

            writeInFlight_ = true;
            enqueueRaw(OutboundItem{.bytes = std::move(encoded), .isFrame = true});
            enqueueFrameAckPing();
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
                if (!closing_) {
                    pumpNextCoalescedFrame();
                }
                return;
            }

            auto handler = [this](const boost::system::error_code &ec,
                                  std::size_t /*bytesTransferred*/) {
                if (ec) {
                    std::cerr << "[agent] Write error: " << ec.value()
                            << " (" << ec.message() << ")\n" << std::flush;
                    closeSocket();
                    return;
                }
                const bool finishedFrame = writeQueue_.front().isFrame;
                writeQueue_.pop_front();
                if (finishedFrame) {
                    writeInFlight_ = false;
                }
                doWrite();
            };

#if RA_ENABLE_TLS
            if (tlsStream_ != nullptr) {
                asio::async_write(
                    *tlsStream_,
                    asio::buffer(writeQueue_.front().bytes),
                    std::move(handler));
                return;
            }
#endif
            asio::async_write(
                *plainSocket_,
                asio::buffer(writeQueue_.front().bytes),
                std::move(handler));
        }


        void doRead() {
            auto handler = [this](const boost::system::error_code &ec, std::size_t bytesRead) {
                if (ec) {
#if RA_ENABLE_TLS
                    if (ec == asio::ssl::error::stream_truncated || ec == asio::error::eof) {
                        std::cerr << "[agent] Peer closed TLS transport without close_notify\n"
                                << std::flush;
                    } else
#endif
                    {
                        std::cerr << "[agent] Read error: " << ec.value()
                                << " (" << ec.message() << ")\n" << std::flush;
                    }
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
            };

#if RA_ENABLE_TLS
            if (tlsStream_ != nullptr) {
                tlsStream_->async_read_some(asio::buffer(readChunk_), std::move(handler));
                return;
            }
#endif
            plainSocket_->async_read_some(asio::buffer(readChunk_), std::move(handler));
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
                    std::cerr << "[agent] Frame decode error: "
                            << static_cast<unsigned>(decoded.error) << '\n' << std::flush;
                    return false;
                }

                consumed += decoded.bytesConsumed;
                const auto parsed = ra::proto::deserializeMessage(decoded.frame);
                if (parsed.error != ra::proto::ProtocolError::None) {
                    std::cerr << "[agent] Message deserialize error: "
                            << static_cast<unsigned>(parsed.error) << '\n' << std::flush;
                    return false;
                }

                if (const auto *handshake =
                        std::get_if<ra::proto::HandshakeMessage>(&parsed.value)) {
                    if (!handshake->token.empty()) {
                        token_ = handshake->token;
                        presentAccessCode(token_);
                    }
                } else if (const auto *input =
                        std::get_if<ra::proto::InputEventMessage>(&parsed.value)) {
                    injector_.inject(input->event);
                } else if (const auto *ping =
                        std::get_if<ra::proto::PingMessage>(&parsed.value)) {
                    if (ping->nonce == kRequestFullFrameNonce) {
                        unackedFrameNonces_.clear();
                        capturer_.requestFullFrame();
                    }
                    enqueueControlMessage(
                        ra::proto::ProtocolMessage{ra::proto::PongMessage{.nonce = ping->nonce}});
                } else if (const auto *pong =
                        std::get_if<ra::proto::PongMessage>(&parsed.value)) {
                    if ((pong->nonce & kFrameAckNonceMask) == kFrameAckNoncePrefix) {
                        const auto it = std::find(
                            unackedFrameNonces_.begin(),
                            unackedFrameNonces_.end(),
                            pong->nonce);
                        if (it != unackedFrameNonces_.end()) {
                            unackedFrameNonces_.erase(unackedFrameNonces_.begin(), it + 1);
                            pumpNextCoalescedFrame();
                        }
                    }
                } else if (std::holds_alternative<ra::proto::CloseSessionMessage>(parsed.value)) {
                    std::cout << "[agent] Peer closed session\n" << std::flush;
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
#if RA_ENABLE_TLS
            if (tlsStream_ != nullptr) {
                tlsStream_->lowest_layer().shutdown(tcp::socket::shutdown_both, ignored);
                tlsStream_->lowest_layer().close(ignored);
                return;
            }
#endif
            if (plainSocket_.has_value()) {
                plainSocket_->shutdown(tcp::socket::shutdown_both, ignored);
                plainSocket_->close(ignored);
            }
        }

        void presentAccessCode(const std::string &code) {
            std::cout << "[agent] Access code: " << code << '\n' << std::flush;
#ifdef _WIN32
            codeWindow_.show(code);
#endif
        }

#ifdef _WIN32
        ra::agent::win::AccessCodeWindow codeWindow_{};
#endif
        asio::io_context &io_;
        std::optional<tcp::socket> plainSocket_{};
#if RA_ENABLE_TLS
        std::unique_ptr<asio::ssl::stream<tcp::socket> > tlsStream_{};
#endif
        std::string token_;
        ra::core::IScreenCapturer &capturer_;
        ra::core::IInputInjector &injector_;

        std::mutex shadowMutex_{};
        std::vector<ra::core::MoveRect> pendingMoves_{};
        ra::core::ShadowFramebuffer shadow_;
        bool frameScheduled_{false};
        std::vector<std::uint8_t> rawScratch_{};
        std::vector<std::uint8_t> jpegScratch_{};
        std::vector<std::uint8_t> lz4Scratch_{};

        std::atomic<bool> stopCapture_{false};
        std::thread captureThread_{};

        std::array<std::uint8_t, 16384U> readChunk_{};
        std::vector<std::uint8_t> inbound_{};
        std::deque<OutboundItem> writeQueue_{};
        bool writeInFlight_{false};
        std::uint64_t nextFrameAckSeq_{0ULL};
        std::deque<std::uint64_t> unackedFrameNonces_{};
        bool closing_{false};
        bool closeAfterWrite_{false};
    };

#ifdef _WIN32
    [[nodiscard]] std::string resolveTlsCaPath(const std::string &configuredPath) {
        if (!configuredPath.empty() &&
            ((configuredPath.size() >= 2U && configuredPath[1] == ':') ||
             configuredPath.starts_with("\\\\") ||
             configuredPath.starts_with('/'))) {
            return configuredPath;
        }
        wchar_t exePath[MAX_PATH]{};
        const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len == 0U || len >= MAX_PATH) {
            return configuredPath;
        }
        std::wstring dir(exePath, len);
        const std::size_t slash = dir.find_last_of(L"\\/");
        dir = (slash == std::wstring::npos) ? L"" : dir.substr(0U, slash + 1U);

        const std::wstring candidate = configuredPath.empty()
                                           ? (dir + L"ca.pem")
                                           : (dir + std::wstring(configuredPath.begin(),
                                                                 configuredPath.end()));
        const DWORD attrs = GetFileAttributesW(candidate.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES &&
            (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0U) {
            return std::string(candidate.begin(), candidate.end());
        }
        return configuredPath;
    }
#endif
} // namespace
int main(int argc, char *argv[]) {
#ifdef _WIN32
    SetUnhandledExceptionFilter(raCrashFilter);
#endif

    std::vector<std::string_view> argViews;
    argViews.reserve(static_cast<std::size_t>(argc > 1 ? argc - 1 : 0));
    for (int i = 1; i < argc; ++i) {
        argViews.emplace_back(argv[i]);
    }

    const auto parsed = ra::agent::parseLaunchArgs(argViews);
    if (!parsed.ok()) {
        std::cerr << "Usage: ra_agent [--token XXX-XXX-XXX] [--host 127.0.0.1] [--port 7443] "
                << "[--tls-ca ca.pem] [--insecure-plain]\n"
                << "   or: ra_agent \"remotehelper://start?token=XXX-XXX-XXX\"\n";
        return 1;
    }


    const auto &options = parsed.config;
    try {
        asio::io_context io{};
        tcp::resolver resolver{io};
        tcp::socket socket{io};
        asio::connect(socket, resolver.resolve(options.host, options.port));
        socket.set_option(tcp::no_delay{true});

#ifdef _WIN32
        ra::agent::win::DxgiScreenCapturer capturer{};
        const auto sz = capturer.screenSize();
        ra::agent::win::WinInputInjector injector{sz.width, sz.height};
#else
        ra::agent::SharedPointerState pointerState{};
        ra::agent::MockScreenCapturer capturer{pointerState};
        ra::agent::MockInputInjector injector{pointerState};
#endif

#if RA_ENABLE_TLS
        asio::ssl::context sslCtx{asio::ssl::context::tlsv12_client};
        std::unique_ptr<AgentClient> client{};
        if (!options.insecurePlain) {
            sslCtx.set_options(
                asio::ssl::context::default_workarounds |
                asio::ssl::context::no_sslv2 |
                asio::ssl::context::no_sslv3 |
                asio::ssl::context::no_tlsv1 |
                asio::ssl::context::no_tlsv1_1);
#ifdef _WIN32
            const std::string effectiveCaFile = resolveTlsCaPath(options.tlsCaFile);
#else
            const std::string &effectiveCaFile = options.tlsCaFile;
#endif
            if (!effectiveCaFile.empty()) {
                sslCtx.load_verify_file(effectiveCaFile);
            } else {
                sslCtx.set_default_verify_paths();
            }

            sslCtx.set_verify_mode(asio::ssl::verify_peer);
            sslCtx.set_verify_callback(asio::ssl::host_name_verification(options.host));

            auto tlsStream = std::make_unique<asio::ssl::stream<tcp::socket> >(
                std::move(socket), sslCtx);
            SSL_set_tlsext_host_name(tlsStream->native_handle(), options.host.c_str());
            tlsStream->handshake(asio::ssl::stream_base::client);
            client = std::make_unique<AgentClient>(
                io, std::move(tlsStream), options.token, capturer, injector);
        } else {
            client = std::make_unique<AgentClient>(
                io, std::move(socket), options.token, capturer, injector);
        }
#else
        if (!options.insecurePlain) {
            throw std::runtime_error("ra_agent built with RA_ENABLE_TLS=OFF");
        }
        auto client = std::make_unique<AgentClient>(
            io, std::move(socket), options.token, capturer, injector);
#endif

        asio::signal_set signals{io, SIGINT, SIGTERM};
        signals.async_wait([&client](const boost::system::error_code &ec, int /*sig*/) {
            if (!ec) {
                client->requestGracefulStop();
            }
        });

        client->start();
        std::cout << "[agent] Connected (" << (options.insecurePlain ? "PLAIN" : "TLS")
                << ") to " << options.host << ':' << options.port
                << " with token " << options.token << '\n' << std::flush;
        io.run();
        return 0;
    } catch (const std::exception &ex) {
        std::cerr << "[agent] Fatal: " << ex.what() << '\n' << std::flush;
        return 1;
    }
}
