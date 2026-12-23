#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "ra/core/screen_capturer.hpp"

namespace ra::core {
    inline constexpr std::size_t kLz4HeaderSize = 4U;
    inline constexpr std::size_t kMaxUncompressedBgraBytes = 16U * 1024U * 1024U;

    enum class CodecStatus : std::uint8_t {
        Ok = 0,
        InvalidDimensions,
        SizeOverflow,
        PayloadTooLarge,
        TruncatedHeader,
        RawSizeMismatch,
        CorruptedStream,
        CompressionFailed,
    };

    [[nodiscard]] CodecStatus computeExpectedBgraSize(
        const Rect &dirtyRect,
        std::size_t &outBytes) noexcept;

    // Возвращает true, если LZ4 дал выигрыш (4 + compressedSize < rawBgra.size())
    // и записал результат в outEncoded. Иначе возвращает false (откат на None).
    [[nodiscard]] bool tryCompressBgraLz4(
        std::span<const std::uint8_t> rawBgra,
        std::vector<std::uint8_t> &outEncoded);

    [[nodiscard]] CodecStatus decompressBgraLz4(
        const Rect &dirtyRect,
        std::span<const std::uint8_t> encodedPayload,
        std::vector<std::uint8_t> &outRawBgra);
} // namespace ra::core
