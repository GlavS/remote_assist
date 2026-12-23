#include "platform/windows/dxgi_capturer.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace ra::agent::win {
    namespace {
        struct AcquiredFrameGuard {
            IDXGIOutputDuplication *dup{nullptr};

            ~AcquiredFrameGuard() {
                if (dup != nullptr) {
                    (void) dup->ReleaseFrame();
                }
            }
        };

        struct MappedSubresourceGuard {
            ID3D11DeviceContext *ctx{nullptr};
            ID3D11Resource *resource{nullptr};

            ~MappedSubresourceGuard() {
                if (ctx != nullptr && resource != nullptr) {
                    ctx->Unmap(resource, 0U);
                }
            }
        };
    } // namespace

    DxgiScreenCapturer::DxgiScreenCapturer() {
        (void) initializeDeviceAndDuplication();
    }

    ra::core::ScreenSize DxgiScreenCapturer::screenSize() const noexcept {
        return ra::core::ScreenSize{.width = width_, .height = height_};
    }

    void DxgiScreenCapturer::releaseDuplication() noexcept {
        duplication_.reset();
        stagingTexture_.reset();
        forceFullFrame_ = true;
    }

    bool DxgiScreenCapturer::initializeDeviceAndDuplication() {
        releaseDuplication();

        if (!device_ || !context_) {
            ID3D11Device *rawDevice = nullptr;
            ID3D11DeviceContext *rawCtx = nullptr;
            const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
            D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;
            const HRESULT hr = D3D11CreateDevice(
                nullptr,
                D3D_DRIVER_TYPE_HARDWARE,
                nullptr,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                levels,
                1U,
                D3D11_SDK_VERSION,
                &rawDevice,
                &chosen,
                &rawCtx);
            if (FAILED(hr) || rawDevice == nullptr || rawCtx == nullptr) {
                return false;
            }
            device_.reset(rawDevice);
            context_.reset(rawCtx);
        }

        IDXGIDevice *rawDxgiDevice = nullptr;
        if (FAILED(device_->QueryInterface(
            __uuidof(IDXGIDevice),
            reinterpret_cast<void **>(&rawDxgiDevice)))) {
            return false;
        }
        ComPtr<IDXGIDevice> dxgiDevice{rawDxgiDevice};

        IDXGIAdapter *rawAdapter = nullptr;
        if (FAILED(dxgiDevice->GetAdapter(&rawAdapter)) || rawAdapter == nullptr) {
            return false;
        }
        ComPtr<IDXGIAdapter> adapter{rawAdapter};

        IDXGIOutput *rawOutput = nullptr;
        if (FAILED(adapter->EnumOutputs(0U, &rawOutput)) || rawOutput == nullptr) {
            return false;
        }
        ComPtr<IDXGIOutput> output{rawOutput};

        IDXGIOutput1 *rawOutput1 = nullptr;
        if (FAILED(output->QueryInterface(
            __uuidof(IDXGIOutput1),
            reinterpret_cast<void **>(&rawOutput1)))) {
            return false;
        }
        ComPtr<IDXGIOutput1> output1{rawOutput1};

        IDXGIOutputDuplication *rawDup = nullptr;
        if (FAILED(output1->DuplicateOutput(device_.get(), &rawDup)) || rawDup == nullptr) {
            return false;
        }
        duplication_.reset(rawDup);

        DXGI_OUTDUPL_DESC desc{};
        duplication_->GetDesc(&desc);
        width_ = static_cast<std::int32_t>(desc.ModeDesc.Width);
        height_ = static_cast<std::int32_t>(desc.ModeDesc.Height);
        forceFullFrame_ = true;
        return ensureStagingTexture(width_, height_);
    }

    bool DxgiScreenCapturer::ensureStagingTexture(std::int32_t width, std::int32_t height) {
        if (width <= 0 || height <= 0) {
            return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(width);
        desc.Height = static_cast<UINT>(height);
        desc.MipLevels = 1U;
        desc.ArraySize = 1U;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1U;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        ID3D11Texture2D *rawStaging = nullptr;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &rawStaging)) ||
            rawStaging == nullptr) {
            return false;
        }
        stagingTexture_.reset(rawStaging);
        return true;
    }

    std::optional<ra::core::FrameUpdate> DxgiScreenCapturer::captureNext(
        std::chrono::milliseconds timeoutMs) {
        if (!duplication_ && !initializeDeviceAndDuplication()) {
            return std::nullopt;
        }

        const auto clampedMs = std::clamp<std::int64_t>(
            timeoutMs.count(),
            0,
            static_cast<std::int64_t>(std::numeric_limits<UINT>::max()));

        DXGI_OUTDUPL_FRAME_INFO frameInfo{};
        IDXGIResource *rawDesktopResource = nullptr;
        const HRESULT acquireHr = duplication_->AcquireNextFrame(
            static_cast<UINT>(clampedMs),
            &frameInfo,
            &rawDesktopResource);

        if (acquireHr == DXGI_ERROR_WAIT_TIMEOUT) {
            return std::nullopt;
        }
        if (acquireHr == DXGI_ERROR_ACCESS_LOST || FAILED(acquireHr)) {
            releaseDuplication();
            return std::nullopt;
        }

        AcquiredFrameGuard frameGuard{duplication_.get()};
        ComPtr<IDXGIResource> desktopResource{rawDesktopResource};

        ID3D11Texture2D *rawFrameTex = nullptr;
        if (FAILED(desktopResource->QueryInterface(
            __uuidof(ID3D11Texture2D),
            reinterpret_cast<void **>(&rawFrameTex)))) {
            return std::nullopt;
        }
        ComPtr<ID3D11Texture2D> frameTex{rawFrameTex};

        ra::core::DirtyRegionAccumulator dirtyAcc{};
        if (forceFullFrame_) {
            dirtyAcc.addClamped(ra::core::Rect{0, 0, width_, height_}, width_, height_);
            forceFullFrame_ = false;
        } else if (frameInfo.TotalMetadataBufferSize > 0U) {
            metadataScratch_.resize(frameInfo.TotalMetadataBufferSize);
            UINT dirtyBytes = 0U;
            const HRESULT dirtyHr = duplication_->GetFrameDirtyRects(
                frameInfo.TotalMetadataBufferSize,
                reinterpret_cast<RECT *>(metadataScratch_.data()),
                &dirtyBytes);
            if (SUCCEEDED(dirtyHr)) {
                const std::size_t rectCount =
                        static_cast<std::size_t>(dirtyBytes) / sizeof(RECT);
                for (std::size_t i = 0U; i < rectCount; ++i) {
                    RECT rc{};
                    std::memcpy(&rc, metadataScratch_.data() + i * sizeof(RECT), sizeof(RECT));
                    dirtyAcc.addClamped(
                        ra::core::Rect{
                            .x = static_cast<std::int32_t>(rc.left),
                            .y = static_cast<std::int32_t>(rc.top),
                            .width = static_cast<std::int32_t>(rc.right - rc.left),
                            .height = static_cast<std::int32_t>(rc.bottom - rc.top),
                        },
                        width_,
                        height_);
                }
            }
            if (!dirtyAcc.hasPending()) {
                dirtyAcc.addClamped(ra::core::Rect{0, 0, width_, height_}, width_, height_);
            }
        }

        const auto maybeDirty = dirtyAcc.take();
        if (!maybeDirty.has_value()) {
            return std::nullopt;
        }
        const ra::core::Rect dirty = *maybeDirty;

        context_->CopyResource(stagingTexture_.get(), frameTex.get());

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context_->Map(
                stagingTexture_.get(),
                0U,
                D3D11_MAP_READ,
                0U,
                &mapped)) ||
            mapped.pData == nullptr) {
            return std::nullopt;
        }
        MappedSubresourceGuard mapGuard{context_.get(), stagingTexture_.get()};

        const auto dstRowBytes = static_cast<std::size_t>(dirty.width) * 4U;
        const auto rowPitch = static_cast<std::size_t>(mapped.RowPitch);
        const auto *srcBase = static_cast<const std::uint8_t *>(mapped.pData);

        ra::core::FrameUpdate update{};
        update.dirtyRect = dirty;
        update.pixelsBgra.resize(dstRowBytes * static_cast<std::size_t>(dirty.height));

        for (std::int32_t row = 0; row < dirty.height; ++row) {
            const auto srcY = static_cast<std::size_t>(dirty.y + row);
            const auto srcXBytes = static_cast<std::size_t>(dirty.x) * 4U;
            const auto dstOffset = static_cast<std::size_t>(row) * dstRowBytes;
            std::memcpy(
                update.pixelsBgra.data() + dstOffset,
                srcBase + srcY * rowPitch + srcXBytes,
                dstRowBytes);
        }

        return update;
    }
} // namespace ra::agent::win
