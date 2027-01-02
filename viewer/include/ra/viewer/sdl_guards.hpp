#pragma once

#include <SDL.h>

#include <memory>

namespace ra::viewer {
    struct SdlWindowDeleter {
        void operator()(SDL_Window *ptr) const noexcept {
            if (ptr != nullptr) {
                SDL_DestroyWindow(ptr);
            }
        }
    };

    struct SdlRendererDeleter {
        void operator()(SDL_Renderer *ptr) const noexcept {
            if (ptr != nullptr) {
                SDL_DestroyRenderer(ptr);
            }
        }
    };

    struct SdlTextureDeleter {
        void operator()(SDL_Texture *ptr) const noexcept {
            if (ptr != nullptr) {
                SDL_DestroyTexture(ptr);
            }
        }
    };

    struct SdlSessionGuard {
        bool initialized{false};

        explicit SdlSessionGuard(Uint32 flags) noexcept
            : initialized(SDL_Init(flags) == 0) {
        }

        ~SdlSessionGuard() {
            if (initialized) {
                SDL_Quit();
            }
        }

        SdlSessionGuard(const SdlSessionGuard &) = delete;
        SdlSessionGuard &operator=(const SdlSessionGuard &) = delete;
    };

    using UniqueWindow = std::unique_ptr<SDL_Window, SdlWindowDeleter>;
    using UniqueRenderer = std::unique_ptr<SDL_Renderer, SdlRendererDeleter>;
    using UniqueTexture = std::unique_ptr<SDL_Texture, SdlTextureDeleter>;
} // namespace ra::viewer
