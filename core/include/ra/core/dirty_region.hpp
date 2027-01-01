#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "ra/core/screen_capturer.hpp"

namespace ra::core {
    [[nodiscard]] inline bool isEmptyRect(const Rect &r) noexcept {
        return r.width <= 0 || r.height <= 0;
    }

    [[nodiscard]] inline std::optional<Rect> clampRectToBounds(
        const Rect &rect,
        std::int32_t boundsWidth,
        std::int32_t boundsHeight) noexcept {
        if (boundsWidth <= 0 || boundsHeight <= 0 || isEmptyRect(rect)) {
            return std::nullopt;
        }

        const auto left = std::clamp<std::int64_t>(rect.x, 0, boundsWidth);
        const auto top = std::clamp<std::int64_t>(rect.y, 0, boundsHeight);
        const auto right = std::clamp<std::int64_t>(
            static_cast<std::int64_t>(rect.x) + static_cast<std::int64_t>(rect.width),
            0,
            boundsWidth);
        const auto bottom = std::clamp<std::int64_t>(
            static_cast<std::int64_t>(rect.y) + static_cast<std::int64_t>(rect.height),
            0,
            boundsHeight);

        if (right <= left || bottom <= top) {
            return std::nullopt;
        }

        return Rect{
            .x = static_cast<std::int32_t>(left),
            .y = static_cast<std::int32_t>(top),
            .width = static_cast<std::int32_t>(right - left),
            .height = static_cast<std::int32_t>(bottom - top),
        };
    }

    [[nodiscard]] inline Rect unionRects(const Rect &a, const Rect &b) noexcept {
        if (isEmptyRect(a)) {
            return isEmptyRect(b) ? Rect{} : b;
        }
        if (isEmptyRect(b)) {
            return a;
        }

        const auto left = std::min(static_cast<std::int64_t>(a.x), static_cast<std::int64_t>(b.x));
        const auto top = std::min(static_cast<std::int64_t>(a.y), static_cast<std::int64_t>(b.y));
        const auto right = std::max(
            static_cast<std::int64_t>(a.x) + static_cast<std::int64_t>(a.width),
            static_cast<std::int64_t>(b.x) + static_cast<std::int64_t>(b.width));
        const auto bottom = std::max(
            static_cast<std::int64_t>(a.y) + static_cast<std::int64_t>(a.height),
            static_cast<std::int64_t>(b.y) + static_cast<std::int64_t>(b.height));

        return Rect{
            .x = static_cast<std::int32_t>(left),
            .y = static_cast<std::int32_t>(top),
            .width = static_cast<std::int32_t>(right - left),
            .height = static_cast<std::int32_t>(bottom - top),
        };
    }

    class DirtyRegionAccumulator {
    public:
        void add(const Rect &rect) noexcept {
            if (isEmptyRect(rect)) {
                return;
            }
            pending_ = pending_.has_value() ? unionRects(*pending_, rect) : rect;
        }

        void addClamped(const Rect &rect,
                        std::int32_t boundsWidth,
                        std::int32_t boundsHeight) noexcept {
            if (const auto clamped = clampRectToBounds(rect, boundsWidth, boundsHeight)) {
                add(*clamped);
            }
        }

        [[nodiscard]] bool hasPending() const noexcept {
            return pending_.has_value();
        }

        [[nodiscard]] std::optional<Rect> peek() const noexcept {
            return pending_;
        }

        [[nodiscard]] std::optional<Rect> take() noexcept {
            const auto out = pending_;
            pending_.reset();
            return out;
        }

    private:
        std::optional<Rect> pending_{};
    };

    class ShadowFramebuffer {
    public:
        ShadowFramebuffer(std::int32_t width, std::int32_t height)
            : width_(width),
              height_(height),
              pixels_(static_cast<std::size_t>(width) *
                      static_cast<std::size_t>(height) * 4U,
                      0U) {
        }

        [[nodiscard]] std::int32_t width() const noexcept {
            return width_;
        }

        [[nodiscard]] std::int32_t height() const noexcept {
            return height_;
        }

        [[nodiscard]] bool hasPending() const noexcept {
            return dirty_.hasPending();
        }

        bool applyUpdate(const FrameUpdate &update) noexcept {
            bool changed = false;
            for (const auto &mv: update.moveRects) {
                if (applyMove(mv)) {
                    changed = true;
                }
            }

            const auto clamped = clampRectToBounds(update.dirtyRect, width_, height_);
            if (!clamped.has_value()) {
                return changed;
            }

            const auto expectedBytes =
                    static_cast<std::size_t>(update.dirtyRect.width) *
                    static_cast<std::size_t>(update.dirtyRect.height) * 4U;
            if (update.pixelsBgra.size() != expectedBytes) {
                return changed;
            }

            const auto srcRowBytes = static_cast<std::size_t>(update.dirtyRect.width) * 4U;
            const auto dstStride = static_cast<std::size_t>(width_) * 4U;
            const auto copyRowBytes = static_cast<std::size_t>(clamped->width) * 4U;
            const auto srcSkipX = static_cast<std::size_t>(clamped->x - update.dirtyRect.x) * 4U;
            const auto srcSkipY = static_cast<std::size_t>(clamped->y - update.dirtyRect.y);

            for (std::int32_t row = 0; row < clamped->height; ++row) {
                const auto srcOffset =
                        (srcSkipY + static_cast<std::size_t>(row)) * srcRowBytes + srcSkipX;
                const auto dstOffset =
                        static_cast<std::size_t>(clamped->y + row) * dstStride +
                        static_cast<std::size_t>(clamped->x) * 4U;
                std::copy_n(
                    update.pixelsBgra.data() + srcOffset,
                    copyRowBytes,
                    pixels_.data() + dstOffset);
            }

            dirty_.add(*clamped);
            return true;
        }

        bool takeCoalesced(Rect &outRect, std::vector<std::uint8_t> &outBgra) {
            const auto pending = dirty_.take();
            if (!pending.has_value()) {
                outRect = Rect{};
                outBgra.clear();
                return false;
            }

            outRect = *pending;
            const auto copyRowBytes = static_cast<std::size_t>(outRect.width) * 4U;
            const auto srcStride = static_cast<std::size_t>(width_) * 4U;
            const auto totalBytes = copyRowBytes * static_cast<std::size_t>(outRect.height);
            outBgra.resize(totalBytes);

            for (std::int32_t row = 0; row < outRect.height; ++row) {
                const auto srcOffset =
                        static_cast<std::size_t>(outRect.y + row) * srcStride +
                        static_cast<std::size_t>(outRect.x) * 4U;
                const auto dstOffset = static_cast<std::size_t>(row) * copyRowBytes;
                std::copy_n(
                    pixels_.data() + srcOffset,
                    copyRowBytes,
                    outBgra.data() + dstOffset);
            }
            return true;
        }

        bool applyMove(const MoveRect &move) {
            const auto &dst = move.dstRect;
            if (isEmptyRect(dst) || width_ <= 0 || height_ <= 0) {
                return false;
            }
            const auto maxW = static_cast<std::int64_t>(width_);
            const auto maxH = static_cast<std::int64_t>(height_);
            const auto srcX = static_cast<std::int64_t>(move.srcX);
            const auto srcY = static_cast<std::int64_t>(move.srcY);
            const auto dstX = static_cast<std::int64_t>(dst.x);
            const auto dstY = static_cast<std::int64_t>(dst.y);
            const auto w = static_cast<std::int64_t>(dst.width);
            const auto h = static_cast<std::int64_t>(dst.height);
            if (srcX < 0 || srcY < 0 || srcX + w > maxW || srcY + h > maxH ||
                dstX < 0 || dstY < 0 || dstX + w > maxW || dstY + h > maxH) {
                return false;
            }

            const auto stride = static_cast<std::size_t>(width_) * 4U;
            const auto rowBytes = static_cast<std::size_t>(dst.width) * 4U;
            const auto totalBytes = rowBytes * static_cast<std::size_t>(dst.height);
            moveScratch_.resize(totalBytes);

            for (std::int32_t row = 0; row < dst.height; ++row) {
                const auto srcOffset =
                        static_cast<std::size_t>(move.srcY + row) * stride +
                        static_cast<std::size_t>(move.srcX) * 4U;
                std::copy_n(
                    pixels_.data() + srcOffset,
                    rowBytes,
                    moveScratch_.data() + static_cast<std::size_t>(row) * rowBytes);
            }

            for (std::int32_t row = 0; row < dst.height; ++row) {
                const auto dstOffset =
                        static_cast<std::size_t>(dst.y + row) * stride +
                        static_cast<std::size_t>(dst.x) * 4U;
                std::copy_n(
                    moveScratch_.data() + static_cast<std::size_t>(row) * rowBytes,
                    rowBytes,
                    pixels_.data() + dstOffset);
            }
            return true;
        }

        void markFullDirty() noexcept {
            dirty_.addClamped(Rect{0, 0, width_, height_}, width_, height_);
        }

    private:
        std::int32_t width_{0};
        std::int32_t height_{0};
        std::vector<std::uint8_t> pixels_{};
        std::vector<std::uint8_t> moveScratch_{};
        DirtyRegionAccumulator dirty_{};
    };
} // namespace ra::core
