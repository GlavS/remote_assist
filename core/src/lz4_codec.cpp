#include "ra/core/lz4_codec.hpp"

#include <lz4.h>

#include <limits>

namespace ra::core {
    namespace {
        void writeBe32(std::uint8_t *dst, std::uint32_t value) noexcept {
            dst[0] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
            dst[1] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
            dst[2] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
            dst[3] = static_cast<std::uint8_t>(value & 0xFFU);
        }

        [[nodiscard]] std::uint32_t readBe32(const std::uint8_t *src) noexcept {
            const std::uint32_t b0 = src[0];
            const std::uint32_t b1 = src[1];
            const std::uint32_t b2 = src[2];
            const std::uint32_t b3 = src[3];
            return (b0 << 24U) | (b1 << 16U) | (b2 << 8U) | b3;
        }
    } // namespace

    CodecStatus computeExpectedBgraSize(const Rect &dirtyRect, std::size_t &outBytes) noexcept {
        outBytes = 0U;
        if (dirtyRect.width <= 0 || dirtyRect.height <= 0) {
            return CodecStatus::InvalidDimensions;
        }

        const auto w = static_cast<std::uint64_t>(dirtyRect.width);
        const auto h = static_cast<std::uint64_t>(dirtyRect.height);
        constexpr auto kMaxU64 = std::numeric_limits<std::uint64_t>::max();
        if (w > kMaxU64 / h) {
            return CodecStatus::SizeOverflow;
        }
        const std::uint64_t pixels = w * h;
        if (pixels > kMaxU64 / 4U) {
            return CodecStatus::SizeOverflow;
        }
        const std::uint64_t bytes = pixels * 4U;
        if (bytes > static_cast<std::uint64_t>(kMaxUncompressedBgraBytes)) {
            return CodecStatus::PayloadTooLarge;
        }

        outBytes = static_cast<std::size_t>(bytes);
        return CodecStatus::Ok;
    }

    bool tryCompressBgraLz4(
        std::span<const std::uint8_t> rawBgra,
        std::vector<std::uint8_t> &outEncoded) {
        outEncoded.clear();
        if (rawBgra.empty() || rawBgra.size() > kMaxUncompressedBgraBytes) {
            return false;
        }
        constexpr auto kMaxInt = static_cast<std::size_t>(std::numeric_limits<int>::max());
        if (rawBgra.size() > kMaxInt) {
            return false;
        }

        const auto srcSize = static_cast<int>(rawBgra.size());
        const int maxDstSize = LZ4_compressBound(srcSize);
        if (maxDstSize <= 0) {
            return false;
        }

        const auto boundSize = static_cast<std::size_t>(maxDstSize);
        outEncoded.resize(kLz4HeaderSize + boundSize);
        writeBe32(outEncoded.data(), static_cast<std::uint32_t>(rawBgra.size()));

        const int compressedBytes = LZ4_compress_default(
            reinterpret_cast<const char *>(rawBgra.data()),
            reinterpret_cast<char *>(outEncoded.data() + kLz4HeaderSize),
            srcSize,
            maxDstSize);

        if (compressedBytes <= 0) {
            outEncoded.clear();
            return false;
        }

        const auto totalSize = kLz4HeaderSize + static_cast<std::size_t>(compressedBytes);
        if (totalSize >= rawBgra.size()) {
            outEncoded.clear();
            return false;
        }

        outEncoded.resize(totalSize);
        return true;
    }

    CodecStatus decompressBgraLz4(
        const Rect &dirtyRect,
        std::span<const std::uint8_t> encodedPayload,
        std::vector<std::uint8_t> &outRawBgra) {
        outRawBgra.clear();

        std::size_t expectedBytes = 0U;
        const CodecStatus dimStatus = computeExpectedBgraSize(dirtyRect, expectedBytes);
        if (dimStatus != CodecStatus::Ok) {
            return dimStatus;
        }

        if (encodedPayload.size() <= kLz4HeaderSize) {
            return CodecStatus::TruncatedHeader;
        }

        const std::uint32_t claimedRawSize = readBe32(encodedPayload.data());
        if (static_cast<std::size_t>(claimedRawSize) != expectedBytes) {
            return CodecStatus::RawSizeMismatch;
        }

        const auto compressed = encodedPayload.subspan(kLz4HeaderSize);
        constexpr auto kMaxInt = static_cast<std::size_t>(std::numeric_limits<int>::max());
        if (compressed.size() > kMaxInt || expectedBytes > kMaxInt) {
            return CodecStatus::PayloadTooLarge;
        }

        outRawBgra.resize(expectedBytes);
        const int decodedBytes = LZ4_decompress_safe(
            reinterpret_cast<const char *>(compressed.data()),
            reinterpret_cast<char *>(outRawBgra.data()),
            static_cast<int>(compressed.size()),
            static_cast<int>(expectedBytes));

        if (decodedBytes < 0 || static_cast<std::size_t>(decodedBytes) != expectedBytes) {
            outRawBgra.clear();
            return CodecStatus::CorruptedStream;
        }

        return CodecStatus::Ok;
    }
} // namespace ra::core
