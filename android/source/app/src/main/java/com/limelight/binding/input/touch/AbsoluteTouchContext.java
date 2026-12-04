package com.limelight.binding.input.touch;

import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewConfiguration;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;

import com.limelight.ui.FarLoomGestures;

public class AbsoluteTouchContext implements TouchContext {
    private static final int SCROLL_SPEED_FACTOR = 3;

    private final NvConnection conn;
    private final int actionIndex;
    private final View targetView;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final int touchSlop;

    private int downX;
    private int downY;
    private int lastX;
    private int lastY;
    private long downTime;
    private boolean contactActive;
    private boolean cancelled;
    private byte heldButton;
    private byte primaryButton = MouseButtonPacket.BUTTON_LEFT;

    private final Runnable holdToDrag = this::startDrag;
    private final Runnable clickRelease = this::releaseButton;

    public AbsoluteTouchContext(NvConnection conn, int actionIndex, View view) {
        this.conn = conn;
        this.actionIndex = actionIndex;
        this.targetView = view;
        this.touchSlop = ViewConfiguration.get(view.getContext()).getScaledTouchSlop();
    }

    @Override
    public int getActionIndex() {
        return actionIndex;
    }

    @Override
    public void setPrimaryButton(byte button) {
        if (primaryButton != button) {
            cancelTouch();
            primaryButton = button;
        }
    }

    @Override
    public boolean touchDownEvent(int x, int y, long eventTime, boolean isNewFinger) {
        if (!isNewFinger) {
            return true;
        }

        cancelTouch();
        lastX = downX = x;
        lastY = downY = y;
        downTime = eventTime;
        contactActive = true;
        cancelled = false;

        if (actionIndex == 0) {
            handler.postDelayed(holdToDrag, FarLoomGestures.CLICK_TIMEOUT_MS);
        }
        return true;
    }

    @Override
    public boolean touchMoveEvent(int x, int y, long eventTime) {
        if (!contactActive) {
            return true;
        }

        if (actionIndex == 0) {
            if (heldButton != 0) {
                if (x != lastX || y != lastY) {
                    sendPosition(x, y);
                }
            } else {
                int dx = x - downX;
                int dy = y - downY;
                if (Math.max(Math.abs(dx), Math.abs(dy)) > touchSlop / 2) {
                    handler.removeCallbacks(holdToDrag);
                }
                if (Math.hypot(dx, dy) >= touchSlop) {
                    startDrag();
                    // The threshold-crossing sample starts the drag at the original touch point.
                    return true;
                }
            }
        } else if (actionIndex == 1) {
            conn.sendMouseHighResScroll((short) ((y - lastY) * SCROLL_SPEED_FACTOR));
        }

        lastX = x;
        lastY = y;
        return true;
    }

    @Override
    public void touchUpEvent(int x, int y, long eventTime) {
        if (!contactActive) {
            return;
        }

        contactActive = false;
        handler.removeCallbacks(holdToDrag);

        if (actionIndex != 0) {
            return;
        }
        if (heldButton != 0) {
            releaseButton();
            return;
        }

        long duration = eventTime - downTime;
        if (FarLoomGestures.isClickDuration(duration) &&
                FarLoomGestures.withinSlop(x - downX, y - downY, touchSlop)) {
            pressAtAnchor();
            handler.postDelayed(clickRelease, FarLoomGestures.clickHoldMillis());
        }
    }

    private void startDrag() {
        if (contactActive && heldButton == 0) {
            handler.removeCallbacks(holdToDrag);
            pressAtAnchor();
            lastX = downX;
            lastY = downY;
        }
    }

    private void pressAtAnchor() {
        sendPosition(downX, downY);
        conn.sendMouseButtonDown(primaryButton);
        heldButton = primaryButton;
    }

    private void sendPosition(int x, int y) {
        int width = targetView.getWidth();
        int height = targetView.getHeight();
        x = Math.min(Math.max(x, 0), width);
        y = Math.min(Math.max(y, 0), height);
        conn.sendMousePosition((short) x, (short) y, (short) width, (short) height);
    }

    private void releaseButton() {
        if (heldButton != 0) {
            conn.sendMouseButtonUp(heldButton);
            heldButton = 0;
        }
    }

    @Override
    public void cancelTouch() {
        contactActive = false;
        cancelled = true;
        handler.removeCallbacks(holdToDrag);
        handler.removeCallbacks(clickRelease);
        releaseButton();
    }

    @Override
    public boolean isCancelled() {
        return cancelled;
    }

    @Override
    public void setPointerCount(int pointerCount) {
        if (actionIndex == 0 && pointerCount > 1) {
            cancelTouch();
        }
    }
}
