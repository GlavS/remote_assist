#include "mock_platform.hpp"
#include "ra/core/input_injector.hpp"
#include "ra/core/screen_capturer.hpp"

#include <chrono>
#include <iostream>
#include <memory>
#include <utility>

namespace {
    class AgentSession {
    public:
        AgentSession(std::unique_ptr<ra::core::IScreenCapturer> capturer,
                     ra::core::IInputInjector &injector)
            : capturer_(std::move(capturer)), injector_(injector) {
        }

        void runOnce() {
            const auto frame = capturer_->captureNext(std::chrono::milliseconds{16});
            if (frame.has_value()) {
                std::cout << "[ra_agent] captured " << frame->dirtyRect.width << "x"
                        << frame->dirtyRect.height << " (" << frame->pixelsBgra.size()
                        << " bytes)\n";
            }

            injector_.inject(ra::core::MouseMove{.x = 120, .y = 340});
            injector_.inject(ra::core::KeyEvent{.keyCode = 65, .pressed = true});
        }

    private:
        std::unique_ptr<ra::core::IScreenCapturer> capturer_;
        ra::core::IInputInjector &injector_;
    };
} // namespace

int main() {
    std::unique_ptr<ra::core::IScreenCapturer> capturer =
            std::make_unique<ra::agent::MockScreenCapturer>();
    ra::agent::MockInputInjector injector{};

    AgentSession session(std::move(capturer), injector);
    session.runOnce();
    return 0;
}
