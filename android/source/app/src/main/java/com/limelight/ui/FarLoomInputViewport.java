package com.limelight.ui;

/** Temporary local view of an input target; never changes the remote stream dimensions. */
public final class FarLoomInputViewport {
    private boolean active, hasTarget, tapPending;
    private float savedScale, savedX, savedY, targetX, targetY;
    private float tapX, tapY, tapScreenX, tapScreenY, tapSlop;
    private long tapTime;

    public boolean active() { return active; }

    public void beginTap(float sourceX, float sourceY, float screenX, float screenY,
                         int width, int height, float slop, long time) {
        tapPending = width > 0 && height > 0 && sourceX >= 0 && sourceY >= 0
                && sourceX < width && sourceY < height;
        if (!tapPending) return;
        tapX = sourceX / width; tapY = sourceY / height;
        tapScreenX = screenX; tapScreenY = screenY; tapSlop = Math.max(1, slop);
        tapTime = time;
    }

    public void moveTap(float screenX, float screenY) {
        if (tapPending && Math.hypot(screenX - tapScreenX, screenY - tapScreenY) > tapSlop)
            tapPending = false;
    }

    public void finishTap(long time, long timeout, boolean accepted) {
        if (tapPending && accepted && time >= tapTime && time - tapTime < timeout) {
            targetX = tapX; targetY = tapY; hasTarget = true;
        }
        tapPending = false;
    }

    public void cancelTap() { tapPending = false; }

    public void recordTap(float x, float y, int width, int height) {
        if (width <= 0 || height <= 0 || x < 0 || y < 0 || x >= width || y >= height) return;
        targetX = x / width; targetY = y / height; hasTarget = true;
    }

    public void forgetTarget() { hasTarget = false; tapPending = false; }

    public void open(FarLoomGestures.Viewport view, int width, int height,
                     float left, float top, float right, float bottom) {
        if (active) return;
        active = true;
        savedScale = view.scale; savedX = view.tx; savedY = view.ty;
        if (!hasTarget) {
            // Relative pointer mode supplies no remote caret position. Keep the
            // current visible center as an explicit geometric fallback.
            targetX = width > 0 ? view.localX((left + right) * .5f, width) / width : .5f;
            targetY = height > 0 ? view.localY((top + bottom) * .5f, height) / height : .5f;
        }
    }

    public boolean focus(FarLoomGestures.Viewport view, int width, int height,
                         float left, float top, float right, float bottom) {
        if (!active || width <= 0 || height <= 0 || right <= left || bottom <= top) return false;
        float scale = clamp(Math.max(view.scale, Math.max(savedScale, 1.5f)), 1, 4);
        float x = fit(left + (right - left) * .5f - targetX * width * scale,
                width * scale, left, right);
        float y = fit(top + (bottom - top) * .42f - targetY * height * scale,
                height * scale, top, bottom);
        boolean changed = view.scale != scale || view.tx != x || view.ty != y;
        view.scale = scale; view.tx = x; view.ty = y;
        return changed;
    }

    public void pan(FarLoomGestures.Viewport view, float dx, float dy, int width, int height,
                    float left, float top, float right, float bottom) {
        view.tx = fit(view.tx + dx, width * view.scale, left, right);
        view.ty = fit(view.ty + dy, height * view.scale, top, bottom);
    }

    public void pinch(FarLoomGestures.Viewport view, float factor, float oldX, float oldY,
                      float x, float y, int width, int height,
                      float left, float top, float right, float bottom) {
        if (width <= 0 || height <= 0 || !(factor > 0) || Float.isInfinite(factor)) return;
        float sourceX = (oldX - view.tx) / view.scale, sourceY = (oldY - view.ty) / view.scale;
        view.scale = clamp(view.scale * factor, Math.max(1, savedScale), 4);
        view.tx = fit(x - sourceX * view.scale, width * view.scale, left, right);
        view.ty = fit(y - sourceY * view.scale, height * view.scale, top, bottom);
    }

    public boolean close(FarLoomGestures.Viewport view) {
        if (!active) return false;
        active = false; tapPending = false;
        view.scale = savedScale; view.tx = savedX; view.ty = savedY;
        return true;
    }

    private static float fit(float value, float extent, float start, float end) {
        return extent <= end - start ? (start + end - extent) * .5f
                : clamp(value, end - extent, start);
    }

    private static float clamp(float value, float min, float max) {
        return Math.max(min, Math.min(max, value));
    }
}
