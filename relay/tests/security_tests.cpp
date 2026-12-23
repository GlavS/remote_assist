#include "ra/proto/frame.hpp"
#include "ra/proto/messages.hpp"
#include "ra/relay/rate_limiter.hpp"
#include "ra/relay/relay_server.hpp"
#include "ra/relay/session_registry.hpp"

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#if RA_ENABLE_TLS
#include <boost/asio/ssl.hpp>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {
    void require(bool condition, const char *expr, int line) {
        if (!condition) {
            std::cerr << "ra_security_tests failed at line " << line << ": " << expr << '\n';
            std::exit(1);
        }
    }

#define RA_REQUIRE(cond) require((cond), #cond, __LINE__)

    void testRateLimiter() {
        using ra::relay::RateClock;
        const auto t0 = RateClock::now();
        ra::relay::RateLimiter limiter{2U, std::chrono::seconds{10}, 64U};

        RA_REQUIRE(limiter.allow("10.0.0.1", t0));
        RA_REQUIRE(limiter.allow("10.0.0.1", t0 + std::chrono::seconds{1}));
        RA_REQUIRE(!limiter.allow("10.0.0.1", t0 + std::chrono::seconds{2}));
        RA_REQUIRE(limiter.isBlocked("10.0.0.1", t0 + std::chrono::seconds{2}));

        // Другой IP не затронут.
        RA_REQUIRE(limiter.allow("10.0.0.2", t0 + std::chrono::seconds{2}));

        // После истечения окна лимит сбрасывается и старые записи очищаются.
        RA_REQUIRE(limiter.allow("10.0.0.1", t0 + std::chrono::seconds{11}));
        RA_REQUIRE(limiter.purgeExpired(t0 + std::chrono::seconds{30}) == 2U);
        RA_REQUIRE(limiter.trackedKeyCount() == 0U);

        // Граница recordEvent(): лишние события сверх maxEvents не удлиняют окно блокировки.
        ra::relay::RateLimiter eventLimiter{2U, std::chrono::seconds{10}, 64U};
        eventLimiter.recordEvent("10.0.0.3", t0);
        eventLimiter.recordEvent("10.0.0.3", t0 + std::chrono::seconds{1});
        eventLimiter.recordEvent("10.0.0.3", t0 + std::chrono::seconds{2});
        RA_REQUIRE(eventLimiter.isBlocked("10.0.0.3", t0 + std::chrono::seconds{2}));
        RA_REQUIRE(!eventLimiter.isBlocked("10.0.0.3", t0 + std::chrono::seconds{11}));

    }

#if RA_ENABLE_TLS
    void writeSelfSignedCertAndKey(
        const std::filesystem::path &certPath,
        const std::filesystem::path &keyPath) {
        EVP_PKEY_CTX *kctx = EVP_PKEY_CTX_new_id(EVP_PKEY_RSA, nullptr);
        RA_REQUIRE(kctx != nullptr);
        RA_REQUIRE(EVP_PKEY_keygen_init(kctx) > 0);
        RA_REQUIRE(EVP_PKEY_CTX_set_rsa_keygen_bits(kctx, 2048) > 0);
        EVP_PKEY *pkey = nullptr;
        RA_REQUIRE(EVP_PKEY_keygen(kctx, &pkey) > 0);
        EVP_PKEY_CTX_free(kctx);

        X509 *cert = X509_new();
        RA_REQUIRE(cert != nullptr);
        X509_set_version(cert, 2L);
        ASN1_INTEGER_set(X509_get_serialNumber(cert), 1L);
        X509_gmtime_adj(X509_get_notBefore(cert), -60L);
        X509_gmtime_adj(X509_get_notAfter(cert), 3600L);
        X509_set_pubkey(cert, pkey);

        X509_NAME *name = X509_get_subject_name(cert);
        X509_NAME_add_entry_by_txt(
            name,
            "CN",
            MBSTRING_ASC,
            reinterpret_cast<const unsigned char *>("127.0.0.1"),
            -1,
            -1,
            0);
        X509_set_issuer_name(cert, name);

        X509V3_CTX v3ctx{};
        X509V3_set_ctx(&v3ctx, cert, cert, nullptr, nullptr, 0);
        X509_EXTENSION *san = X509V3_EXT_conf_nid(
            nullptr,
            &v3ctx,
            NID_subject_alt_name,
            "IP:127.0.0.1");
        RA_REQUIRE(san != nullptr);
        X509_add_ext(cert, san, -1);
        X509_EXTENSION_free(san);

        RA_REQUIRE(X509_sign(cert, pkey, EVP_sha256()) > 0);

        FILE *certFile = std::fopen(certPath.c_str(), "wb");
        RA_REQUIRE(certFile != nullptr);
        RA_REQUIRE(PEM_write_X509(certFile, cert) == 1);
        std::fclose(certFile);

        FILE *keyFile = std::fopen(keyPath.c_str(), "wb");
        RA_REQUIRE(keyFile != nullptr);
        RA_REQUIRE(PEM_write_PrivateKey(keyFile, pkey, nullptr, nullptr, 0, nullptr, nullptr) == 1);
        std::fclose(keyFile);

        X509_free(cert);
        EVP_PKEY_free(pkey);
    }

    void testTlsRelayPairingAndUntrustedRejection() {
        namespace asio = boost::asio;
        using tcp = asio::ip::tcp;

        const auto tmpDir = std::filesystem::temp_directory_path();
        const auto certPath = tmpDir / "ra_test_relay_cert.pem";
        const auto keyPath = tmpDir / "ra_test_relay_key.pem";
        writeSelfSignedCertAndKey(certPath, keyPath);

        asio::io_context serverIo;
        ra::relay::SessionRegistry registry{std::chrono::seconds{60}};
        const std::string token = registry.issueToken();
        RA_REQUIRE(!token.empty());

        ra::relay::RelayConfig cfg{};
        cfg.bindAddress = "127.0.0.1";
        cfg.port = 0U;
        cfg.useTls = true;
        cfg.tlsCertFile = certPath.string();
        cfg.tlsKeyFile = keyPath.string();

        ra::relay::RelayServer server{serverIo, registry, cfg};
        const std::uint16_t port = server.localPort();
        RA_REQUIRE(port != 0U);
        server.start();

        std::thread serverThread{[&serverIo]() { serverIo.run(); }};

        {
            asio::io_context clientIo;
            const tcp::endpoint ep{asio::ip::make_address("127.0.0.1"), port};

            // 1. Клиент без доверенного CA обязан получить ошибку проверки сертификата.
            asio::ssl::context untrustedCtx{asio::ssl::context::tlsv12_client};
            untrustedCtx.set_verify_mode(asio::ssl::verify_peer);
            untrustedCtx.set_verify_callback(asio::ssl::host_name_verification("127.0.0.1"));
            asio::ssl::stream<tcp::socket> untrustedStream{clientIo, untrustedCtx};
            untrustedStream.lowest_layer().connect(ep);
            boost::system::error_code untrustedEc;
            (void) untrustedStream.handshake(asio::ssl::stream_base::client, untrustedEc);
            RA_REQUIRE(static_cast<bool>(untrustedEc));

            // 2. Два клиента с доверенным CA успешно спариваются и обмениваются Ping по TLS.
            asio::ssl::context trustedCtx{asio::ssl::context::tlsv12_client};
            trustedCtx.load_verify_file(certPath.string());
            trustedCtx.set_verify_mode(asio::ssl::verify_peer);
            trustedCtx.set_verify_callback(asio::ssl::host_name_verification("127.0.0.1"));

            asio::ssl::stream<tcp::socket> agent{clientIo, trustedCtx};
            asio::ssl::stream<tcp::socket> viewer{clientIo, trustedCtx};
            agent.lowest_layer().connect(ep);
            viewer.lowest_layer().connect(ep);
            agent.handshake(asio::ssl::stream_base::client);
            viewer.handshake(asio::ssl::stream_base::client);

            std::vector<std::uint8_t> agentHs;
            std::vector<std::uint8_t> viewerHs;
            std::vector<std::uint8_t> pingWire;
            RA_REQUIRE(ra::proto::serializeMessage(
                ra::proto::HandshakeMessage{ra::proto::ClientRole::Agent, token},
                agentHs) == ra::proto::ProtocolError::None);
            RA_REQUIRE(ra::proto::serializeMessage(
                ra::proto::HandshakeMessage{ra::proto::ClientRole::Viewer, token},
                viewerHs) == ra::proto::ProtocolError::None);
            RA_REQUIRE(ra::proto::serializeMessage(
                ra::proto::PingMessage{.nonce = 77ULL},
                pingWire) == ra::proto::ProtocolError::None);

            asio::write(agent, asio::buffer(agentHs));
            asio::write(viewer, asio::buffer(viewerHs));
            asio::write(viewer, asio::buffer(pingWire));

            std::vector<std::uint8_t> rx(pingWire.size());
            asio::read(agent, asio::buffer(rx));
            const auto decoded = ra::proto::tryDecodeFrame(rx);
            RA_REQUIRE(decoded.status == ra::proto::DecodeFrameStatus::Ok);
            RA_REQUIRE(decoded.frame.header.type == ra::proto::MessageType::Ping);
        }

        server.stop();
        serverThread.join();

        std::error_code ec;
        std::filesystem::remove(certPath, ec);
        std::filesystem::remove(keyPath, ec);
    }
#endif
} // namespace

int main() {
    testRateLimiter();
#if RA_ENABLE_TLS
    testTlsRelayPairingAndUntrustedRejection();
#endif
    std::cout << "All security tests passed.\n";
    return 0;
}
