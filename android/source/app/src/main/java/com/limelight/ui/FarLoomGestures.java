package com.limelight.ui;

import android.view.MotionEvent;

import java.util.concurrent.ThreadLocalRandom;

/** All geometry is in physical view pixels. No networking or Android state is kept here. */
public final class FarLoomGestures {
    private FarLoomGestures() {}

    public static final int CLICK_TIMEOUT_MS = 300;

    public enum Kind { IDLE, PENDING, SCROLL, PINCH, PAN }

    public static final class FingerSet {
        private int active;

        public int count() { return Integer.bitCount(active); }
        public boolean contains(int id) { return (active & (1 << id)) != 0; }
        public void reset() { active = 0; }

        public int add(int id, boolean onVideo) {
            if (!onVideo || contains(id)) return -1;
            int action = active == 0 ? MotionEvent.ACTION_DOWN : MotionEvent.ACTION_POINTER_DOWN;
            active |= 1 << id;
            return action;
        }

        public int remove(int id) {
            if (!contains(id)) return -1;
            active &= ~(1 << id);
            return active == 0 ? MotionEvent.ACTION_UP : MotionEvent.ACTION_POINTER_UP;
        }
    }

    public static final class TwoFinger {
        public Kind kind = Kind.IDLE;
        private float startAX, startAY, startBX, startBY, lastX, lastY, startSpan, lastSpan;
        private float slop, oneDp, eightDp, largeMovement;
        private long secondDownTime;
        private boolean tap, localPan, tablet;
        public float oldX, oldY, x, y, factor, scrollX, scrollY;

        public void begin(float ax, float ay, float bx, float by, float slop, float density,
                          int shortScreenSide, long time, boolean canTap, boolean localPan, boolean tablet) {
            startAX = ax; startAY = ay; startBX = bx; startBY = by;
            this.slop = Math.max(1, slop);
            oneDp = Math.max(1, Math.round(density));
            eightDp = Math.max(8, Math.round(8 * density));
            largeMovement = shortScreenSide / 5f;
            secondDownTime = time;
            this.localPan = localPan;
            this.tablet = tablet;
            lastX = (ax + bx) / 2; lastY = (ay + by) / 2;
            startSpan = lastSpan = Math.max(1, (float) Math.hypot(bx - ax, by - ay));
            kind = Kind.PENDING;
            tap = canTap;
        }

        public void move(float ax, float ay, float bx, float by, long time) {
            if (kind == Kind.IDLE) return;
            x = (ax + bx) / 2; y = (ay + by) / 2;
            float span = Math.max(1, (float) Math.hypot(bx - ax, by - ay));
            if (kind == Kind.PENDING) {
                float dax = ax - startAX, day = ay - startAY;
                float dbx = bx - startBX, dby = by - startBY;
                checkTapMovement(ax, ay, bx, by);
                if (tablet) {
                    float spread = Math.abs(span - startSpan);
                    float drift = (float) Math.hypot(x - lastX, y - lastY);
                    if (spread > slop * 2 && spread > drift * 1.25f) kind = Kind.PINCH;
                    else if (drift > slop && drift > spread) kind = Kind.PAN;
                } else if (!tap || !isClickDuration(time - secondDownTime)) {
                    kind = classify(dax, day, dbx, dby, time - secondDownTime);
                }
                if (kind == Kind.PENDING) return;
                tap = false;
            }
            oldX = lastX; oldY = lastY; factor = span / lastSpan;
            float dx = x - lastX, dy = y - lastY;
            boolean horizontal = Math.abs(dx) >= Math.abs(dy);
            scrollX = kind != Kind.SCROLL || horizontal ? dx : 0;
            scrollY = kind != Kind.SCROLL || !horizontal ? dy : 0;
            lastX = x; lastY = y; lastSpan = span;
        }

        private Kind classify(float ax, float ay, float bx, float by, long elapsed) {
            double first = Math.hypot(ax, ay), second = Math.hypot(bx, by);
            if (elapsed < 50 && first < slop && second < slop) return Kind.PENDING;
            if (first >= oneDp && second >= oneDp) {
                double dot = (double) ax * bx + (double) ay * by;
                if (dot < first * second * 0.5) return Kind.PINCH;
                return localPan ? Kind.PAN : Kind.SCROLL;
            }
            double moving = Math.max(first, second);
            // A nearly stationary finger needs a deliberate move before taking over as a pinch.
            if (moving >= eightDp && (elapsed >= 500 || moving >= largeMovement)) return Kind.PINCH;
            return Kind.PENDING;
        }

        public void checkTapMovement(float ax, float ay, float bx, float by) {
            tap &= withinSlop(ax - startAX, ay - startAY, slop) &&
                    withinSlop(bx - startBX, by - startBY, slop);
        }

        public boolean isTap(long time) {
            return kind == Kind.PENDING && tap && isClickDuration(time - secondDownTime);
        }

        public void end() { kind = Kind.IDLE; tap = false; }
    }

    public static int clickHoldMillis() {
        return ThreadLocalRandom.current().nextInt(70, 100);
    }

    public static boolean isClickDuration(long elapsed) {
        return elapsed >= 0 && elapsed < CLICK_TIMEOUT_MS;
    }

    public static boolean withinSlop(float dx, float dy, float slop) {
        return Math.abs(dx) <= slop && Math.abs(dy) <= slop;
    }

    /** Distinguishes a deferred tap from a continuous, locally owned drag. */
    public static final class OneFingerDrag {
        private float startX, startY, lastX, lastY, slop;
        private boolean active, panning, tapAllowed;
        public float dx, dy;

        public void begin(float x, float y, float slop, boolean tapAllowed) {
            startX = lastX = x; startY = lastY = y;
            this.slop = Math.max(1, slop); this.tapAllowed = tapAllowed;
            active = true; panning = false; dx = dy = 0;
        }

        public boolean active() { return active; }

        public boolean move(float x, float y) {
            dx = dy = 0;
            if (!active) return false;
            if (!panning && Math.hypot(x - startX, y - startY) > slop) panning = true;
            if (!panning) return false;
            dx = x - lastX; dy = y - lastY;
            lastX = x; lastY = y;
            return true;
        }

        public boolean finish(long heldMillis, long tapTimeout) {
            boolean tap = active && !panning && tapAllowed && heldMillis >= 0 && heldMillis < tapTimeout;
            cancel();
            return tap;
        }

        public void cancel() { active = panning = tapAllowed = false; dx = dy = 0; }
    }

    public static final class Viewport {
        public float scale = 1, tx, ty;
        private static float clamp(float v, float min, float max) { return Math.max(min, Math.min(v, max)); }
        public void reset() { scale = 1; tx = ty = 0; }
        public void pinch(float factor, float oldX, float oldY, float x, float y, float w, float h) {
            if (w <= 0 || h <= 0 || !(factor > 0) || Float.isInfinite(factor)) return;
            float anchorX = (oldX - tx) / scale, anchorY = (oldY - ty) / scale;
            scale = clamp(scale * factor, 1, 4);
            tx = clamp(x - anchorX * scale, w * (1 - scale), 0);
            ty = clamp(y - anchorY * scale, h * (1 - scale), 0);
        }
        public void pan(float dx, float dy, float width, float height) {
            if (width <= 0 || height <= 0 || scale <= 1) return;
            tx = clamp(tx + dx, width * (1 - scale), 0);
            ty = clamp(ty + dy, height * (1 - scale), 0);
        }
        public float localX(float displayX, float w) { return clamp((displayX - tx) / scale, 0, w); }
        public float localY(float displayY, float h) { return clamp((displayY - ty) / scale, 0, h); }
        public float displayX(float local) { return tx + scale * local; }
        public float displayY(float local) { return ty + scale * local; }
        public boolean contains(float x, float y, int width, int height) {
            return x >= tx && y >= ty && x < displayX(width) && y < displayY(height);
        }
    }
}
