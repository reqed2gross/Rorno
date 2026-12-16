#include "platform/D2DRenderer.hpp"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>

namespace rorno::v2_4pc::platform {

namespace {
ID2D1Factory* g_d2d_factory = nullptr;
ID2D1HwndRenderTarget* g_render_target = nullptr;
HWND g_hwnd = nullptr;
} // namespace

void D2DRenderer::initialize(HWND hwnd) {
    g_hwnd = hwnd;
    if (!g_d2d_factory) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d_factory);
    }
    if (g_render_target) {
        g_render_target->Release();
        g_render_target = nullptr;
    }
    if (g_d2d_factory && g_hwnd) {
        RECT rc{};
        GetClientRect(g_hwnd, &rc);
        const D2D1_SIZE_U size = D2D1::SizeU(
            static_cast<UINT32>(rc.right - rc.left > 0 ? rc.right - rc.left : 1),
            static_cast<UINT32>(rc.bottom - rc.top > 0 ? rc.bottom - rc.top : 1)
        );
        g_d2d_factory->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(g_hwnd, size),
            &g_render_target
        );
    }
}

void D2DRenderer::render() {
    if (!g_render_target) {
        return;
    }
    g_render_target->BeginDraw();
    g_render_target->Clear(D2D1::ColorF(0.07f, 0.07f, 0.09f));
    g_render_target->EndDraw();
}

void D2DRenderer::shutdown() {
    if (g_render_target) {
        g_render_target->Release();
        g_render_target = nullptr;
    }
    if (g_d2d_factory) {
        g_d2d_factory->Release();
        g_d2d_factory = nullptr;
    }
}

} // namespace rorno::v2_4pc::platform