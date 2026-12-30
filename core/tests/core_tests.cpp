#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

#include "ra/core/dirty_region.hpp"
#include "ra/core/lz4_codec.hpp"
#include "ra/core/jpeg_codec.hpp"

namespace {
    void require(bool condition, const char *expr, int line) {
        if (!condition) {
            std::cerr << "ra_core_tests failed at line " << line << ": " << expr << '\n';
            std::exit(1);
        }
    }

#define RA_REQUIRE(cond) require((cond), #cond, __LINE__)

    void testLz4RoundTripAndFallback() {
        const ra::core::Rect rect{.x = 16, .y = 24, .width = 64, .height = 64};
        const auto byteCount =
                static_cast<std::size_t>(rect.width) *
                static_cast<std::size_t>(rect.height) * 4U;

        // 1. Хорошо сжимаемый однородный буфер
        std::vector<std::uint8_t> compressible(byteCount, 0x2AU);
        std::vector<std::uint8_t> encoded;
        RA_REQUIRE(ra::core::tryCompressBgraLz4(compressible, encoded));
        RA_REQUIRE(encoded.size() < compressible.size());

        std::vector<std::uint8_t> decoded;
        RA_REQUIRE(ra::core::decompressBgraLz4(rect, encoded, decoded) ==
            ra::core::CodecStatus::Ok);
        RA_REQUIRE(decoded == compressible);

        // 2. Поддельный rawSize (защита от decompression bomb)
        auto spoofed = encoded;
        spoofed[0] = 0x00U;
        spoofed[1] = 0xFFU;
        spoofed[2] = 0x00U;
        spoofed[3] = 0x00U;
        RA_REQUIRE(ra::core::decompressBgraLz4(rect, spoofed, decoded) ==
            ra::core::CodecStatus::RawSizeMismatch);

        // 3. Обрезанный сжатый поток
        const auto truncated = std::span<const std::uint8_t>(encoded).first(encoded.size() / 2U);
        RA_REQUIRE(ra::core::decompressBgraLz4(rect, truncated, decoded) ==
            ra::core::CodecStatus::CorruptedStream);

        // 4. Псевдослучайный несжимаемый буфер -> откат на None
        std::vector<std::uint8_t> noisy(byteCount);
        std::uint32_t state = 0x12345678U;
        for (auto &byte: noisy) {
            state = state * 1664525U + 1013904223U;
            byte = static_cast<std::uint8_t>((state >> 24U) & 0xFFU);
        }
        RA_REQUIRE(!ra::core::tryCompressBgraLz4(noisy, encoded));
        RA_REQUIRE(encoded.empty());
    }

    void testDirtyRegionCoalescing() {
        ra::core::DirtyRegionAccumulator acc{};
        RA_REQUIRE(!acc.hasPending());

        // Пустой прямоугольник игнорируется
        acc.add(ra::core::Rect{10, 10, 0, 5});
        RA_REQUIRE(!acc.hasPending());

        // Два разнесённых региона объединяются в общий bounding box
        acc.add(ra::core::Rect{10, 20, 30, 40});
        acc.add(ra::core::Rect{100, 50, 20, 30});
        const auto merged = acc.take();
        RA_REQUIRE(merged.has_value());
        RA_REQUIRE(merged->x == 10);
        RA_REQUIRE(merged->y == 20);
        RA_REQUIRE(merged->width == 110);
        RA_REQUIRE(merged->height == 60);
        RA_REQUIRE(!acc.hasPending());

        // Пересекающиеся регионы + проверка вырезки из ShadowFramebuffer
        ra::core::ShadowFramebuffer fb{16, 16};
        ra::core::FrameUpdate u1{
            .dirtyRect = ra::core::Rect{2, 2, 2, 2},
            .pixelsBgra = std::vector<std::uint8_t>(2U * 2U * 4U, 0x11U),
        };
        ra::core::FrameUpdate u2{
            .dirtyRect = ra::core::Rect{3, 3, 2, 2},
            .pixelsBgra = std::vector<std::uint8_t>(2U * 2U * 4U, 0x99U),
        };
        RA_REQUIRE(fb.applyUpdate(u1));
        RA_REQUIRE(fb.applyUpdate(u2));

        ra::core::Rect outRect{};
        std::vector<std::uint8_t> outBgra{};
        RA_REQUIRE(fb.takeCoalesced(outRect, outBgra));
        RA_REQUIRE(outRect.x == 2 && outRect.y == 2);
        RA_REQUIRE(outRect.width == 3 && outRect.height == 3);
        RA_REQUIRE(outBgra.size() == 3U * 3U * 4U);
        // Верхний левый пиксель (2,2) сохранил 0x11, нижний правый (4,4) получил 0x99
        RA_REQUIRE(outBgra.front() == 0x11U);
        RA_REQUIRE(outBgra.back() == 0x99U);
    }

        void testJpegRoundTripAndValidation() {
        const ra::core::Rect rect{.x = 0, .y = 0, .width = 64, .height = 64};
        const auto byteCount =
                static_cast<std::size_t>(rect.width) *
                static_cast<std::size_t>(rect.height) * 4U;

        std::vector<std::uint8_t> bgra(byteCount, 0x40U);
        for (std::size_t i = 3U; i < bgra.size(); i += 4U) {
            bgra[i] = 0xFFU;
        }

        std::vector<std::uint8_t> encoded;
        RA_REQUIRE(ra::core::tryCompressBgraJpeg(rect, bgra, encoded, 75));
        RA_REQUIRE(encoded.size() < bgra.size());

        std::vector<std::uint8_t> decoded;
        RA_REQUIRE(ra::core::decompressBgraJpeg(rect, encoded, decoded) ==
            ra::core::CodecStatus::Ok);
        RA_REQUIRE(decoded.size() == byteCount);

        // Поддельный rawSize (защита от decompression bomb)
        auto spoofed = encoded;
        spoofed[0] = 0x00U;
        spoofed[1] = 0xFFU;
        spoofed[2] = 0x00U;
        spoofed[3] = 0x00U;
        RA_REQUIRE(ra::core::decompressBgraJpeg(rect, spoofed, decoded) ==
            ra::core::CodecStatus::RawSizeMismatch);

        // Повреждённый JPEG-поток после валидного 4-байтного заголовка
        std::vector<std::uint8_t> corrupted(encoded.begin(), encoded.begin() + 4);
        corrupted.insert(corrupted.end(), {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01});
        RA_REQUIRE(ra::core::decompressBgraJpeg(rect, corrupted, decoded) ==
            ra::core::CodecStatus::CorruptedStream);


        // Несоответствие размеров rect и JPEG-заголовка
        const ra::core::Rect otherRect{.x = 0, .y = 0, .width = 32, .height = 64};
        std::vector<std::uint8_t> wrongSize = encoded;
        const auto otherBytes = static_cast<std::uint32_t>(32U * 64U * 4U);
        wrongSize[0] = static_cast<std::uint8_t>((otherBytes >> 24U) & 0xFFU);
        wrongSize[1] = static_cast<std::uint8_t>((otherBytes >> 16U) & 0xFFU);
        wrongSize[2] = static_cast<std::uint8_t>((otherBytes >> 8U) & 0xFFU);
        wrongSize[3] = static_cast<std::uint8_t>(otherBytes & 0xFFU);
        RA_REQUIRE(ra::core::decompressBgraJpeg(otherRect, wrongSize, decoded) ==
            ra::core::CodecStatus::InvalidDimensions);
    }

} // namespace

int main() {
    testLz4RoundTripAndFallback();
    testDirtyRegionCoalescing();
    testJpegRoundTripAndValidation();
    std::cout << "All ra_core tests passed.\n";
    return 0;
}
