#include <SDL.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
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

#include <boost/asio.hpp>
#if RA_ENABLE_TLS
#include <boost/asio/ssl.hpp>
#include <openssl/ssl.h>
#endif

#include "ra/core/input_injector.hpp"
#include "ra/core/jpeg_codec.hpp"
#include "ra/core/lz4_codec.hpp"
#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"
#include "ra/viewer/viewport.hpp"

namespace {
    namespace asio = boost::asio;
    using tcp = asio::ip::tcp;

    struct SdlWindowDeleter {
        void operator()(SDL_Window *ptr) const noexcept {
            if (ptr != nullptr) {
                SDL_DestroyWindow(ptr);
            }
        }
    };

    struct SdlRendererDeleter {
        void operator()(SDL_Renderer *ptr) const noexcept {
            if (ptr != nullptr) {
                SDL_DestroyRenderer(ptr);
            }
        }
    };

    struct SdlTextureDeleter {
        void operator()(SDL_Texture *ptr) const noexcept {
            if (ptr != nullptr) {
                SDL_DestroyTexture(ptr);
            }
        }
    };

    struct SdlSessionGuard {
        bool initialized{false};

        explicit SdlSessionGuard(Uint32 flags) noexcept
            : initialized(SDL_Init(flags) == 0) {
        }

        ~SdlSessionGuard() {
            if (initialized) {
                SDL_Quit();
            }
        }

        SdlSessionGuard(const SdlSessionGuard &) = delete;

        SdlSessionGuard &operator=(const SdlSessionGuard &) = delete;
    };

    using UniqueWindow = std::unique_ptr<SDL_Window, SdlWindowDeleter>;
    using UniqueRenderer = std::unique_ptr<SDL_Renderer, SdlRendererDeleter>;
    using UniqueTexture = std::unique_ptr<SDL_Texture, SdlTextureDeleter>;

    struct CliOptions {
        std::string host{"127.0.0.1"};
        std::string port{"7443"};
        std::string token{};
        std::string tlsCaFile{};
        bool insecurePlain{false};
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
            } else if (arg == "--tls-ca" && i + 1 < argc) {
                out.tlsCaFile = argv[++i];
            } else if (arg == "--insecure-plain") {
                out.insecurePlain = true;
            } else {
                return false;
            }
        }
        return !out.token.empty();
    }

    using ViewerFrameEvent = std::variant<
        ra::proto::FrameMoveMessage,
        ra::proto::FrameUpdateMessage>;

    struct SharedFrameQueue {
        std::mutex mutex{};
        std::deque<ViewerFrameEvent> events{};

        void push(ViewerFrameEvent event) {
            std::lock_guard<std::mutex> lock(mutex);
            events.push_back(std::move(event));
        }

        [[nodiscard]] std::deque<ViewerFrameEvent> drain() {
            std::deque<ViewerFrameEvent> out{};
            std::lock_guard<std::mutex> lock(mutex);
            out.swap(events);
            return out;
        }
    };

    class ViewerNetworkClient final {
    public:
        static constexpr std::size_t kMaxInboundBuffer =
                ra::proto::kFrameHeaderSize + ra::proto::kMaxPayloadSize;
        static constexpr std::size_t kMaxOutboundQueue = 32U;

        ViewerNetworkClient(std::string host,
                            std::string port,
                            std::string token,
                            std::string tlsCaFile,
                            bool insecurePlain,
                            SharedFrameQueue &frameQueue)
            : host_(std::move(host)),
              port_(std::move(port)),
              token_(std::move(token)),
              tlsCaFile_(std::move(tlsCaFile)),
              insecurePlain_(insecurePlain),
              frameQueue_(frameQueue) {
        }

        ~ViewerNetworkClient() {
            shutdown();
        }

        void start() {
            thread_ = std::thread([this]() { run(); });
        }

        void sendInput(ra::core::InputEvent event) {
            if (disconnected_.load()) {
                return;
            }
            ra::proto::InputEventMessage msg;
            msg.event = event;

            std::vector<std::uint8_t> encoded{};
            if (ra::proto::serializeMessage(
                    ra::proto::ProtocolMessage{std::move(msg)}, encoded) !=
                ra::proto::ProtocolError::None) {
                return;
            }

            asio::post(io_, [this, bytes = std::move(encoded)]() mutable {
                if (closing_ || writeQueue_.size() >= kMaxOutboundQueue) {
                    return;
                }
                enqueueRaw(std::move(bytes));
            });
        }

        void shutdown() {
            if (joined_) {
                return;
            }
            asio::post(io_, [this]() {
                if (closing_) {
                    return;
                }
                closing_ = true;
                closeAfterWrite_ = true;
                std::vector<std::uint8_t> bye{};
                if (ra::proto::serializeMessage(
                        ra::proto::ProtocolMessage{ra::proto::CloseSessionMessage{}},
                        bye) == ra::proto::ProtocolError::None) {
                    enqueueRaw(std::move(bye));
                } else {
                    closeSocket();
                }
            });
            if (thread_.joinable()) {
                thread_.join();
            }
            joined_ = true;
        }

        [[nodiscard]] bool isDisconnected() const noexcept {
            return disconnected_.load();
        }

    private:
        void run() {
            try {
                tcp::resolver resolver{io_};
                tcp::socket socket{io_};
                asio::connect(socket, resolver.resolve(host_, port_));
                socket.set_option(tcp::no_delay{true});

#if RA_ENABLE_TLS
                if (!insecurePlain_) {
                    sslContext_ = std::make_unique<asio::ssl::context>(
                        asio::ssl::context::tlsv12_client);
                    sslContext_->set_options(
                        asio::ssl::context::default_workarounds |
                        asio::ssl::context::no_sslv2 |
                        asio::ssl::context::no_sslv3 |
                        asio::ssl::context::no_tlsv1 |
                        asio::ssl::context::no_tlsv1_1);
                    if (!tlsCaFile_.empty()) {
                        sslContext_->load_verify_file(tlsCaFile_);
                    } else {
                        sslContext_->set_default_verify_paths();
                    }
                    sslContext_->set_verify_mode(asio::ssl::verify_peer);
                    sslContext_->set_verify_callback(
                        asio::ssl::host_name_verification(host_));

                    tlsStream_ = std::make_unique<asio::ssl::stream<tcp::socket> >(
                        std::move(socket), *sslContext_);
                    SSL_set_tlsext_host_name(tlsStream_->native_handle(), host_.c_str());
                    tlsStream_->handshake(asio::ssl::stream_base::client);
                } else {
                    plainSocket_.emplace(std::move(socket));
                }
#else
                if (!insecurePlain_) {
                    throw std::runtime_error("ra_viewer built with RA_ENABLE_TLS=OFF");
                }
                plainSocket_.emplace(std::move(socket));
#endif

                ra::proto::HandshakeMessage handshake{};
                handshake.role = ra::proto::ClientRole::Viewer;
                handshake.token = token_;
                std::vector<std::uint8_t> hello{};
                if (ra::proto::serializeMessage(
                        ra::proto::ProtocolMessage{std::move(handshake)}, hello) !=
                    ra::proto::ProtocolError::None) {
                    disconnected_.store(true);
                    return;
                }
                enqueueRaw(std::move(hello));
                doRead();
                io_.run();
            } catch (const std::exception &ex) {
                std::cerr << "[viewer] Network error: " << ex.what() << '\n';
            }
            disconnected_.store(true);
        }

        [[nodiscard]] bool isTransportOpen() const noexcept {
#if RA_ENABLE_TLS
            if (tlsStream_ != nullptr) {
                return tlsStream_->lowest_layer().is_open();
            }
#endif
            return plainSocket_.has_value() && plainSocket_->is_open();
        }

        void enqueueRaw(std::vector<std::uint8_t> bytes) {
            if (!isTransportOpen()) {
                return;
            }
            const bool idle = writeQueue_.empty();
            writeQueue_.push_back(std::move(bytes));
            if (idle) {
                doWrite();
            }
        }

        void doWrite() {
            if (!isTransportOpen() || writeQueue_.empty()) {
                if (closeAfterWrite_) {
                    closeSocket();
                }
                return;
            }
            auto handler = [this](const boost::system::error_code &ec,
                                  std::size_t /*bytesTransferred*/) {
                if (ec) {
                    std::cerr << "[viewer] Write error: " << ec.message() << '\n';
                    closeSocket();
                    return;
                }
                writeQueue_.pop_front();
                doWrite();
            };

#if RA_ENABLE_TLS
            if (tlsStream_ != nullptr) {
                asio::async_write(
                    *tlsStream_,
                    asio::buffer(writeQueue_.front()),
                    std::move(handler));
                return;
            }
#endif
            asio::async_write(
                *plainSocket_,
                asio::buffer(writeQueue_.front()),
                std::move(handler));
        }

        void doRead() {
            if (!isTransportOpen()) {
                return;
            }
            auto handler = [this](const boost::system::error_code &ec,
                                  std::size_t bytesRead) {
                if (ec) {
#if RA_ENABLE_TLS
                    if (ec == asio::ssl::error::stream_truncated || ec == asio::error::eof) {
                        std::cout << "[viewer] Session transport closed\n";
                    } else
#endif
                        std::cerr << "[viewer] Read error: " << ec.message() << '\n';
                    closeSocket();
                    return;
                }
                if (inbound_.size() + bytesRead > kMaxInboundBuffer) {
                    closeSocket();
                    return;
                }
                inbound_.insert(
                    inbound_.end(),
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
                    inbound_.data() + consumed, inbound_.size() - consumed
                };
                const auto decoded = ra::proto::tryDecodeFrame(remaining);
                if (decoded.status == ra::proto::DecodeFrameStatus::NeedMoreData) {
                    break;
                }
                if (decoded.status == ra::proto::DecodeFrameStatus::Error) {
                    std::cerr << "[viewer] Frame decode error\n";
                    return false;
                }
                consumed += decoded.bytesConsumed;

                auto parsed = ra::proto::deserializeMessage(decoded.frame);
                if (parsed.error != ra::proto::ProtocolError::None) {
                    std::cerr << "[viewer] Message deserialize error: "
                            << static_cast<unsigned>(parsed.error) << '\n';
                    return false;
                }

                if (auto *move =
                        std::get_if<ra::proto::FrameMoveMessage>(&parsed.value)) {
                    frameQueue_.push(std::move(*move));
                } else if (auto *frame =
                        std::get_if<ra::proto::FrameUpdateMessage>(&parsed.value)) {
                    if (frame->compression == ra::proto::CompressionCodec::None) {
                        frameQueue_.push(std::move(*frame));
                    } else if (frame->compression == ra::proto::CompressionCodec::Lz4) {
                        std::vector<std::uint8_t> rawBgra{};
                        if (ra::core::decompressBgraLz4(
                                frame->update.dirtyRect,
                                frame->update.pixelsBgra,
                                rawBgra) == ra::core::CodecStatus::Ok) {
                            frame->compression = ra::proto::CompressionCodec::None;
                            frame->update.pixelsBgra = std::move(rawBgra);
                            frameQueue_.push(std::move(*frame));
                        }
                    } else if (frame->compression == ra::proto::CompressionCodec::Jpeg) {
                        std::vector<std::uint8_t> rawBgra{};
                        if (ra::core::decompressBgraJpeg(
                                frame->update.dirtyRect,
                                frame->update.pixelsBgra,
                                rawBgra) == ra::core::CodecStatus::Ok) {
                            frame->compression = ra::proto::CompressionCodec::None;
                            frame->update.pixelsBgra = std::move(rawBgra);
                            frameQueue_.push(std::move(*frame));
                        }
                    }
                } else if (const auto *ping =
                        std::get_if<ra::proto::PingMessage>(&parsed.value)) {
                    std::vector<std::uint8_t> pong{};
                    if (ra::proto::serializeMessage(
                            ra::proto::ProtocolMessage{
                                ra::proto::PongMessage{.nonce = ping->nonce}
                            },
                            pong) == ra::proto::ProtocolError::None) {
                        enqueueRaw(std::move(pong));
                    }
                } else if (std::holds_alternative<ra::proto::CloseSessionMessage>(
                    parsed.value)) {
                    std::cout << "[viewer] Peer closed session\n";
                    return false;
                }
            }

            if (consumed > 0U) {
                inbound_.erase(
                    inbound_.begin(),
                    inbound_.begin() + static_cast<std::ptrdiff_t>(consumed));
            }
            return true;
        }

        void closeSocket() {
            closing_ = true;
            disconnected_.store(true);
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

        std::string host_;
        std::string port_;
        std::string token_;
        std::string tlsCaFile_;
        bool insecurePlain_{false};
        SharedFrameQueue &frameQueue_;

        asio::io_context io_{};
        std::optional<tcp::socket> plainSocket_{};
#if RA_ENABLE_TLS
        std::unique_ptr<asio::ssl::context> sslContext_{};
        std::unique_ptr<asio::ssl::stream<tcp::socket> > tlsStream_{};
#endif
        std::thread thread_{};
        std::atomic<bool> disconnected_{false};
        bool joined_{false};
        bool closing_{false};
        bool closeAfterWrite_{false};

        std::array<std::uint8_t, 32768U> readChunk_{};
        std::vector<std::uint8_t> inbound_{};
        std::deque<std::vector<std::uint8_t> > writeQueue_{};
    };

    [[nodiscard]] std::optional<ra::core::MouseButtonId> mapSdlButton(
        Uint8 sdlButton) noexcept {
        switch (sdlButton) {
            case SDL_BUTTON_LEFT:
                return ra::core::MouseButtonId::Left;
            case SDL_BUTTON_RIGHT:
                return ra::core::MouseButtonId::Right;
            case SDL_BUTTON_MIDDLE:
                return ra::core::MouseButtonId::Middle;
            default:
                return std::nullopt;
        }
    }


    void updateWindowTitle(SDL_Window *window, ra::viewer::ScaleMode mode) {
        const char *title = (mode == ra::viewer::ScaleMode::Fit)
                                ? "Remote Assist Viewer [Fit]"
                                : "Remote Assist Viewer [1:1]";
        SDL_SetWindowTitle(window, title);
    }

    void handleSdlEvent(const SDL_Event &event,
                        const ra::viewer::ViewportMapping &mapping,
                        std::int32_t winW,
                        std::int32_t winH,
                        std::int32_t remoteWidth,
                        std::int32_t remoteHeight,
                        SDL_Window *window,
                        ra::viewer::ScaleMode &scaleMode,
                        ra::viewer::PanOffset &pan,
                        ViewerNetworkClient &network,
                        bool &running) {
        if (event.type == SDL_QUIT) {
            running = false;
            return;
        }

        if (event.type == SDL_MOUSEMOTION) {
            const auto pt = ra::viewer::mapWindowToRemote(
                event.motion.x, event.motion.y, mapping, remoteWidth, remoteHeight);
            if (pt.has_value()) {
                network.sendInput(ra::core::MouseMove{pt->x, pt->y});
            }
            return;
        }

        if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) {
            const auto buttonId = mapSdlButton(event.button.button);
            const auto pt = ra::viewer::mapWindowToRemote(
                event.button.x, event.button.y, mapping, remoteWidth, remoteHeight);
            if (buttonId.has_value() && pt.has_value()) {
                network.sendInput(ra::core::MouseMove{pt->x, pt->y});
                network.sendInput(ra::core::MouseButton{
                    *buttonId, event.type == SDL_MOUSEBUTTONDOWN
                });
            }
            return;
        }

        if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
            const Uint16 mod = event.key.keysym.mod;
            const bool ctrlAlt = (mod & KMOD_CTRL) != 0 && (mod & KMOD_ALT) != 0;
            const SDL_Keycode sym = event.key.keysym.sym;

            if (ctrlAlt && sym == SDLK_1) {
                if (event.type == SDL_KEYDOWN && event.key.repeat == 0) {
                    scaleMode = (scaleMode == ra::viewer::ScaleMode::Fit)
                                    ? ra::viewer::ScaleMode::PixelToPixel
                                    : ra::viewer::ScaleMode::Fit;
                    pan = ra::viewer::clampPan(
                        pan.x, pan.y, winW, winH, remoteWidth, remoteHeight);
                    updateWindowTitle(window, scaleMode);
                }
                return;
            }

            const bool altShift = (mod & KMOD_ALT) != 0 && (mod & KMOD_SHIFT) != 0;

            if (altShift && scaleMode == ra::viewer::ScaleMode::PixelToPixel &&
                (sym == SDLK_LEFT || sym == SDLK_RIGHT ||
                 sym == SDLK_UP || sym == SDLK_DOWN)) {
                if (event.type == SDL_KEYDOWN) {
                    constexpr std::int32_t kKeyPanStep = 64;
                    std::int32_t nextX = pan.x;
                    std::int32_t nextY = pan.y;
                    if (sym == SDLK_LEFT) {
                        nextX -= kKeyPanStep;
                    } else if (sym == SDLK_RIGHT) {
                        nextX += kKeyPanStep;
                    } else if (sym == SDLK_UP) {
                        nextY -= kKeyPanStep;
                    } else if (sym == SDLK_DOWN) {
                        nextY += kKeyPanStep;
                    }
                    pan = ra::viewer::clampPan(
                        nextX, nextY, winW, winH, remoteWidth, remoteHeight);
                }
                return;
            }

            if (event.key.repeat == 0) {
                network.sendInput(ra::core::KeyEvent{
                    static_cast<std::uint32_t>(sym),
                    event.type == SDL_KEYDOWN
                });
            }
        }
    }

    void ensureRemoteTextures(SDL_Renderer *renderer,
                              std::int32_t nextW,
                              std::int32_t nextH,
                              UniqueTexture &canvas,
                              UniqueTexture &scratch,
                              std::int32_t &remoteWidth,
                              std::int32_t &remoteHeight) {
        if (canvas != nullptr && scratch != nullptr &&
            nextW == remoteWidth && nextH == remoteHeight) {
            return;
        }
        canvas.reset(SDL_CreateTexture(renderer,
                                       SDL_PIXELFORMAT_ARGB8888,
                                       SDL_TEXTUREACCESS_TARGET,
                                       nextW,
                                       nextH));
        scratch.reset(SDL_CreateTexture(renderer,
                                        SDL_PIXELFORMAT_ARGB8888,
                                        SDL_TEXTUREACCESS_TARGET,
                                        nextW,
                                        nextH));
        if (canvas != nullptr) {
            SDL_SetTextureBlendMode(canvas.get(), SDL_BLENDMODE_NONE);
            SDL_SetRenderTarget(renderer, canvas.get());
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            SDL_SetRenderTarget(renderer, nullptr);
        }
        if (scratch != nullptr) {
            SDL_SetTextureBlendMode(scratch.get(), SDL_BLENDMODE_NONE);
        }
        remoteWidth = nextW;
        remoteHeight = nextH;
    }

    void applyFrameMove(const ra::proto::FrameMoveMessage &msg,
                        SDL_Renderer *renderer,
                        UniqueTexture &canvas,
                        UniqueTexture &scratch,
                        std::int32_t &remoteWidth,
                        std::int32_t &remoteHeight) {
        const auto nextW = static_cast<std::int32_t>(msg.screenWidth);
        const auto nextH = static_cast<std::int32_t>(msg.screenHeight);
        if (nextW <= 0 || nextH <= 0) {
            return;
        }
        ensureRemoteTextures(
            renderer, nextW, nextH, canvas, scratch, remoteWidth, remoteHeight);
        if (canvas == nullptr || scratch == nullptr) {
            return;
        }

        for (const auto &mv: msg.moves) {
            const auto &dst = mv.dstRect;
            if (dst.width <= 0 || dst.height <= 0 ||
                mv.srcX < 0 || mv.srcY < 0 ||
                mv.srcX + dst.width > remoteWidth ||
                mv.srcY + dst.height > remoteHeight ||
                dst.x < 0 || dst.y < 0 ||
                dst.x + dst.width > remoteWidth ||
                dst.y + dst.height > remoteHeight) {
                continue;
            }
            const SDL_Rect srcRect{mv.srcX, mv.srcY, dst.width, dst.height};
            const SDL_Rect stageRect{0, 0, dst.width, dst.height};
            const SDL_Rect dstRect{dst.x, dst.y, dst.width, dst.height};

            SDL_SetRenderTarget(renderer, scratch.get());
            SDL_RenderCopy(renderer, canvas.get(), &srcRect, &stageRect);
            SDL_SetRenderTarget(renderer, canvas.get());
            SDL_RenderCopy(renderer, scratch.get(), &stageRect, &dstRect);
        }
        SDL_SetRenderTarget(renderer, nullptr);
    }

    void applyFrameUpdate(const ra::proto::FrameUpdateMessage &msg,
                          SDL_Renderer *renderer,
                          UniqueTexture &canvas,
                          UniqueTexture &scratch,
                          std::int32_t &remoteWidth,
                          std::int32_t &remoteHeight) {
        const auto nextW = static_cast<std::int32_t>(msg.screenWidth);
        const auto nextH = static_cast<std::int32_t>(msg.screenHeight);
        if (nextW <= 0 || nextH <= 0) {
            return;
        }
        ensureRemoteTextures(
            renderer, nextW, nextH, canvas, scratch, remoteWidth, remoteHeight);

        const auto &rect = msg.update.dirtyRect;
        if (canvas == nullptr || rect.width <= 0 || rect.height <= 0 ||
            rect.x < 0 || rect.y < 0 || rect.x + rect.width > remoteWidth ||
            rect.y + rect.height > remoteHeight) {
            return;
        }

        const auto requiredBytes = static_cast<std::size_t>(rect.width) *
                                   static_cast<std::size_t>(rect.height) * 4U;
        if (msg.update.pixelsBgra.size() < requiredBytes) {
            return;
        }

        const SDL_Rect dst{rect.x, rect.y, rect.width, rect.height};
        const int pitch = rect.width * 4;
        SDL_UpdateTexture(canvas.get(), &dst, msg.update.pixelsBgra.data(), pitch);
    }
} // namespace

int main(int argc, char *argv[]) {
    CliOptions options{};
    if (!parseArgs(argc, argv, options)) {
        std::cerr << "Usage: ra_viewer --token XXX-XXX-XXX [--host 127.0.0.1] "
                << "[--port 7443] [--tls-ca ca.pem] [--insecure-plain]\n";
        return 1;
    }

    SdlSessionGuard sdl{SDL_INIT_VIDEO};
    if (!sdl.initialized) {
        std::cerr << "[viewer] SDL_Init failed: " << SDL_GetError() << '\n';
        return 1;
    }

    UniqueWindow window{
        SDL_CreateWindow("Remote Assist Viewer [Fit]",
                         SDL_WINDOWPOS_CENTERED,
                         SDL_WINDOWPOS_CENTERED,
                         960,
                         540,
                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN)
    };

    if (window == nullptr) {
        std::cerr << "[viewer] SDL_CreateWindow failed: " << SDL_GetError() << '\n';
        return 1;
    }

    UniqueRenderer renderer{
        SDL_CreateRenderer(
            window.get(), -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC)
    };
    if (renderer == nullptr) {
        renderer.reset(
            SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE));
    }
    if (renderer == nullptr) {
        std::cerr << "[viewer] SDL_CreateRenderer failed: " << SDL_GetError()
                << '\n';
        return 1;
    }

    SharedFrameQueue frameQueue{};
    ViewerNetworkClient network{
        options.host,
        options.port,
        options.token,
        options.tlsCaFile,
        options.insecurePlain,
        frameQueue
    };
    network.start();

    UniqueTexture texture{};
    UniqueTexture scratchTexture{};
    std::int32_t remoteWidth = 0;
    std::int32_t remoteHeight = 0;
    auto scaleMode = ra::viewer::ScaleMode::Fit;
    ra::viewer::PanOffset pan{};

    bool running = true;
    while (running && !network.isDisconnected()) {
        int winW = 0;
        int winH = 0;
        SDL_GetWindowSize(window.get(), &winW, &winH);
        pan = ra::viewer::clampPan(pan.x, pan.y, winW, winH, remoteWidth, remoteHeight);
        const auto mapping = ra::viewer::computeViewportMapping(
            scaleMode, winW, winH, remoteWidth, remoteHeight, pan);

        SDL_Event event{};
        while (SDL_PollEvent(&event) != 0) {
            handleSdlEvent(
                event,
                mapping,
                winW,
                winH,
                remoteWidth,
                remoteHeight,
                window.get(),
                scaleMode,
                pan,
                network,
                running);
        }

        if (scaleMode == ra::viewer::ScaleMode::PixelToPixel &&
            (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MOUSE_FOCUS) != 0U) {
            int mouseX = 0;
            int mouseY = 0;
            SDL_GetMouseState(&mouseX, &mouseY);
            const std::int32_t dx =
                    ra::viewer::computeEdgePanAxisDelta(mouseX, winW, 28, 18);
            const std::int32_t dy =
                    ra::viewer::computeEdgePanAxisDelta(mouseY, winH, 28, 18);
            if (dx != 0 || dy != 0) {
                pan = ra::viewer::clampPan(
                    pan.x + dx, pan.y + dy, winW, winH, remoteWidth, remoteHeight);
            }
        }

        const auto pending = frameQueue.drain();
        for (const auto &item: pending) {
            if (const auto *move = std::get_if<ra::proto::FrameMoveMessage>(&item)) {
                applyFrameMove(
                    *move,
                    renderer.get(),
                    texture,
                    scratchTexture,
                    remoteWidth,
                    remoteHeight);
            } else if (const auto *upd =
                    std::get_if<ra::proto::FrameUpdateMessage>(&item)) {
                applyFrameUpdate(
                    *upd,
                    renderer.get(),
                    texture,
                    scratchTexture,
                    remoteWidth,
                    remoteHeight);
            }
        }

        SDL_SetRenderDrawColor(renderer.get(), 16, 16, 20, 255);
        SDL_RenderClear(renderer.get());
        if (texture != nullptr) {
            const auto drawMapping = ra::viewer::computeViewportMapping(
                scaleMode, winW, winH, remoteWidth, remoteHeight, pan);
            const SDL_Rect src{
                drawMapping.src.x,
                drawMapping.src.y,
                drawMapping.src.width,
                drawMapping.src.height
            };
            const SDL_Rect dst{
                drawMapping.dst.x,
                drawMapping.dst.y,
                drawMapping.dst.width,
                drawMapping.dst.height
            };
            SDL_RenderCopy(renderer.get(), texture.get(), &src, &dst);
        }
        SDL_RenderPresent(renderer.get());
        SDL_Delay(8);
    }


    network.shutdown();
    return 0;
}
