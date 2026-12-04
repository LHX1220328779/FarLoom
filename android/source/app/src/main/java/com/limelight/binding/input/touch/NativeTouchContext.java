package com.limelight.binding.input.touch;

import android.view.View;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;
import com.limelight.nvstream.jni.MoonBridge;

/** A direct finger contact; the host's touchscreen support determines scrolling and dragging. */
public final class NativeTouchContext implements TouchContext {
    private final NvConnection conn;
    private final int pointerId;
    private final View targetView;
    private final AbsoluteTouchContext mouse;
    private byte primaryButton = MouseButtonPacket.BUTTON_LEFT;
    private boolean nativeUnavailable, nativeActive, mouseActive, cancelled;

    public NativeTouchContext(NvConnection conn, int actionIndex, View view) {
        this.conn = conn;
        this.pointerId = actionIndex;
        this.targetView = view;
        this.mouse = new AbsoluteTouchContext(conn, actionIndex, view);
    }

    @Override public int getActionIndex() { return pointerId; }

    @Override public void setPrimaryButton(byte button) {
        if (primaryButton == button) return;
        cancelTouch();
        primaryButton = button;
        mouse.setPrimaryButton(button);
    }

    @Override public void setPointerCount(int pointerCount) {
        if (pointerCount > 1) cancelTouch();
        mouse.setPointerCount(pointerCount);
    }

    @Override public boolean touchDownEvent(int x, int y, long time, boolean isNewFinger) {
        if (!isNewFinger) return mouseActive ? mouse.touchDownEvent(x, y, time, false) : true;
        cancelTouch();
        cancelled = false;
        if (primaryButton == MouseButtonPacket.BUTTON_LEFT && !nativeUnavailable) {
            // Only an explicit missing host capability selects mouse compatibility.
            // A transient send failure must not duplicate a touch as a mouse click.
            if (sendNative(MoonBridge.LI_TOUCH_EVENT_DOWN, x, y) != MoonBridge.LI_ERR_UNSUPPORTED) {
                nativeActive = true;
                return true;
            }
            nativeUnavailable = true;
        }
        mouseActive = true;
        return mouse.touchDownEvent(x, y, time, true);
    }

    @Override public boolean touchMoveEvent(int x, int y, long time) {
        if (cancelled) return true;
        if (nativeActive) {
            sendNative(MoonBridge.LI_TOUCH_EVENT_MOVE, x, y);
            return true;
        }
        return mouseActive ? mouse.touchMoveEvent(x, y, time) : true;
    }

    @Override public void touchUpEvent(int x, int y, long time) {
        if (cancelled) return;
        if (nativeActive) {
            sendNative(MoonBridge.LI_TOUCH_EVENT_UP, x, y);
            nativeActive = false;
        } else if (mouseActive) {
            mouse.touchUpEvent(x, y, time);
            mouseActive = false;
        }
    }

    @Override public void cancelTouch() {
        if (nativeActive) sendNative(MoonBridge.LI_TOUCH_EVENT_CANCEL, 0, 0);
        nativeActive = mouseActive = false;
        cancelled = true;
        mouse.cancelTouch();
    }

    @Override public boolean isCancelled() {
        return cancelled || (mouseActive && mouse.isCancelled());
    }

    private int sendNative(byte type, int x, int y) {
        float normalizedX = Math.max(0f, Math.min(1f, x / (float) Math.max(1, targetView.getWidth())));
        float normalizedY = Math.max(0f, Math.min(1f, y / (float) Math.max(1, targetView.getHeight())));
        float pressure = type == MoonBridge.LI_TOUCH_EVENT_DOWN || type == MoonBridge.LI_TOUCH_EVENT_MOVE ? 1f : 0f;
        return conn.sendTouchEvent(type, pointerId, normalizedX, normalizedY, pressure,
                0f, 0f, MoonBridge.LI_ROT_UNKNOWN);
    }
}
