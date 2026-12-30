#include "ra/core/dirty_region.hpp"
#include "ra/core/jpeg_codec.hpp"
#include "ra/core/lz4_codec.hpp"
#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"
#include "ra/relay/relay_server.hpp"
#include "ra/relay/session_registry.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#if RA_ENABLE_TLS
#include <boost/asio/ssl.hpp>
#include <openssl/ssl.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

namespace {
    namespace asio = boost::asio;
    using tcp = asio::ip::tcp;
    using SteadyClock = std::chrono::steady_clock;

    constexpr std::int32_t kWidth = 1920;
    constexpr std::int32_t kHeight = 1080;

    struct BenchOptions {
        std::string host{"127.0.0.1"};
        std::string port{"0"};
        std::string tlsCaFile{};
        std::string codecName{"lz4"};
        std::size_t framesPerScenario{30U};
        int jpegQuality{75};
    };

    struct Transport {
        std::unique_ptr<tcp::socket> plain{};
#if RA_ENABLE_TLS
        std::unique_ptr<asio::ssl::stream<tcp::socket> > tls{};
#endif

        void writeAll(std::span<const std::uint8_t> data) {
#if RA_ENABLE_TLS
            if (tls) {
                asio::write(*tls, asio::buffer(data.data(), data.size()));
                return;
            }
#endif
            asio::write(*plain, asio::buffer(data.data(), data.size()));
        }

        void readExact(std::span<std::uint8_t> dst) {
#if RA_ENABLE_TLS
            if (tls) {
                asio::read(*tls, asio::buffer(dst.data(), dst.size()));
                return;
            }
#endif
            asio::read(*plain, asio::buffer(dst.data(), dst.size()));
        }
    };

    [[nodiscard]] Transport connectClient(
        asio::io_context &io,
#if RA_ENABLE_TLS
        asio::ssl::context *sslCtx,
#endif
        const std::string &host,
        const std::string &port) {
        tcp::resolver resolver{io};
        tcp::socket sock{io};
        asio::connect(sock, resolver.resolve(host, port));
        sock.set_option(tcp::no_delay{true});

        Transport t{};
#if RA_ENABLE_TLS
        if (sslCtx != nullptr) {
            t.tls = std::make_unique<asio::ssl::stream<tcp::socket> >(std::move(sock), *sslCtx);
            SSL_set_tlsext_host_name(t.tls->native_handle(), host.c_str());
            t.tls->handshake(asio::ssl::stream_base::client);
            return t;
        }
#endif
        t.plain = std::make_unique<tcp::socket>(std::move(sock));
        return t;
    }

    [[nodiscard]] std::vector<std::uint8_t> readFrameWire(Transport &t) {
        std::vector<std::uint8_t> wire(ra::proto::kFrameHeaderSize);
        t.readExact(wire);
        const std::uint32_t payloadLen =
                (static_cast<std::uint32_t>(wire[4]) << 24U) |
                (static_cast<std::uint32_t>(wire[5]) << 16U) |
                (static_cast<std::uint32_t>(wire[6]) << 8U) |
                static_cast<std::uint32_t>(wire[7]);
        wire.resize(ra::proto::kFrameHeaderSize + static_cast<std::size_t>(payloadLen));
        if (payloadLen > 0U) {
            t.readExact(std::span<std::uint8_t>(wire).subspan(ra::proto::kFrameHeaderSize));
        }
        return wire;
    }

    void fillCalmDesktopFrame(std::vector<std::uint8_t> &bgra, std::size_t frameIdx) {
        bgra.resize(static_cast<std::size_t>(kWidth) * static_cast<std::size_t>(kHeight) * 4U);
        for (std::int32_t y = 0; y < kHeight; ++y) {
            const auto gradB = static_cast<std::uint8_t>(30 + (y * 90) / kHeight);
            const auto gradG = static_cast<std::uint8_t>(45 + (y * 70) / kHeight);
            const auto gradR = static_cast<std::uint8_t>(
                60 + ((y + static_cast<std::int32_t>(frameIdx)) * 40) / kHeight);
            const bool textLine = (y >= 120 && y <= 620) && ((y % 18) < 6);
            for (std::int32_t x = 0; x < kWidth; ++x) {
                const auto idx =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(kWidth) +
                 static_cast<std::size_t>(x)) * 4U;
                const bool glyph = textLine && (x >= 160 && x <= 1480) && ((x % 11) < 6);
                bgra[idx + 0U] = glyph ? std::uint8_t{235U} : gradB;
                bgra[idx + 1U] = glyph ? std::uint8_t{238U} : gradG;
                bgra[idx + 2U] = glyph ? std::uint8_t{242U} : gradR;
                bgra[idx + 3U] = 255U;
            }
        }
    }

    void paintPatch(
        std::vector<std::uint8_t> &bgra,
        std::int32_t rx,
        std::int32_t ry,
        std::int32_t rw,
        std::int32_t rh,
        std::uint8_t seed) {
        for (std::int32_t y = ry; y < ry + rh; ++y) {
            for (std::int32_t x = rx; x < rx + rw; ++x) {
                const auto idx =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(kWidth) +
                 static_cast<std::size_t>(x)) * 4U;
                bgra[idx + 0U] = static_cast<std::uint8_t>(seed ^ static_cast<std::uint8_t>(x));
                bgra[idx + 1U] = static_cast<std::uint8_t>(seed + static_cast<std::uint8_t>(y));
                bgra[idx + 2U] = static_cast<std::uint8_t>(200U - seed);
                bgra[idx + 3U] = 255U;
            }
        }
    }

    [[nodiscard]] double percentile(std::vector<double> samples, double p) {
        if (samples.empty()) {
            return 0.0;
        }
        std::sort(samples.begin(), samples.end());
        const auto idx = static_cast<std::size_t>(
            std::clamp(p * static_cast<double>(samples.size() - 1U),
                       0.0,
                       static_cast<double>(samples.size() - 1U)));
        return samples[idx];
    }

        void runScenario(
        const std::string &name,
        bool twoCorners,
        const BenchOptions &opts,
        Transport &agent,
        Transport &viewer) {
        std::vector<std::uint8_t> baseFrame;
        fillCalmDesktopFrame(baseFrame, 0U);

        std::vector<std::uint8_t> dirtyBgra;
        std::vector<std::uint8_t> encodedPayload;
        std::vector<std::uint8_t> wire;
        std::vector<double> rttMs;
        rttMs.reserve(opts.framesPerScenario);

        std::uint64_t totalRawBytes = 0ULL;
        std::uint64_t totalWireBytes = 0ULL;
        const auto startAll = SteadyClock::now();

        for (std::size_t i = 0U; i < opts.framesPerScenario; ++i) {
            std::vector<std::uint8_t> frame = baseFrame;
            ra::core::Rect dirty{0, 0, kWidth, kHeight};
            if (twoCorners) {
                ra::core::DirtyRegionAccumulator acc{};
                const ra::core::Rect topLeft{16 + static_cast<std::int32_t>(i % 20U), 16, 32, 32};
                const ra::core::Rect bottomRight{1840, 1020, 48, 32};
                paintPatch(frame, topLeft.x, topLeft.y, topLeft.width, topLeft.height,
                           static_cast<std::uint8_t>(i * 7U));
                paintPatch(frame, bottomRight.x, bottomRight.y, bottomRight.width, bottomRight.height,
                           static_cast<std::uint8_t>(i * 13U));
                acc.addClamped(topLeft, kWidth, kHeight);
                acc.addClamped(bottomRight, kWidth, kHeight);
                dirty = acc.take().value();
            } else {
                fillCalmDesktopFrame(frame, i);
            }

            const auto srcStride = static_cast<std::size_t>(kWidth) * 4U;
            const auto rowBytes = static_cast<std::size_t>(dirty.width) * 4U;
            dirtyBgra.resize(rowBytes * static_cast<std::size_t>(dirty.height));
            for (std::int32_t row = 0; row < dirty.height; ++row) {
                const auto srcOff =
                    static_cast<std::size_t>(dirty.y + row) * srcStride +
                    static_cast<std::size_t>(dirty.x) * 4U;
                std::copy_n(
                    frame.data() + srcOff,
                    rowBytes,
                    dirtyBgra.data() + static_cast<std::size_t>(row) * rowBytes);
            }

            totalRawBytes += static_cast<std::uint64_t>(dirtyBgra.size());

            bool compressed = false;
            ra::proto::CompressionCodec codec = ra::proto::CompressionCodec::None;
            if (opts.codecName == "jpeg") {
                compressed = ra::core::tryCompressBgraJpeg(
                    dirty, dirtyBgra, encodedPayload, opts.jpegQuality);
                if (compressed) {
                    codec = ra::proto::CompressionCodec::Jpeg;
                }
            } else {
                compressed = ra::core::tryCompressBgraLz4(dirtyBgra, encodedPayload);
                if (compressed) {
                    codec = ra::proto::CompressionCodec::Lz4;
                }
            }

            ra::proto::FrameUpdateMessage msg{};
            msg.screenWidth = static_cast<std::uint16_t>(kWidth);
            msg.screenHeight = static_cast<std::uint16_t>(kHeight);
            msg.compression = codec;
            msg.update.dirtyRect = dirty;
            msg.update.pixelsBgra = compressed ? encodedPayload : dirtyBgra;

            wire.clear();
            const auto serErr =
                ra::proto::serializeMessage(ra::proto::ProtocolMessage{std::move(msg)}, wire);
            if (serErr != ra::proto::ProtocolError::None) {
                std::cerr << "[bench] serializeMessage failed: "
                          << static_cast<unsigned>(serErr) << '\n';
                return;
            }
            totalWireBytes += static_cast<std::uint64_t>(wire.size());

            const auto t0 = SteadyClock::now();
            agent.writeAll(wire);
            for (;;) {
                const auto rx = readFrameWire(viewer);
                const auto dec = ra::proto::tryDecodeFrame(rx);
                if (dec.status == ra::proto::DecodeFrameStatus::Ok &&
                    dec.frame.header.type == ra::proto::MessageType::FrameUpdate) {
                    break;
                }
            }
            rttMs.push_back(
                std::chrono::duration<double, std::milli>(SteadyClock::now() - t0).count());
        }

        const double elapsedSec = std::max(
            0.001, std::chrono::duration<double>(SteadyClock::now() - startAll).count());
        const double fps = static_cast<double>(opts.framesPerScenario) / elapsedSec;
        const double avgKiB =
            (static_cast<double>(totalWireBytes) / static_cast<double>(opts.framesPerScenario)) / 1024.0;
        const double mibPerSec = (static_cast<double>(totalWireBytes) / (1024.0 * 1024.0)) / elapsedSec;
        const double mbitPerSec = (static_cast<double>(totalWireBytes) * 8.0 / 1'000'000.0) / elapsedSec;
        const double ratio =
            totalWireBytes > 0ULL
                ? static_cast<double>(totalRawBytes) / static_cast<double>(totalWireBytes)
                : 0.0;

        std::cout << "[bench] scenario=" << name
                  << " codec=" << opts.codecName
                  << " frames=" << opts.framesPerScenario
                  << " fps=" << fps
                  << " wireBytes=" << totalWireBytes
                  << " avgFrameKiB=" << avgKiB
                  << " MiB/s=" << mibPerSec
                  << " Mbit/s=" << mbitPerSec
                  << " ratio=" << ratio << 'x'
                  << " p50Ms=" << percentile(rttMs, 0.50)
                  << " p95Ms=" << percentile(rttMs, 0.95)
                  << '\n';
    }

}

// namespace
int main(int argc, char *argv[]) {
    BenchOptions opts{};
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        if (arg == "--host" && i + 1 < argc) {
            opts.host = argv[++i];
        } else if (arg == "--port" && i + 1 < argc) {
            opts.port = argv[++i];
        } else if (arg == "--tls-ca" && i + 1 < argc) {
            opts.tlsCaFile = argv[++i];
        } else if (arg == "--codec" && i + 1 < argc) {
            opts.codecName = argv[++i];
        } else if (arg == "--frames" && i + 1 < argc) {
            opts.framesPerScenario = static_cast<std::size_t>(std::stoul(argv[++i]));
        } else if (arg == "--quality" && i + 1 < argc) {
            opts.jpegQuality = std::stoi(argv[++i]);
        }
    }

    std::unique_ptr<asio::io_context> localIo{};
    std::unique_ptr<ra::relay::SessionRegistry> localRegistry{};
    std::unique_ptr<ra::relay::RelayServer> localRelay{};
    std::thread relayThread{};
    std::string connectPort = opts.port;

    if (opts.port == "0") {
        localIo = std::make_unique<asio::io_context>();
        localRegistry = std::make_unique<ra::relay::SessionRegistry>(std::chrono::seconds{60});
        ra::relay::RelayConfig cfg{};
        cfg.bindAddress = opts.host;
        cfg.port = 0U;
        localRelay = std::make_unique<ra::relay::RelayServer>(*localIo, *localRegistry, cfg);
        connectPort = std::to_string(localRelay->localPort());
        localRelay->start();
        relayThread = std::thread([&localIo]() { localIo->run(); });
    }

    asio::io_context clientIo{};
#if RA_ENABLE_TLS
    std::unique_ptr<asio::ssl::context> sslCtx{};
    if (!opts.tlsCaFile.empty()) {
        sslCtx = std::make_unique<asio::ssl::context>(asio::ssl::context::tlsv12_client);
        sslCtx->load_verify_file(opts.tlsCaFile);
        sslCtx->set_verify_mode(asio::ssl::verify_peer);
        sslCtx->set_verify_callback(asio::ssl::host_name_verification(opts.host));
    }
    Transport agent = connectClient(clientIo, sslCtx.get(), opts.host, connectPort);
    Transport viewer = connectClient(clientIo, sslCtx.get(), opts.host, connectPort);
#else
    Transport agent = connectClient(clientIo, opts.host, connectPort);
    Transport viewer = connectClient(clientIo, opts.host, connectPort);
#endif

    std::vector<std::uint8_t> hsWire;
    (void) ra::proto::serializeMessage(
        ra::proto::HandshakeMessage{.role = ra::proto::ClientRole::Agent, .token = ""}, hsWire);
    agent.writeAll(hsWire);

    const auto ackWire = readFrameWire(agent);
    const auto ackDec = ra::proto::tryDecodeFrame(ackWire);
    const auto ackMsg = ra::proto::deserializeMessage(ackDec.frame);
    const std::string token = std::get<ra::proto::HandshakeMessage>(ackMsg.value).token;

    hsWire.clear();
    (void) ra::proto::serializeMessage(
        ra::proto::HandshakeMessage{.role = ra::proto::ClientRole::Viewer, .token = token}, hsWire);
    viewer.writeAll(hsWire);
    (void) readFrameWire(agent);

    runScenario("calm_desktop", false, opts, agent, viewer);
    runScenario("two_corners", true, opts, agent, viewer);

    if (localRelay) {
        localRelay->stop();
        relayThread.join();
    }
    return 0;
}
