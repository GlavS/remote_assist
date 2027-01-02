#pragma once

#include <SDL.h>

#include <cstdint>

#include "ra/proto/messages.hpp"
#include "ra/viewer/sdl_guards.hpp"

namespace ra::viewer {
    void ensureRemoteTextures(SDL_Renderer *renderer,
                              std::int32_t nextW,
                              std::int32_t nextH,
                              UniqueTexture &canvas,
                              UniqueTexture &scratch,
                              std::int32_t &remoteWidth,
                              std::int32_t &remoteHeight);

    void applyFrameMove(const ra::proto::FrameMoveMessage &msg,
                        SDL_Renderer *renderer,
                        UniqueTexture &canvas,
                        UniqueTexture &scratch,
                        std::int32_t &remoteWidth,
                        std::int32_t &remoteHeight);

    void applyFrameUpdate(const ra::proto::FrameUpdateMessage &msg,
                          SDL_Renderer *renderer,
                          UniqueTexture &canvas,
                          UniqueTexture &scratch,
                          std::int32_t &remoteWidth,
                          std::int32_t &remoteHeight);
} // namespace ra::viewer
