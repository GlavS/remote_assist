#include <cassert>

#include "ra/viewer/viewport.hpp"

int main() {
    // 16:9 remote inside wider 1280x360 window -> horizontal pillarbox
    const auto wide = ra::viewer::computeLetterboxRect(1280, 360, 640, 360);
    assert(wide.x == 320);
    assert(wide.y == 0);
    assert(wide.width == 640);
    assert(wide.height == 360);

    // Click inside black bar is ignored
    assert(!ra::viewer::mapWindowToRemote(100, 180, wide, 640, 360).has_value());
    assert(!ra::viewer::mapWindowToRemote(960, 180, wide, 640, 360).has_value());

    // First and last active pixels map cleanly to [0..639] x [0..359]
    const auto topLeft = ra::viewer::mapWindowToRemote(320, 0, wide, 640, 360);
    assert(topLeft.has_value() && topLeft->x == 0 && topLeft->y == 0);

    const auto bottomRight = ra::viewer::mapWindowToRemote(959, 359, wide, 640, 360);
    assert(bottomRight.has_value() && bottomRight->x == 639 && bottomRight->y == 359);

    // 16:9 remote inside taller 640x720 window -> vertical letterbox
    const auto tall = ra::viewer::computeLetterboxRect(640, 720, 640, 360);
    assert(tall.x == 0);
    assert(tall.y == 180);
    assert(tall.width == 640);
    assert(tall.height == 360);
    assert(!ra::viewer::mapWindowToRemote(320, 10, tall, 640, 360).has_value());

    const auto center = ra::viewer::mapWindowToRemote(320, 360, tall, 640, 360);
    assert(center.has_value() && center->x == 320 && center->y == 180);

    return 0;
}
