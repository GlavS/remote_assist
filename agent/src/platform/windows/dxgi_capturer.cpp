#include "platform/windows/dxgi_capturer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

namespace ra::agent::win {
    namespace {
        void logDxgi(const char *step, HRESULT hr = S_OK, bool hasHr = false) noexcept {
            char line[256]{};
            if (hasHr) {
                std::snprintf(
                    line,
                    sizeof(line),
                    "[dxgi] %s (hr=0x%08lX)\n",
                    step,
                    static_cast<unsigned long>(hr));
            } else {
                std::snprintf(line, sizeof(line), "[dxgi] %s\n", step);
            }
            std::fputs(line, stderr);
            std::fflush(stderr);

            wchar_t exePath[MAX_PATH]{};
            const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
            if (len > 0U && len < MAX_PATH) {
                std::wstring logPath(exePath, len);
                const std::size_t slash = logPath.find_last_of(L"\\/");
                logPath = (slash == std::wstring::npos)
                              ? L"ra_agent.log"
                              : logPath.substr(0U, slash + 1U) + L"ra_agent.log";
                if (FILE *fp = _wfopen(logPath.c_str(), L"ab")) {
                    std::fputs(line, fp);
                    std::fclose(fp);
                }
            }
        }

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
        if (!initializeDeviceAndDuplication()) {
            logDxgi("Initial DXGI setup deferred; will retry in captureNext");
        }
    }

    ra::core::ScreenSize DxgiScreenCapturer::screenSize() const noexcept {
        return ra::core::ScreenSize{.width = width_, .height = height_};
    }

    void DxgiScreenCapturer::requestFullFrame() noexcept {
        forceFullFrame_.store(true, std::memory_order_release);
    }

    void DxgiScreenCapturer::releaseDuplication() noexcept {
        duplication_.reset();
        stagingTexture_.reset();
        forceFullFrame_.store(true, std::memory_order_release);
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
                logDxgi("D3D11CreateDevice failed", hr, true);
                return false;
            }
            device_.reset(rawDevice);
            context_.reset(rawCtx);
        }

        IDXGIDevice *rawDxgiDevice = nullptr;
        HRESULT hr = device_->QueryInterface(
            __uuidof(IDXGIDevice),
            reinterpret_cast<void **>(&rawDxgiDevice));
        if (FAILED(hr) || rawDxgiDevice == nullptr) {
            logDxgi("QueryInterface(IDXGIDevice) failed", hr, true);
            return false;
        }
        ComPtr<IDXGIDevice> dxgiDevice{rawDxgiDevice};

        IDXGIAdapter *rawAdapter = nullptr;
        hr = dxgiDevice->GetAdapter(&rawAdapter);
        if (FAILED(hr) || rawAdapter == nullptr) {
            logDxgi("GetAdapter failed", hr, true);
            return false;
        }
        ComPtr<IDXGIAdapter> adapter{rawAdapter};

        IDXGIOutput *rawOutput = nullptr;
        hr = adapter->EnumOutputs(0U, &rawOutput);
        if (FAILED(hr) || rawOutput == nullptr) {
            logDxgi("EnumOutputs(0) failed", hr, true);
            return false;
        }
        ComPtr<IDXGIOutput> output{rawOutput};

        IDXGIOutput1 *rawOutput1 = nullptr;
        hr = output->QueryInterface(
            __uuidof(IDXGIOutput1),
            reinterpret_cast<void **>(&rawOutput1));
        if (FAILED(hr) || rawOutput1 == nullptr) {
            logDxgi("QueryInterface(IDXGIOutput1) failed", hr, true);
            return false;
        }
        ComPtr<IDXGIOutput1> output1{rawOutput1};

        IDXGIOutputDuplication *rawDup = nullptr;
        hr = output1->DuplicateOutput(device_.get(), &rawDup);
        if (FAILED(hr) || rawDup == nullptr) {
            logDxgi("DuplicateOutput failed", hr, true);
            return false;
        }
        duplication_.reset(rawDup);

        DXGI_OUTDUPL_DESC desc{};
        duplication_->GetDesc(&desc);
        width_ = static_cast<std::int32_t>(desc.ModeDesc.Width);
        height_ = static_cast<std::int32_t>(desc.ModeDesc.Height);
        forceFullFrame_.store(true, std::memory_order_release);

        if (!ensureStagingTexture(width_, height_)) {
            releaseDuplication();
            return false;
        }
        logDxgi("DXGI duplication initialized", S_OK, true);
        return true;
    }

    bool DxgiScreenCapturer::ensureStagingTexture(std::int32_t width, std::int32_t height) {
        if (!device_ || width <= 0 || height <= 0) {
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
        const HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &rawStaging);
        if (FAILED(hr) || rawStaging == nullptr) {
            logDxgi("CreateTexture2D(staging) failed", hr, true);
            return false;
        }
        stagingTexture_.reset(rawStaging);
        return true;
    }

    std::optional<ra::core::FrameUpdate> DxgiScreenCapturer::captureNext(
        std::chrono::milliseconds timeoutMs) {
        if ((!duplication_ || !context_ || !stagingTexture_) &&
            !initializeDeviceAndDuplication()) {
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
            logDxgi("AcquireNextFrame lost/failed", acquireHr, true);
            releaseDuplication();
            return std::nullopt;
        }
        if (rawDesktopResource == nullptr) {
            logDxgi("AcquireNextFrame returned null resource", acquireHr, true);
            return std::nullopt;
        }

        AcquiredFrameGuard frameGuard{duplication_.get()};
        ComPtr<IDXGIResource> desktopResource{rawDesktopResource};

        bool needFullFrame =
                forceFullFrame_.exchange(false, std::memory_order_acq_rel);

        if (frameInfo.LastPresentTime.QuadPart == 0 && !needFullFrame) {
            return std::nullopt;
        }

        ID3D11Texture2D *rawFrameTex = nullptr;
        const HRESULT qiHr = desktopResource->QueryInterface(
            __uuidof(ID3D11Texture2D),
            reinterpret_cast<void **>(&rawFrameTex));
        if (FAILED(qiHr) || rawFrameTex == nullptr) {
            logDxgi("QueryInterface(ID3D11Texture2D) failed", qiHr, true);
            return std::nullopt;
        }
        ComPtr<ID3D11Texture2D> frameTex{rawFrameTex};

        D3D11_TEXTURE2D_DESC frameDesc{};
        frameTex->GetDesc(&frameDesc);
        if (frameDesc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
            logDxgi(
                "Unsupported desktop texture format",
                static_cast<HRESULT>(frameDesc.Format),
                true);
            return std::nullopt;
        }

        const auto texW = static_cast<std::int32_t>(frameDesc.Width);
        const auto texH = static_cast<std::int32_t>(frameDesc.Height);
        if (texW <= 0 || texH <= 0) {
            return std::nullopt;
        }
        if (texW != width_ || texH != height_ || !stagingTexture_) {
            width_ = texW;
            height_ = texH;
            needFullFrame = true;
            if (!ensureStagingTexture(width_, height_)) {
                releaseDuplication();
                return std::nullopt;
            }
        }
        ra::core::DirtyRegionAccumulator dirtyAcc{};
        std::vector<ra::core::MoveRect> moves{};
        if (needFullFrame) {
            dirtyAcc.addClamped(ra::core::Rect{0, 0, width_, height_}, width_, height_);
        } else if (frameInfo.TotalMetadataBufferSize > 0U) {
            const std::size_t capMoves =
                    (static_cast<std::size_t>(frameInfo.TotalMetadataBufferSize) +
                     sizeof(DXGI_OUTDUPL_MOVE_RECT) - 1U) /
                    sizeof(DXGI_OUTDUPL_MOVE_RECT);
            moveScratch_.resize(std::max<std::size_t>(capMoves, 1U));
            UINT moveBytes = 0U;
            const auto moveBufBytes =
                    static_cast<UINT>(moveScratch_.size() * sizeof(DXGI_OUTDUPL_MOVE_RECT));

            const HRESULT moveHr = duplication_->GetFrameMoveRects(
                moveBufBytes,
                moveScratch_.data(),
                &moveBytes);
            if (moveHr == DXGI_ERROR_MORE_DATA && moveBytes > moveBufBytes) {
                const std::size_t needMoves =
                        (static_cast<std::size_t>(moveBytes) +
                         sizeof(DXGI_OUTDUPL_MOVE_RECT) - 1U) /
                        sizeof(DXGI_OUTDUPL_MOVE_RECT);
                moveScratch_.resize(needMoves);
                const HRESULT retryMoveHr = duplication_->GetFrameMoveRects(
                    static_cast<UINT>(moveScratch_.size() * sizeof(DXGI_OUTDUPL_MOVE_RECT)),
                    moveScratch_.data(),
                    &moveBytes);
                if (FAILED(retryMoveHr)) {
                    logDxgi("GetFrameMoveRects retry failed", retryMoveHr, true);
                    moveBytes = 0U;
                }
            } else if (FAILED(moveHr)) {
                logDxgi("GetFrameMoveRects failed", moveHr, true);
                moveBytes = 0U;
            }

            const std::size_t moveCount =
                    static_cast<std::size_t>(moveBytes) / sizeof(DXGI_OUTDUPL_MOVE_RECT);
            moves.reserve(moveCount);
            for (std::size_t i = 0U; i < moveCount; ++i) {
                const DXGI_OUTDUPL_MOVE_RECT &mr = moveScratch_[i];
                const auto dstW = static_cast<std::int32_t>(
                    mr.DestinationRect.right - mr.DestinationRect.left);
                const auto dstH = static_cast<std::int32_t>(
                    mr.DestinationRect.bottom - mr.DestinationRect.top);
                if (dstW <= 0 || dstH <= 0) {
                    continue;
                }
                moves.push_back(ra::core::MoveRect{
                    .srcX = static_cast<std::int32_t>(mr.SourcePoint.x),
                    .srcY = static_cast<std::int32_t>(mr.SourcePoint.y),
                    .dstRect = ra::core::Rect{
                        .x = static_cast<std::int32_t>(mr.DestinationRect.left),
                        .y = static_cast<std::int32_t>(mr.DestinationRect.top),
                        .width = dstW,
                        .height = dstH,
                    },
                });
            }

            const std::size_t capRects =
                    (static_cast<std::size_t>(frameInfo.TotalMetadataBufferSize) +
                     sizeof(RECT) - 1U) /
                    sizeof(RECT);
            metadataScratch_.resize(std::max<std::size_t>(capRects, 1U));
            UINT dirtyBytes = 0U;
            const auto bufBytes = static_cast<UINT>(metadataScratch_.size() * sizeof(RECT));

            const HRESULT dirtyHr = duplication_->GetFrameDirtyRects(
                bufBytes,
                metadataScratch_.data(),
                &dirtyBytes);
            if (dirtyHr == DXGI_ERROR_MORE_DATA && dirtyBytes > bufBytes) {
                const std::size_t needRects =
                        (static_cast<std::size_t>(dirtyBytes) + sizeof(RECT) - 1U) /
                        sizeof(RECT);
                metadataScratch_.resize(needRects);
                const HRESULT retryHr = duplication_->GetFrameDirtyRects(
                    static_cast<UINT>(metadataScratch_.size() * sizeof(RECT)),
                    metadataScratch_.data(),
                    &dirtyBytes);
                if (FAILED(retryHr)) {
                    logDxgi("GetFrameDirtyRects retry failed", retryHr, true);
                    dirtyBytes = 0U;
                }
            } else if (FAILED(dirtyHr)) {
                logDxgi("GetFrameDirtyRects failed", dirtyHr, true);
                dirtyBytes = 0U;
            }

            const std::size_t rectCount =
                    static_cast<std::size_t>(dirtyBytes) / sizeof(RECT);
            for (std::size_t i = 0U; i < rectCount; ++i) {
                const RECT &rc = metadataScratch_[i];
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
            if (!dirtyAcc.hasPending() && moves.empty()) {
                dirtyAcc.addClamped(ra::core::Rect{0, 0, width_, height_}, width_, height_);
            }
        }

        const auto maybeDirty = dirtyAcc.take();
        if (!maybeDirty.has_value()) {
            if (!moves.empty()) {
                ra::core::FrameUpdate update{};
                update.moveRects = std::move(moves);
                return update;
            }
            return std::nullopt;
        }
        const ra::core::Rect dirty = *maybeDirty;
        if (dirty.x < 0 || dirty.y < 0 || dirty.width <= 0 || dirty.height <= 0 ||
            dirty.x + dirty.width > width_ || dirty.y + dirty.height > height_) {
            return std::nullopt;
        }

        const D3D11_BOX srcBox{
            .left = static_cast<UINT>(dirty.x),
            .top = static_cast<UINT>(dirty.y),
            .front = 0U,
            .right = static_cast<UINT>(dirty.x + dirty.width),
            .bottom = static_cast<UINT>(dirty.y + dirty.height),
            .back = 1U,
        };
        context_->CopySubresourceRegion(
            stagingTexture_.get(),
            0U,
            0U,
            0U,
            0U,
            frameTex.get(),
            0U,
            &srcBox);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT mapHr = context_->Map(
            stagingTexture_.get(),
            0U,
            D3D11_MAP_READ,
            0U,
            &mapped);
        if (FAILED(mapHr) || mapped.pData == nullptr) {
            logDxgi("Context::Map failed", mapHr, true);
            return std::nullopt;
        }
        MappedSubresourceGuard mapGuard{context_.get(), stagingTexture_.get()};

        const auto dstRowBytes = static_cast<std::size_t>(dirty.width) * 4U;
        const auto rowPitch = static_cast<std::size_t>(mapped.RowPitch);
        if (rowPitch < dstRowBytes) {
            logDxgi(
                "Mapped RowPitch smaller than dirty.width * 4",
                static_cast<HRESULT>(mapped.RowPitch),
                true);
            return std::nullopt;
        }

        const auto *srcBase = static_cast<const std::uint8_t *>(mapped.pData);

        ra::core::FrameUpdate update{};
        update.dirtyRect = dirty;
        update.pixelsBgra.resize(dstRowBytes * static_cast<std::size_t>(dirty.height));
        update.moveRects = std::move(moves);

        for (std::int32_t row = 0; row < dirty.height; ++row) {
            const auto dstOffset = static_cast<std::size_t>(row) * dstRowBytes;
            std::memcpy(
                update.pixelsBgra.data() + dstOffset,
                srcBase + static_cast<std::size_t>(row) * rowPitch,
                dstRowBytes);
        }

        return update;
    }
} // namespace ra::agent::win
