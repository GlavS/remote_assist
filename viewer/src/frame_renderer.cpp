#include "ra/viewer/frame_renderer.hpp"

#include <cstddef>

namespace ra::viewer {
    void ensureRemoteTextures(SDL_Renderer *renderer,
                              std::int32_t nextW,
                              std::int32_t nextH,
                              UniqueTexture &canvas,
                              UniqueTexture &scratch,
                              std::int32_t &remoteWidth,
                              std::int32_t &remoteHeight) {
        if (canvas != nullptr && scratch != nullptr &&
            nextW == remoteWidth && nextH == remoteHeight) {
            return;
        }
        canvas.reset(SDL_CreateTexture(renderer,
                                       SDL_PIXELFORMAT_ARGB8888,
                                       SDL_TEXTUREACCESS_TARGET,
                                       nextW,
                                       nextH));
        scratch.reset(SDL_CreateTexture(renderer,
                                        SDL_PIXELFORMAT_ARGB8888,
                                        SDL_TEXTUREACCESS_TARGET,
                                        nextW,
                                        nextH));
        if (canvas != nullptr) {
            SDL_SetTextureBlendMode(canvas.get(), SDL_BLENDMODE_NONE);
            SDL_SetRenderTarget(renderer, canvas.get());
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            SDL_SetRenderTarget(renderer, nullptr);
        }
        if (scratch != nullptr) {
            SDL_SetTextureBlendMode(scratch.get(), SDL_BLENDMODE_NONE);
        }
        remoteWidth = nextW;
        remoteHeight = nextH;
    }

    void applyFrameMove(const ra::proto::FrameMoveMessage &msg,
                        SDL_Renderer *renderer,
                        UniqueTexture &canvas,
                        UniqueTexture &scratch,
                        std::int32_t &remoteWidth,
                        std::int32_t &remoteHeight) {
        const auto nextW = static_cast<std::int32_t>(msg.screenWidth);
        const auto nextH = static_cast<std::int32_t>(msg.screenHeight);
        if (nextW <= 0 || nextH <= 0) {
            return;
        }
        ensureRemoteTextures(
            renderer, nextW, nextH, canvas, scratch, remoteWidth, remoteHeight);
        if (canvas == nullptr || scratch == nullptr) {
            return;
        }

        for (const auto &mv: msg.moves) {
            const auto &dst = mv.dstRect;
            if (dst.width <= 0 || dst.height <= 0 ||
                mv.srcX < 0 || mv.srcY < 0 ||
                mv.srcX + dst.width > remoteWidth ||
                mv.srcY + dst.height > remoteHeight ||
                dst.x < 0 || dst.y < 0 ||
                dst.x + dst.width > remoteWidth ||
                dst.y + dst.height > remoteHeight) {
                continue;
            }
            const SDL_Rect srcRect{mv.srcX, mv.srcY, dst.width, dst.height};
            const SDL_Rect stageRect{0, 0, dst.width, dst.height};
            const SDL_Rect dstRect{dst.x, dst.y, dst.width, dst.height};

            SDL_SetRenderTarget(renderer, scratch.get());
            SDL_RenderCopy(renderer, canvas.get(), &srcRect, &stageRect);
            SDL_SetRenderTarget(renderer, canvas.get());
            SDL_RenderCopy(renderer, scratch.get(), &stageRect, &dstRect);
        }
        SDL_SetRenderTarget(renderer, nullptr);
    }

    void applyFrameUpdate(const ra::proto::FrameUpdateMessage &msg,
                          SDL_Renderer *renderer,
                          UniqueTexture &canvas,
                          UniqueTexture &scratch,
                          std::int32_t &remoteWidth,
                          std::int32_t &remoteHeight) {
        const auto nextW = static_cast<std::int32_t>(msg.screenWidth);
        const auto nextH = static_cast<std::int32_t>(msg.screenHeight);
        if (nextW <= 0 || nextH <= 0) {
            return;
        }
        ensureRemoteTextures(
            renderer, nextW, nextH, canvas, scratch, remoteWidth, remoteHeight);

        const auto &rect = msg.update.dirtyRect;
        if (canvas == nullptr || rect.width <= 0 || rect.height <= 0 ||
            rect.x < 0 || rect.y < 0 || rect.x + rect.width > remoteWidth ||
            rect.y + rect.height > remoteHeight) {
            return;
        }

        const auto requiredBytes = static_cast<std::size_t>(rect.width) *
                                   static_cast<std::size_t>(rect.height) * 4U;
        if (msg.update.pixelsBgra.size() < requiredBytes) {
            return;
        }

        const SDL_Rect dst{rect.x, rect.y, rect.width, rect.height};
        const int pitch = rect.width * 4;
        SDL_UpdateTexture(canvas.get(), &dst, msg.update.pixelsBgra.data(), pitch);
    }
} // namespace ra::viewer
