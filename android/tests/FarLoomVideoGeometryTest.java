package com.limelight.ui;

import com.limelight.nvstream.FarLoomVideoContract;
import java.util.ArrayList;
import java.util.List;

public final class FarLoomVideoGeometryTest {
    private static int checks;
    private static void check(boolean condition, String expectation) {
        checks++;
        if (!condition) throw new AssertionError(expectation);
    }

    public static void main(String[] args) {
        List<String> buffers = new ArrayList<>();
        FarLoomVideoGeometry.BufferSize holder = (width, height) -> buffers.add(width + "x" + height);
        FarLoomVideoGeometry geometry = new FarLoomVideoGeometry();
        check(geometry.setVideoSize(3840, 2160, holder), "initial native buffer");
        geometry.fit(2400, 1080);
        check(geometry.viewWidth == 1920 && geometry.viewHeight == 1080, "wide phone letterboxes 4K without cropping");
        check(buffers.equals(List.of("3840x2160")), "fitting the view must not downsize the backing buffer");

        FarLoomGestures.Viewport viewport = new FarLoomGestures.Viewport();
        int left = (2400 - geometry.viewWidth) / 2;
        check(left == 240 && left + geometry.viewWidth == 2160, "desktop stays centered between the side bars");
        check(viewport.localX(240 - left, 1920) == 0 && viewport.localX(2160 - left, 1920) == 1920,
                "both horizontal source edges start on screen");
        check(viewport.localY(0, 1080) == 0 && viewport.localY(1080, 1080) == 1080,
                "both vertical source edges start on screen");
        viewport.pinch(2, 960, 540, 960, 540, geometry.viewWidth, geometry.viewHeight);
        float sourceX = viewport.localX(960, geometry.viewWidth) * 3840 / geometry.viewWidth;
        float nextX = viewport.localX(961, geometry.viewWidth) * 3840 / geometry.viewWidth;
        float sourceY = viewport.localY(540, geometry.viewHeight) * 2160 / geometry.viewHeight;
        float nextY = viewport.localY(541, geometry.viewHeight) * 2160 / geometry.viewHeight;
        check(sourceX == 1920 && sourceY == 1080, "manual zoom keeps the remote pixel at the focus");
        check(nextX - sourceX == 1 && nextY - sourceY == 1, "2x reaches 1:1 source-pixel mapping on the 1080p viewport");
        viewport.pinch(1, 960, 540, 1010, 600, geometry.viewWidth, geometry.viewHeight);
        check(viewport.localX(1010, 1920) == 960 && viewport.localY(600, 1080) == 540 && viewport.scale == 2,
                "parallel movement pans at constant zoom");
        viewport.reset();
        geometry.fit(1080, 2400);
        check(geometry.viewWidth == 1080 && geometry.viewHeight == 607 && viewport.scale == 1,
                "portrait contains the full wide source");
        geometry.fit(2272, 1080);
        check(geometry.viewWidth == 1920 && geometry.viewHeight == 1080, "asymmetric safe width contains the desktop");
        check(!geometry.setVideoSize(3840, 2160, holder) && buffers.size() == 1,
                "orientation, layout and duplicate output reports do not allocate a new video buffer");
        check(!geometry.setVideoSize(1920, 0, holder) && buffers.size() == 1, "invalid metadata leaves the established buffer alone");
        check(geometry.setVideoSize(1080, 1920, holder), "a new source aspect ratio updates the native buffer");
        geometry.fit(1080, 2400);
        check(geometry.viewWidth == 1080 && geometry.viewHeight == 1920, "portrait source fits portrait phone in full");
        check(buffers.equals(List.of("3840x2160", "1080x1920")), "only real video-size changes reach the native holder");
        geometry.fit(1, 1);
        check(geometry.viewWidth == 1 && geometry.viewHeight == 1, "tiny transient window has a valid view size");
        check(FarLoomVideoContract.visibleExtent(1088, 0, 1079, 1080) == 1080, "codec storage padding is not desktop content");
        check(FarLoomVideoContract.visibleExtent(2176, 8, 2167, 1080) == 2160, "nonzero inclusive crop extracts the visible height");
        check(FarLoomVideoContract.visibleExtent(1440, -1, -1, 1080) == 1440, "decoder's reported uncropped size takes effect");
        check(FarLoomVideoContract.visibleExtent(1088, -1, 1079, 1080) == 1080, "partial metadata uses negotiated size");
        check(FarLoomVideoContract.visibleExtent(1088, 0, 1088, 1080) == 1080, "out-of-bounds crop uses negotiated size");

        FarLoomGestures.TwoFinger gesture = new FarLoomGestures.TwoFinger();
        gesture.begin(30, 40, 90, 40, 4, 1, 720, 100, true, true, false);
        gesture.move(50, 40, 110, 40, 200);
        check(gesture.kind == FarLoomGestures.Kind.PAN && !gesture.isTap(220), "fresh horizontal gesture can pan a magnified desktop");
        gesture.move(65, 70, 123, 70, 220);
        check(gesture.kind == FarLoomGestures.Kind.PAN, "pan does not turn into a remote scroll");
        gesture.end();
        check(gesture.kind == FarLoomGestures.Kind.IDLE && !gesture.isTap(220), "cancellation ends the transformed gesture");
        gesture.begin(30, 40, 90, 40, 4, 1, 720, 100, true, true, false);
        gesture.move(30, 70, 90, 70, 200);
        check(gesture.kind == FarLoomGestures.Kind.PAN, "fresh vertical gesture pans when already zoomed");
        gesture.begin(30, 40, 90, 40, 4, 1, 720, 100, true, true, false);
        gesture.move(10, 40, 110, 40, 200);
        check(gesture.kind == FarLoomGestures.Kind.PINCH, "scale remains available while already zoomed");
        System.out.println("FarLoom native-buffer, desktop-fit and pan geometry checks passed: " + checks);
    }
}
