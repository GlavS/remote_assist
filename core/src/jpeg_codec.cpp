#include "ra/core/jpeg_codec.hpp"

#include <turbojpeg.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>

namespace ra::core {
    namespace {
        struct TjDestroyer {
            void operator()(void *handle) const noexcept {
                if (handle != nullptr) {
                    (void) tjDestroy(handle);
                }
            }
        };

        struct TjBufferFreer {
            void operator()(unsigned char *ptr) const noexcept {
                if (ptr != nullptr) {
                    tjFree(ptr);
                }
            }
        };

        using UniqueTjHandle = std::unique_ptr<void, TjDestroyer>;
        using UniqueTjBuffer = std::unique_ptr<unsigned char, TjBufferFreer>;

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

    bool tryCompressBgraJpeg(
        const Rect &dirtyRect,
        std::span<const std::uint8_t> rawBgra,
        std::vector<std::uint8_t> &outEncoded,
        int quality) {
        outEncoded.clear();

        std::size_t expectedBytes = 0U;
        if (computeExpectedBgraSize(dirtyRect, expectedBytes) != CodecStatus::Ok ||
            rawBgra.size() != expectedBytes) {
            return false;
        }

        UniqueTjHandle handle{tjInitCompress()};
        if (!handle) {
            return false;
        }

        unsigned char *rawJpeg = nullptr;
        unsigned long jpegSize = 0UL;
        const int clampedQuality = std::clamp(quality, 1, 100);
        const int rc = tjCompress2(
            handle.get(),
            rawBgra.data(),
            dirtyRect.width,
            dirtyRect.width * 4,
            dirtyRect.height,
            TJPF_BGRX,
            &rawJpeg,
            &jpegSize,
            TJSAMP_420,
            clampedQuality,
            TJFLAG_FASTDCT);
        UniqueTjBuffer jpegGuard{rawJpeg};
        if (rc != 0 || !jpegGuard || jpegSize == 0UL) {
            return false;
        }

        const auto compressedBytes = static_cast<std::size_t>(jpegSize);
        if (compressedBytes > kMaxUncompressedBgraBytes - kJpegHeaderSize) {
            return false;
        }
        const std::size_t totalSize = kJpegHeaderSize + compressedBytes;
        if (totalSize >= rawBgra.size()) {
            return false;
        }

        outEncoded.resize(totalSize);
        writeBe32(outEncoded.data(), static_cast<std::uint32_t>(rawBgra.size()));
        std::memcpy(outEncoded.data() + kJpegHeaderSize, jpegGuard.get(), compressedBytes);
        return true;
    }

    CodecStatus decompressBgraJpeg(
        const Rect &dirtyRect,
        std::span<const std::uint8_t> encodedPayload,
        std::vector<std::uint8_t> &outRawBgra) {
        outRawBgra.clear();

        std::size_t expectedBytes = 0U;
        const CodecStatus dimStatus = computeExpectedBgraSize(dirtyRect, expectedBytes);
        if (dimStatus != CodecStatus::Ok) {
            return dimStatus;
        }

        if (encodedPayload.size() <= kJpegHeaderSize) {
            return CodecStatus::TruncatedHeader;
        }

        const std::uint32_t claimedRawSize = readBe32(encodedPayload.data());
        if (static_cast<std::size_t>(claimedRawSize) != expectedBytes) {
            return CodecStatus::RawSizeMismatch;
        }

        const auto jpegBytes = encodedPayload.subspan(kJpegHeaderSize);
        if (jpegBytes.size() > static_cast<std::size_t>(std::numeric_limits<unsigned long>::max())) {
            return CodecStatus::PayloadTooLarge;
        }

        UniqueTjHandle handle{tjInitDecompress()};
        if (!handle) {
            return CodecStatus::CorruptedStream;
        }

        int headerW = 0;
        int headerH = 0;
        int subsamp = 0;
        int colorspace = 0;
        if (tjDecompressHeader3(
                handle.get(),
                jpegBytes.data(),
                static_cast<unsigned long>(jpegBytes.size()),
                &headerW,
                &headerH,
                &subsamp,
                &colorspace) != 0) {
            return CodecStatus::CorruptedStream;
        }
        if (headerW != dirtyRect.width || headerH != dirtyRect.height) {
            return CodecStatus::InvalidDimensions;
        }

        outRawBgra.resize(expectedBytes);
        const int rc = tjDecompress2(
            handle.get(),
            jpegBytes.data(),
            static_cast<unsigned long>(jpegBytes.size()),
            outRawBgra.data(),
            dirtyRect.width,
            dirtyRect.width * 4,
            dirtyRect.height,
            TJPF_BGRX,
            TJFLAG_FASTDCT);
        if (rc != 0) {
            outRawBgra.clear();
            return CodecStatus::CorruptedStream;
        }

        return CodecStatus::Ok;
    }
} // namespace ra::core
