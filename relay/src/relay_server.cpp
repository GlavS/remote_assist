#include "ra/relay/relay_server.hpp"

#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"

#include <boost/asio/bind_executor.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <boost/system/error_code.hpp>

#include <array>
#include <deque>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ra::relay {
    namespace net = boost::asio;
    using tcp = net::ip::tcp;

    namespace {
        using SharedBytes = std::shared_ptr<std::vector<std::uint8_t> >;

        SharedBytes makeCloseFrame() {
            auto raw = std::make_shared<std::vector<std::uint8_t> >();
            const proto::ProtocolError serErr =
                    proto::serializeMessage(proto::CloseSessionMessage{}, *raw);
            if (serErr != proto::ProtocolError::None) {
                return {};
            }
            return raw;
        }
    } // namespace
    class RelaySession : public std::enable_shared_from_this<RelaySession> {
    public:
        RelaySession(
            RelayServer &server,
            SessionId id,
            tcp::socket socket,
            net::strand<net::io_context::executor_type> strand)
            : server_(server),
              id_(id),
              socket_(std::move(socket)),
              strand_(std::move(strand)),
              handshakeTimer_(socket_.get_executor()) {
        }

        void start() {
            auto self = shared_from_this();
            handshakeTimer_.expires_after(server_.config_.handshakeTimeout);
            handshakeTimer_.async_wait(
                net::bind_executor(
                    strand_,
                    [self](const boost::system::error_code &ec) {
                        if (!ec && !self->handshakeCompleted_ && !self->closed_) {
                            self->closeWithOptionalNotice(true);
                        }
                    }));

            doRead();
        }

        void pairWith(SessionId peerId) {
            peerId_ = peerId;
            if (pendingPrePairFrames_.empty()) {
                return;
            }
            auto peer = server_.findSession(peerId);
            if (!peer) {
                pendingPrePairFrames_.clear();
                return;
            }
            while (!pendingPrePairFrames_.empty()) {
                peer->enqueueRawFrame(std::move(pendingPrePairFrames_.front()));
                pendingPrePairFrames_.pop_front();
            }
        }

        void enqueueRawFrame(SharedBytes frame) {
            if (closed_ || !frame || frame->empty()) {
                return;
            }

            if (writeQueue_.size() >= server_.config_.maxPendingWriteFrames) {
                closeWithOptionalNotice(true);
                return;
            }

            const bool writeInProgress = !writeQueue_.empty();
            writeQueue_.push_back(std::move(frame));
            if (!writeInProgress) {
                doWrite();
            }
        }

        void closeAfterPeerDisconnect() {
            if (closed_) {
                return;
            }
            closingAfterDrain_ = true;
            SharedBytes closeFrame = makeCloseFrame();
            if (closeFrame && !closeFrame->empty()) {
                const bool writeInProgress = !writeQueue_.empty();
                writeQueue_.push_back(std::move(closeFrame));
                if (!writeInProgress) {
                    doWrite();
                }
                return;
            }
            forceClose();
        }

        void forceClose() {
            if (closed_) {
                return;
            }
            closed_ = true;
            handshakeTimer_.cancel();

            boost::system::error_code ignored;
            socket_.shutdown(tcp::socket::shutdown_both, ignored);
            socket_.close(ignored);

            const std::string tokenCopy = token_;
            const std::optional<SessionId> peerCopy = peerId_;
            peerId_.reset();
            token_.clear();
            server_.onSessionClosed(id_, tokenCopy, peerCopy);
        }

    private:
        void closeWithOptionalNotice(bool sendClose) {
            if (closed_) {
                return;
            }
            if (sendClose) {
                closeAfterPeerDisconnect();
                return;
            }
            forceClose();
        }

        void doRead() {
            if (closed_) {
                return;
            }

            auto self = shared_from_this();
            socket_.async_read_some(
                net::buffer(readScratch_),
                net::bind_executor(
                    strand_,
                    [self](const boost::system::error_code &ec, std::size_t bytesRead) {
                        self->onRead(ec, bytesRead);
                    }));
        }

        void onRead(const boost::system::error_code &ec, std::size_t bytesRead) {
            if (closed_) {
                return;
            }
            if (ec) {
                forceClose();
                return;
            }

            constexpr std::size_t kMaxBufferedBytes =
                    proto::kFrameHeaderSize + proto::kMaxPayloadSize;
            if (bytesRead > kMaxBufferedBytes ||
                inboundBuffer_.size() > kMaxBufferedBytes - bytesRead) {
                forceClose();
                return;
            }

            inboundBuffer_.insert(
                inboundBuffer_.end(),
                readScratch_.begin(),
                readScratch_.begin() + static_cast<std::ptrdiff_t>(bytesRead));

            if (!processBufferedFrames()) {
                forceClose();
                return;
            }

            doRead();
        }

        bool processBufferedFrames() {
            std::size_t offset = 0U;
            while (offset < inboundBuffer_.size()) {
                const std::span<const std::uint8_t> remaining(
                    inboundBuffer_.data() + offset,
                    inboundBuffer_.size() - offset);

                const proto::DecodeFrameResult decoded = proto::tryDecodeFrame(remaining);
                if (decoded.status == proto::DecodeFrameStatus::NeedMoreData) {
                    break;
                }
                if (decoded.status == proto::DecodeFrameStatus::Error) {
                    return false;
                }

                const std::size_t frameTotalSize = decoded.bytesConsumed;
                if (!handshakeCompleted_) {
                    if (!handleHandshake(decoded.frame)) {
                        return false;
                    }
                } else {
                    if (decoded.frame.header.type == proto::MessageType::CloseSession) {
                        forceClose();
                        return true;
                    }
                    if (!forwardRawFrame(remaining.first(frameTotalSize))) {
                        return false;
                    }
                }

                offset += frameTotalSize;
            }

            if (offset > 0U) {
                inboundBuffer_.erase(
                    inboundBuffer_.begin(),
                    inboundBuffer_.begin() + static_cast<std::ptrdiff_t>(offset));
            }
            return true;
        }

        bool handleHandshake(const proto::FrameView &frame) {
            if (frame.header.type != proto::MessageType::Handshake) {
                return false;
            }

            const auto msgResult = proto::deserializeMessage(frame);
            if (msgResult.error != proto::ProtocolError::None) {
                return false;
            }

            const auto *handshake = std::get_if<proto::HandshakeMessage>(&msgResult.value);
            if (handshake == nullptr) {
                return false;
            }

            const AttachResult attached =
                    server_.registry_.attach(handshake->token, handshake->role, id_);
            if (attached.status != AttachStatus::Attached) {
                return false;
            }

            handshakeCompleted_ = true;
            handshakeTimer_.cancel();
            token_ = handshake->token;

            if (attached.peerSessionId.has_value()) {
                const SessionId peerId = *attached.peerSessionId;
                pairWith(peerId);
                if (auto peer = server_.findSession(peerId)) {
                    peer->pairWith(id_);
                }
            }
            return true;
        }

        bool forwardRawFrame(std::span<const std::uint8_t> rawFrame) {
            auto copy = std::make_shared<std::vector<std::uint8_t> >(
                rawFrame.begin(),
                rawFrame.end());

            if (!peerId_.has_value()) {
                if (pendingPrePairFrames_.size() >= server_.config_.maxPendingWriteFrames) {
                    return false;
                }
                pendingPrePairFrames_.push_back(std::move(copy));
                return true;
            }

            auto peer = server_.findSession(*peerId_);
            if (!peer) {
                return false;
            }

            peer->enqueueRawFrame(std::move(copy));
            return true;
        }

        void doWrite() {
            if (writeQueue_.empty()) {
                if (closingAfterDrain_) {
                    forceClose();
                }
                return;
            }

            auto self = shared_from_this();
            SharedBytes current = writeQueue_.front();
            net::async_write(
                socket_,
                net::buffer(*current),
                net::bind_executor(
                    strand_,
                    [self](const boost::system::error_code &ec, std::size_t) {
                        if (ec) {
                            self->forceClose();
                            return;
                        }
                        if (!self->writeQueue_.empty()) {
                            self->writeQueue_.pop_front();
                        }
                        self->doWrite();
                    }));
        }

        RelayServer &server_;
        SessionId id_{0U};
        tcp::socket socket_;
        net::strand<net::io_context::executor_type> strand_;
        net::steady_timer handshakeTimer_;

        std::array<std::uint8_t, 8192U> readScratch_{};
        std::vector<std::uint8_t> inboundBuffer_{};
        std::deque<SharedBytes> writeQueue_{};
        std::deque<SharedBytes> pendingPrePairFrames_{};

        bool handshakeCompleted_{false};
        bool closingAfterDrain_{false};
        bool closed_{false};
        std::string token_{};
        std::optional<SessionId> peerId_{};
    };

    RelayServer::RelayServer(
        net::io_context &io,
        SessionRegistry &registry,
        RelayConfig config)
        : io_(io),
          strand_(net::make_strand(io)),
          registry_(registry),
          config_(std::move(config)),
          acceptor_(io) {
        const auto address = net::ip::make_address(config_.bindAddress);
        const tcp::endpoint endpoint(address, config_.port);
        acceptor_.open(endpoint.protocol());
        acceptor_.set_option(tcp::acceptor::reuse_address(true));
        acceptor_.bind(endpoint);
        acceptor_.listen();
    }

    void RelayServer::start() {
        stopped_ = false;
        doAccept();
    }

    void RelayServer::stop() {
        net::post(strand_, [this]() {
            if (stopped_) {
                return;
            }
            stopped_ = true;
            boost::system::error_code ignored;
            acceptor_.close(ignored);

            auto snapshot = sessions_;
            for (auto &[id, session]: snapshot) {
                (void) id;
                session->forceClose();
            }
            sessions_.clear();
        });
    }

    std::uint16_t RelayServer::localPort() const noexcept {
        boost::system::error_code ec;
        const auto ep = acceptor_.local_endpoint(ec);
        return ec ? 0U : ep.port();
    }

    void RelayServer::doAccept() {
        if (stopped_) {
            return;
        }

        acceptor_.async_accept(
            strand_,
            [this](const boost::system::error_code &ec, tcp::socket socket) {
                if (stopped_) {
                    return;
                }
                if (!ec) {
                    const SessionId id = nextSessionId_++;
                    auto session = std::make_shared<RelaySession>(
                        *this,
                        id,
                        std::move(socket),
                        strand_);
                    sessions_.emplace(id, session);
                    session->start();
                }
                doAccept();
            });
    }

    void RelayServer::removeSession(SessionId id) {
        sessions_.erase(id);
    }

    std::shared_ptr<RelaySession> RelayServer::findSession(SessionId id) const {
        const auto it = sessions_.find(id);
        return it == sessions_.end() ? nullptr : it->second;
    }

    void RelayServer::onSessionClosed(
        SessionId id,
        const std::string &token,
        std::optional<SessionId> peerId) {
        removeSession(id);

        if (!token.empty()) {
            (void) registry_.closeByToken(token);
        }

        if (peerId.has_value()) {
            if (auto peer = findSession(*peerId)) {
                peer->closeAfterPeerDisconnect();
            }
        }
    }
} // namespace ra::relay
