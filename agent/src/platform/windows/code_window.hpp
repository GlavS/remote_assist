#pragma once

#include <windows.h>

#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace ra::agent::win {
    class AccessCodeWindow final {
    public:
        AccessCodeWindow() = default;

        ~AccessCodeWindow() {
            close();
        }

        AccessCodeWindow(const AccessCodeWindow &) = delete;
        AccessCodeWindow &operator=(const AccessCodeWindow &) = delete;

        void show(std::string code) {
            close();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                closing_ = false;
                hwnd_ = nullptr;
            }
            uiThread_ = std::thread([this, text = std::move(code)]() {
                runUiLoop(text);
            });
        }

        void close() {
            HWND target = nullptr;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                closing_ = true;
                target = hwnd_;
            }
            if (target != nullptr) {
                (void) PostMessageW(target, WM_CLOSE, 0U, 0L);
            }
            if (uiThread_.joinable()) {
                uiThread_.join();
            }
        }

    private:
        struct WindowState {
            std::wstring codeWide{};
            HFONT font{nullptr};
        };

        static LRESULT CALLBACK windowProc(
            HWND hwnd,
            UINT msg,
            WPARAM wParam,
            LPARAM lParam) {
            auto *state = reinterpret_cast<WindowState *>(
                GetWindowLongPtrW(hwnd, GWLP_USERDATA));

            switch (msg) {
                case WM_NCCREATE: {
                    const auto *cs = reinterpret_cast<const CREATESTRUCTW *>(lParam);
                    SetWindowLongPtrW(
                        hwnd,
                        GWLP_USERDATA,
                        reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
                    return TRUE;
                }
                case WM_PAINT: {
                    PAINTSTRUCT ps{};
                    HDC hdc = BeginPaint(hwnd, &ps);
                    RECT rc{};
                    GetClientRect(hwnd, &rc);
                    FillRect(hdc, &rc, reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1));

                    if (state != nullptr) {
                        HGDIOBJ oldFont = nullptr;
                        if (state->font != nullptr) {
                            oldFont = SelectObject(hdc, state->font);
                        }
                        SetBkMode(hdc, TRANSPARENT);
                        SetTextColor(hdc, RGB(20, 24, 32));
                        DrawTextW(
                            hdc,
                            state->codeWide.c_str(),
                            static_cast<int>(state->codeWide.size()),
                            &rc,
                            DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                        if (oldFont != nullptr) {
                            SelectObject(hdc, oldFont);
                        }
                    }

                    EndPaint(hwnd, &ps);
                    return 0;
                }
                case WM_CLOSE:
                    DestroyWindow(hwnd);
                    return 0;
                case WM_DESTROY:
                    PostQuitMessage(0);
                    return 0;
                default:
                    return DefWindowProcW(hwnd, msg, wParam, lParam);
            }
        }

        void runUiLoop(const std::string &codeUtf8) {
            const HINSTANCE hInstance = GetModuleHandleW(nullptr);
            constexpr wchar_t kClassName[] = L"RemoteAssistAccessCodeWindow";

            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &AccessCodeWindow::windowProc;
            wc.hInstance = hInstance;
            wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
            wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
            wc.lpszClassName = kClassName;
            (void) RegisterClassExW(&wc);

            WindowState state{};
            state.codeWide.assign(codeUtf8.begin(), codeUtf8.end());

            HDC screenDc = GetDC(nullptr);
            const int dpiY = screenDc != nullptr ? GetDeviceCaps(screenDc, LOGPIXELSY) : 96;
            if (screenDc != nullptr) {
                ReleaseDC(nullptr, screenDc);
            }
            const int fontHeight = -MulDiv(40, dpiY, 72);
            state.font = CreateFontW(
                fontHeight,
                0,
                0,
                0,
                FW_BOLD,
                FALSE,
                FALSE,
                FALSE,
                DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY,
                FIXED_PITCH | FF_MODERN,
                L"Consolas");

            const int winW = MulDiv(420, dpiY, 96);
            const int winH = MulDiv(140, dpiY, 96);
            constexpr DWORD kStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

            HWND hwnd = CreateWindowExW(
                WS_EX_TOPMOST,
                kClassName,
                L"Remote Assist",
                kStyle,
                CW_USEDEFAULT,
                CW_USEDEFAULT,
                winW,
                winH,
                nullptr,
                nullptr,
                hInstance,
                &state);

            if (hwnd != nullptr) {
                bool shouldCloseNow = false;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    hwnd_ = hwnd;
                    shouldCloseNow = closing_;
                }
                if (shouldCloseNow) {
                    DestroyWindow(hwnd);
                } else {
                    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                    UpdateWindow(hwnd);
                }

                MSG msg{};
                while (GetMessageW(&msg, nullptr, 0U, 0U) > 0) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }

            {
                std::lock_guard<std::mutex> lock(mutex_);
                hwnd_ = nullptr;
            }
            if (state.font != nullptr) {
                DeleteObject(state.font);
            }
        }

        std::mutex mutex_{};
        HWND hwnd_{nullptr};
        bool closing_{false};
        std::thread uiThread_{};
    };
} // namespace ra::agent::win
