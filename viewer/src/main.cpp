#include <SDL.h>

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "ra/core/input_injector.hpp"
#include "ra/proto/messages.hpp"
#include "ra/viewer/frame_renderer.hpp"
#include "ra/viewer/network_client.hpp"
#include "ra/viewer/sdl_guards.hpp"
#include "ra/viewer/viewport.hpp"

namespace {
    struct CliOptions {
        std::string host{"127.0.0.1"};
        std::string port{"7443"};
        std::string token{};
        std::string tlsCaFile{};
        bool insecurePlain{false};
    };

    [[nodiscard]] bool parseArgs(int argc, char *argv[], CliOptions &out) {
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg{argv[i]};
            if (arg == "--host" && i + 1 < argc) {
                out.host = argv[++i];
            } else if (arg == "--port" && i + 1 < argc) {
                out.port = argv[++i];
            } else if (arg == "--token" && i + 1 < argc) {
                out.token = argv[++i];
            } else if (arg == "--tls-ca" && i + 1 < argc) {
                out.tlsCaFile = argv[++i];
            } else if (arg == "--insecure-plain") {
                out.insecurePlain = true;
            } else {
                return false;
            }
        }
        return !out.token.empty();
    }

    [[nodiscard]] std::optional<ra::core::MouseButtonId> mapSdlButton(
        Uint8 sdlButton) noexcept {
        switch (sdlButton) {
            case SDL_BUTTON_LEFT:
                return ra::core::MouseButtonId::Left;
            case SDL_BUTTON_RIGHT:
                return ra::core::MouseButtonId::Right;
            case SDL_BUTTON_MIDDLE:
                return ra::core::MouseButtonId::Middle;
            default:
                return std::nullopt;
        }
    }

    void updateWindowTitle(SDL_Window *window, ra::viewer::ScaleMode mode) {
        const char *title = (mode == ra::viewer::ScaleMode::Fit)
                                ? "Remote Assist Viewer [Fit]"
                                : "Remote Assist Viewer [1:1]";
        SDL_SetWindowTitle(window, title);
    }

    void handleSdlEvent(const SDL_Event &event,
                        const ra::viewer::ViewportMapping &mapping,
                        std::int32_t winW,
                        std::int32_t winH,
                        std::int32_t remoteWidth,
                        std::int32_t remoteHeight,
                        SDL_Window *window,
                        ra::viewer::ScaleMode &scaleMode,
                        ra::viewer::PanOffset &pan,
                        ra::viewer::ViewerNetworkClient &network,
                        bool &running) {
        if (event.type == SDL_QUIT) {
            running = false;
            return;
        }

        if (event.type == SDL_MOUSEMOTION) {
            const auto pt = ra::viewer::mapWindowToRemote(
                event.motion.x, event.motion.y, mapping, remoteWidth, remoteHeight);
            if (pt.has_value()) {
                network.sendInput(ra::core::MouseMove{pt->x, pt->y});
            }
            return;
        }

        if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) {
            const auto buttonId = mapSdlButton(event.button.button);
            const auto pt = ra::viewer::mapWindowToRemote(
                event.button.x, event.button.y, mapping, remoteWidth, remoteHeight);
            if (buttonId.has_value() && pt.has_value()) {
                network.sendInput(ra::core::MouseMove{pt->x, pt->y});
                network.sendInput(ra::core::MouseButton{
                    *buttonId, event.type == SDL_MOUSEBUTTONDOWN
                });
            }
            return;
        }

        if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
            const Uint16 mod = event.key.keysym.mod;
            const bool ctrlAlt = (mod & KMOD_CTRL) != 0 && (mod & KMOD_ALT) != 0;
            const SDL_Keycode sym = event.key.keysym.sym;

            if (ctrlAlt && sym == SDLK_1) {
                if (event.type == SDL_KEYDOWN && event.key.repeat == 0) {
                    scaleMode = (scaleMode == ra::viewer::ScaleMode::Fit)
                                    ? ra::viewer::ScaleMode::PixelToPixel
                                    : ra::viewer::ScaleMode::Fit;
                    pan = ra::viewer::clampPan(
                        pan.x, pan.y, winW, winH, remoteWidth, remoteHeight);
                    updateWindowTitle(window, scaleMode);
                }
                return;
            }

            const bool altShift = (mod & KMOD_ALT) != 0 && (mod & KMOD_SHIFT) != 0;

            if (altShift && scaleMode == ra::viewer::ScaleMode::PixelToPixel &&
                (sym == SDLK_LEFT || sym == SDLK_RIGHT ||
                 sym == SDLK_UP || sym == SDLK_DOWN)) {
                if (event.type == SDL_KEYDOWN) {
                    constexpr std::int32_t kKeyPanStep = 64;
                    std::int32_t nextX = pan.x;
                    std::int32_t nextY = pan.y;
                    if (sym == SDLK_LEFT) {
                        nextX -= kKeyPanStep;
                    } else if (sym == SDLK_RIGHT) {
                        nextX += kKeyPanStep;
                    } else if (sym == SDLK_UP) {
                        nextY -= kKeyPanStep;
                    } else if (sym == SDLK_DOWN) {
                        nextY += kKeyPanStep;
                    }
                    pan = ra::viewer::clampPan(
                        nextX, nextY, winW, winH, remoteWidth, remoteHeight);
                }
                return;
            }

            if (event.key.repeat == 0) {
                network.sendInput(ra::core::KeyEvent{
                    static_cast<std::uint32_t>(sym),
                    event.type == SDL_KEYDOWN
                });
            }
        }
    }
} // namespace

int main(int argc, char *argv[]) {
    CliOptions options{};
    if (!parseArgs(argc, argv, options)) {
        std::cerr << "Usage: ra_viewer --token XXX-XXX-XXX [--host 127.0.0.1] "
                << "[--port 7443] [--tls-ca ca.pem] [--insecure-plain]\n";
        return 1;
    }

    ra::viewer::SdlSessionGuard sdl{SDL_INIT_VIDEO};
    if (!sdl.initialized) {
        std::cerr << "[viewer] SDL_Init failed: " << SDL_GetError() << '\n';
        return 1;
    }

    ra::viewer::UniqueWindow window{
        SDL_CreateWindow("Remote Assist Viewer [Fit]",
                         SDL_WINDOWPOS_CENTERED,
                         SDL_WINDOWPOS_CENTERED,
                         960,
                         540,
                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN)
    };
    if (window == nullptr) {
        std::cerr << "[viewer] SDL_CreateWindow failed: " << SDL_GetError() << '\n';
        return 1;
    }

    ra::viewer::UniqueRenderer renderer{
        SDL_CreateRenderer(
            window.get(), -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC)
    };
    if (renderer == nullptr) {
        renderer.reset(
            SDL_CreateRenderer(window.get(), -1, SDL_RENDERER_SOFTWARE));
    }
    if (renderer == nullptr) {
        std::cerr << "[viewer] SDL_CreateRenderer failed: " << SDL_GetError()
                << '\n';
        return 1;
    }

    ra::viewer::SharedFrameQueue frameQueue{};
    ra::viewer::ViewerNetworkClient network{
        options.host,
        options.port,
        options.token,
        options.tlsCaFile,
        options.insecurePlain,
        frameQueue
    };
    network.start();

    ra::viewer::UniqueTexture texture{};
    ra::viewer::UniqueTexture scratchTexture{};
    std::int32_t remoteWidth = 0;
    std::int32_t remoteHeight = 0;
    auto scaleMode = ra::viewer::ScaleMode::Fit;
    ra::viewer::PanOffset pan{};

    bool running = true;
    while (running && !network.isDisconnected()) {
        int winW = 0;
        int winH = 0;
        SDL_GetWindowSize(window.get(), &winW, &winH);
        pan = ra::viewer::clampPan(pan.x, pan.y, winW, winH, remoteWidth, remoteHeight);
        const auto mapping = ra::viewer::computeViewportMapping(
            scaleMode, winW, winH, remoteWidth, remoteHeight, pan);

        SDL_Event event{};
        while (SDL_PollEvent(&event) != 0) {
            handleSdlEvent(
                event,
                mapping,
                winW,
                winH,
                remoteWidth,
                remoteHeight,
                window.get(),
                scaleMode,
                pan,
                network,
                running);
        }

        if (scaleMode == ra::viewer::ScaleMode::PixelToPixel &&
            (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MOUSE_FOCUS) != 0U) {
            int mouseX = 0;
            int mouseY = 0;
            SDL_GetMouseState(&mouseX, &mouseY);
            const std::int32_t dx =
                    ra::viewer::computeEdgePanAxisDelta(mouseX, winW, 28, 18);
            const std::int32_t dy =
                    ra::viewer::computeEdgePanAxisDelta(mouseY, winH, 28, 18);
            if (dx != 0 || dy != 0) {
                pan = ra::viewer::clampPan(
                    pan.x + dx, pan.y + dy, winW, winH, remoteWidth, remoteHeight);
            }
        }

        const auto pending = frameQueue.drain();
        for (const auto &item: pending) {
            if (const auto *move = std::get_if<ra::proto::FrameMoveMessage>(&item)) {
                ra::viewer::applyFrameMove(
                    *move,
                    renderer.get(),
                    texture,
                    scratchTexture,
                    remoteWidth,
                    remoteHeight);
            } else if (const auto *upd =
                    std::get_if<ra::proto::FrameUpdateMessage>(&item)) {
                ra::viewer::applyFrameUpdate(
                    *upd,
                    renderer.get(),
                    texture,
                    scratchTexture,
                    remoteWidth,
                    remoteHeight);
            }
        }
        SDL_SetRenderDrawColor(renderer.get(), 16, 16, 20, 255);
        SDL_RenderClear(renderer.get());
        if (texture != nullptr) {
            const auto drawMapping = ra::viewer::computeViewportMapping(
                scaleMode, winW, winH, remoteWidth, remoteHeight, pan);
            const SDL_Rect src{
                drawMapping.src.x,
                drawMapping.src.y,
                drawMapping.src.width,
                drawMapping.src.height
            };
            const SDL_Rect dst{
                drawMapping.dst.x,
                drawMapping.dst.y,
                drawMapping.dst.width,
                drawMapping.dst.height
            };
            SDL_RenderCopy(renderer.get(), texture.get(), &src, &dst);
        }
        SDL_RenderPresent(renderer.get());
        SDL_Delay(8);
    }
    network.shutdown();
    return 0;
}
