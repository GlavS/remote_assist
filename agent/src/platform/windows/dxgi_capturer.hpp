#pragma once

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include <atomic>

#include "ra/core/dirty_region.hpp"
#include "ra/core/screen_capturer.hpp"

namespace ra::agent::win {
    struct ComReleaser {
        template<typename T>
        void operator()(T *ptr) const noexcept {
            if (ptr != nullptr) {
                ptr->Release();
            }
        }
    };

    template<typename T>
    using ComPtr = std::unique_ptr<T, ComReleaser>;

    class DxgiScreenCapturer final : public ra::core::IScreenCapturer {
    public:
        DxgiScreenCapturer();

        [[nodiscard]] ra::core::ScreenSize screenSize() const noexcept override;

        [[nodiscard]] std::optional<ra::core::FrameUpdate> captureNext(
            std::chrono::milliseconds timeoutMs) override;

        void requestFullFrame() noexcept override;

    private:
        [[nodiscard]] bool initializeDeviceAndDuplication();

        void releaseDuplication() noexcept;

        [[nodiscard]] bool ensureStagingTexture(std::int32_t width, std::int32_t height);

        ComPtr<ID3D11Device> device_{};
        ComPtr<ID3D11DeviceContext> context_{};
        ComPtr<IDXGIOutputDuplication> duplication_{};
        ComPtr<ID3D11Texture2D> stagingTexture_{};

        std::int32_t width_{0};
        std::int32_t height_{0};
        std::atomic<bool> forceFullFrame_{true};

        std::vector<RECT> metadataScratch_{};
        std::vector<DXGI_OUTDUPL_MOVE_RECT> moveScratch_{};
    };
} // namespace ra::agent::win
