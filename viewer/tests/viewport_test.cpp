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

        // 1:1 mode when remote (1920x1080) is larger than window (960x540): pan clamps to [0..960] x [0..540]
    const auto clamped = ra::viewer::clampPan(2000, -50, 960, 540, 1920, 1080);
    assert(clamped.x == 960 && clamped.y == 0);

    const auto p2p = ra::viewer::computeViewportMapping(
        ra::viewer::ScaleMode::PixelToPixel,
        960,
        540,
        1920,
        1080,
        ra::viewer::PanOffset{300, 200});
    assert(p2p.src.x == 300 && p2p.src.y == 200);
    assert(p2p.src.width == 960 && p2p.src.height == 540);
    assert(p2p.dst.x == 0 && p2p.dst.y == 0);
    assert(p2p.dst.width == 960 && p2p.dst.height == 540);

    const auto mappedTopLeft = ra::viewer::mapWindowToRemote(0, 0, p2p, 1920, 1080);
    assert(mappedTopLeft.has_value() && mappedTopLeft->x == 300 && mappedTopLeft->y == 200);
    const auto mappedBottomRight = ra::viewer::mapWindowToRemote(959, 539, p2p, 1920, 1080);
    assert(mappedBottomRight.has_value() && mappedBottomRight->x == 1259 && mappedBottomRight->y == 739);

    // 1:1 mode when remote (640x360) is smaller than window (960x540): centered without scaling
    const auto smallP2p = ra::viewer::computeViewportMapping(
        ra::viewer::ScaleMode::PixelToPixel,
        960,
        540,
        640,
        360,
        ra::viewer::PanOffset{50, 50});
    assert(smallP2p.src.x == 0 && smallP2p.src.y == 0);
    assert(smallP2p.dst.x == 160 && smallP2p.dst.y == 90);
    assert(smallP2p.dst.width == 640 && smallP2p.dst.height == 360);
    assert(!ra::viewer::mapWindowToRemote(100, 200, smallP2p, 640, 360).has_value());
    const auto smallCenter = ra::viewer::mapWindowToRemote(160, 90, smallP2p, 640, 360);
    assert(smallCenter.has_value() && smallCenter->x == 0 && smallCenter->y == 0);

    // Edge panning inside 28px margin
    assert(ra::viewer::computeEdgePanAxisDelta(0, 960, 28, 18) == -18);
    assert(ra::viewer::computeEdgePanAxisDelta(480, 960, 28, 18) == 0);
    assert(ra::viewer::computeEdgePanAxisDelta(959, 960, 28, 18) == 18);


    return 0;
}
