#pragma once

#include "ra/core/lz4_codec.hpp"
#include "ra/core/screen_capturer.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ra::core {
    inline constexpr std::size_t kJpegHeaderSize = 4U;
    inline constexpr int kDefaultJpegQuality = 75;

    // Возвращает true, если JPEG дал выигрыш (4 + jpegSize < rawBgra.size())
    // и записал результат в outEncoded. Иначе возвращает false (откат на None).
    [[nodiscard]] bool tryCompressBgraJpeg(
        const Rect &dirtyRect,
        std::span<const std::uint8_t> rawBgra,
        std::vector<std::uint8_t> &outEncoded,
        int quality = kDefaultJpegQuality);

    [[nodiscard]] CodecStatus decompressBgraJpeg(
        const Rect &dirtyRect,
        std::span<const std::uint8_t> encodedPayload,
        std::vector<std::uint8_t> &outRawBgra);
} // namespace ra::core
