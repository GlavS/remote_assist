#include "ra/viewer/network_client.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#if RA_ENABLE_TLS
#include <boost/asio/ssl/error.hpp>
#include <boost/asio/ssl/host_name_verification.hpp>
#include <openssl/ssl.h>
#endif

#include <exception>
#include <iostream>
#include <span>
#include <stdexcept>
#include <utility>

#include "ra/core/jpeg_codec.hpp"
#include "ra/core/lz4_codec.hpp"

namespace ra::viewer {
    namespace asio = boost::asio;
    using tcp = asio::ip::tcp;

    void SharedFrameQueue::push(ViewerFrameEvent event) {
        std::lock_guard<std::mutex> lock(mutex);
        events.push_back(std::move(event));
    }

    std::deque<ViewerFrameEvent> SharedFrameQueue::drain() {
        std::deque<ViewerFrameEvent> out{};
        std::lock_guard<std::mutex> lock(mutex);
        out.swap(events);
        return out;
    }

    ViewerNetworkClient::ViewerNetworkClient(std::string host,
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

    ViewerNetworkClient::~ViewerNetworkClient() {
        shutdown();
    }

    void ViewerNetworkClient::start() {
        thread_ = std::thread([this]() { run(); });
    }

    void ViewerNetworkClient::sendInput(ra::core::InputEvent event) {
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

    void ViewerNetworkClient::shutdown() {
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

    bool ViewerNetworkClient::isDisconnected() const noexcept {
        return disconnected_.load();
    }

    void ViewerNetworkClient::run() {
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
    bool ViewerNetworkClient::isTransportOpen() const noexcept {
#if RA_ENABLE_TLS
        if (tlsStream_ != nullptr) {
            return tlsStream_->lowest_layer().is_open();
        }
#endif
        return plainSocket_.has_value() && plainSocket_->is_open();
    }

    void ViewerNetworkClient::enqueueRaw(std::vector<std::uint8_t> bytes) {
        if (!isTransportOpen()) {
            return;
        }
        const bool idle = writeQueue_.empty();
        writeQueue_.push_back(std::move(bytes));
        if (idle) {
            doWrite();
        }
    }

    void ViewerNetworkClient::doWrite() {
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

    void ViewerNetworkClient::doRead() {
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

    bool ViewerNetworkClient::processInbound() {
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

    void ViewerNetworkClient::closeSocket() {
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
} // namespace ra::viewer
