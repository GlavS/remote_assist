#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#if RA_ENABLE_TLS
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>
#endif

#include "ra/core/input_injector.hpp"
#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"

namespace ra::viewer {
    using ViewerFrameEvent = std::variant<
        ra::proto::FrameMoveMessage,
        ra::proto::FrameUpdateMessage>;

    struct SharedFrameQueue {
        std::mutex mutex{};
        std::deque<ViewerFrameEvent> events{};

        void push(ViewerFrameEvent event);

        [[nodiscard]] std::deque<ViewerFrameEvent> drain();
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
                            SharedFrameQueue &frameQueue);

        ~ViewerNetworkClient();

        ViewerNetworkClient(const ViewerNetworkClient &) = delete;
        ViewerNetworkClient &operator=(const ViewerNetworkClient &) = delete;

        void start();

        void sendInput(ra::core::InputEvent event);

        void shutdown();

        [[nodiscard]] bool isDisconnected() const noexcept;

    private:
        void run();

        [[nodiscard]] bool isTransportOpen() const noexcept;

        void enqueueRaw(std::vector<std::uint8_t> bytes);

        void doWrite();

        void doRead();

        [[nodiscard]] bool processInbound();

        void closeSocket();

        std::string host_;
        std::string port_;
        std::string token_;
        std::string tlsCaFile_;
        bool insecurePlain_{false};
        SharedFrameQueue &frameQueue_;

        boost::asio::io_context io_{};
        std::optional<boost::asio::ip::tcp::socket> plainSocket_{};
#if RA_ENABLE_TLS
        std::unique_ptr<boost::asio::ssl::context> sslContext_{};
        std::unique_ptr<boost::asio::ssl::stream<boost::asio::ip::tcp::socket> > tlsStream_{};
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
} // namespace ra::viewer
