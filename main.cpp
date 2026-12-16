
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>

#include "config/AppSettings.hpp"
#include "core/AppController.hpp"
#include "gfx/D2DRenderer.hpp"

namespace {

    using namespace rorno::v2_4pc;

    constexpr wchar_t WINDOW_CLASS[] = L"RornoWindowClass";
    constexpr wchar_t WINDOW_TITLE[] = L"RORNO v2.4 PC";

    LRESULT CALLBACK WndProc(
        HWND hwnd,
        UINT message,
        WPARAM wParam,
        LPARAM lParam
    )
    {
        switch (message) {

        case WM_CREATE:
            platform::D2DRenderer::initialize(hwnd);
            return 0;

        case WM_SIZE:
            platform::D2DRenderer::initialize(hwnd);
            platform::D2DRenderer::render();
            return 0;

        case WM_PAINT:
        {
            PAINTSTRUCT ps{};

            BeginPaint(hwnd, &ps);

            platform::D2DRenderer::render();

            EndPaint(hwnd, &ps);

            return 0;
        }

        case WM_DPICHANGED:
        {
            const RECT* suggestedRect =
                reinterpret_cast<const RECT*>(lParam);

            if (suggestedRect) {
                SetWindowPos(
                    hwnd,
                    nullptr,
                    suggestedRect->left,
                    suggestedRect->top,
                    suggestedRect->right - suggestedRect->left,
                    suggestedRect->bottom - suggestedRect->top,
                    SWP_NOZORDER | SWP_NOACTIVATE
                );
            }

            platform::D2DRenderer::initialize(hwnd);

            InvalidateRect(hwnd, nullptr, FALSE);

            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_DESTROY:
            platform::D2DRenderer::shutdown();
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(
                hwnd,
                message,
                wParam,
                lParam
            );
        }
    }

    bool RegisterMainWindowClass(HINSTANCE instance)
    {
        WNDCLASSW wc{};

        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = WINDOW_CLASS;

        if (RegisterClassW(&wc)) {
            return true;
        }

        return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }

    HWND CreateMainWindow(
        HINSTANCE instance,
        int showCommand
    )
    {
        HWND hwnd = CreateWindowExW(
            0,
            WINDOW_CLASS,
            WINDOW_TITLE,
            WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            1280,
            800,
            nullptr,
            nullptr,
            instance,
            nullptr
        );

        if (!hwnd) {
            return nullptr;
        }

        ShowWindow(hwnd, showCommand);
        UpdateWindow(hwnd);

        return hwnd;
    }

    int RunMessageLoop()
    {
        MSG message{};

        while (true) {

            const BOOL result = GetMessageW(
                &message,
                nullptr,
                0,
                0
            );

            if (result == -1) {
                return 1;
            }

            if (result == 0) {
                break;
            }

            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        return static_cast<int>(message.wParam);
    }

} // namespace

int WINAPI wWinMain(
    HINSTANCE hInstance,
    HINSTANCE,
    PWSTR,
    int nCmdShow
)
{
    if (!RegisterMainWindowClass(hInstance)) {
        MessageBoxW(
            nullptr,
            L"Не удалось зарегистрировать класс главного окна RORNO.",
            WINDOW_TITLE,
            MB_OK | MB_ICONERROR
        );

        return 1;
    }

    HWND hwnd = CreateMainWindow(
        hInstance,
        nCmdShow
    );

    if (!hwnd) {
        MessageBoxW(
            nullptr,
            L"Не удалось создать главное окно RORNO.",
            WINDOW_TITLE,
            MB_OK | MB_ICONERROR
        );

        return 1;
    }

    const auto settings =
        config::AppSettings::load();

    (void)settings;

    core::AppController::load_credentials();

    return RunMessageLoop();
}
