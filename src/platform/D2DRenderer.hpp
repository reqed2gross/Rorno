#pragma once
#include <windows.h>

namespace rorno::v2_4pc::platform {

class D2DRenderer {
public:
    static void initialize(HWND hwnd);
    static void render();
    static void shutdown();
};

} // namespace rorno::v2_4pc::platform