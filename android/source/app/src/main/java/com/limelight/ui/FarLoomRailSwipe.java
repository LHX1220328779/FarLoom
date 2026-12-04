package com.limelight.ui;

/** Gesture decision only. The native rail owns event cancellation, feedback and animation. */
public final class FarLoomRailSwipe {
    private float startX, startY, delta;
    private boolean active, dragging, rejected;

    public void begin(float x, float y) {
        startX = x; startY = y; delta = 0;
        active = true; dragging = rejected = false;
    }

    public boolean move(float x, float y, float slop) {
        if (!active || rejected) return false;
        float dx = x - startX;
        delta = y - startY;
        if (!dragging) {
            if (Math.abs(dx) > slop && Math.abs(dx) >= Math.abs(delta)) rejected = true;
            else if (Math.abs(delta) > slop && Math.abs(delta) > Math.abs(dx) * 1.2f) dragging = true;
        }
        return dragging;
    }

    public float offset(float maximum) {
        return dragging ? Math.max(-maximum, Math.min(maximum, delta)) : 0;
    }

    public int finish(float threshold) {
        int direction = active && dragging && Math.abs(delta) >= threshold ? (delta < 0 ? 1 : -1) : 0;
        cancel();
        return direction;
    }

    public void cancel() { active = dragging = rejected = false; delta = 0; }
}
