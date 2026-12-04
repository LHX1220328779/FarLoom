package com.limelight.binding.input.touch;

import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewConfiguration;

import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.ui.FarLoomGestures;

public class RelativeTouchContext implements TouchContext {
    private float lastTouchX = 0;
    private float lastTouchY = 0;
    private float originalTouchX = 0;
    private float originalTouchY = 0;
    private long originalTouchTime = 0;
    private boolean cancelled;
    private boolean confirmedMove;
    private boolean confirmedDrag;
    private boolean confirmedScroll;
    private boolean buttonDown;
    private boolean moveOnly;
    private byte primaryButton = MouseButtonPacket.BUTTON_LEFT;

    @Override
    public void setPrimaryButton(byte button) {
        if (primaryButton != button) { cancelTouch(); primaryButton = button; }
    }
    private double xFactor, yFactor;
    private float pointerSpeed = 1f;
    private double remainderX, remainderY;
    private int pointerCount;
    private int maxPointerCountInGesture;

    private final NvConnection conn;
    private final int actionIndex;
    private final int referenceWidth;
    private final int referenceHeight;
    private final View targetView;
    private final PreferenceConfiguration prefConfig;
    private final Handler handler;
    private final int touchSlop;
    private Runnable onRightPress;

    private final Runnable dragTimerRunnable = new Runnable() {
        @Override
        public void run() {
            // Check if someone already set move
            if (confirmedMove) {
                return;
            }

            // The drag should only be processed for the primary finger
            if (actionIndex != maxPointerCountInGesture - 1) {
                return;
            }

            // We haven't been cancelled before the timer expired so begin dragging
            confirmedDrag = true;
            lastTouchX = originalTouchX;
            lastTouchY = originalTouchY;
            pressButton();
        }
    };

    private final Runnable finishClick = this::releaseButton;

    private void pressButton() {
        if (buttonDown) return;
        byte button = getMouseButtonIndex();
        conn.sendMouseButtonDown(button);
        buttonDown = true;
        if (button == MouseButtonPacket.BUTTON_RIGHT && onRightPress != null) onRightPress.run();
    }

    private void releaseButton() {
        if (buttonDown) conn.sendMouseButtonUp(getMouseButtonIndex());
        buttonDown = false;
    }

    private static final int SCROLL_SPEED_FACTOR = 5;

    public RelativeTouchContext(NvConnection conn, int actionIndex,
                                int referenceWidth, int referenceHeight,
                                View view, PreferenceConfiguration prefConfig)
    {
        this.conn = conn;
        this.actionIndex = actionIndex;
        this.referenceWidth = referenceWidth;
        this.referenceHeight = referenceHeight;
        this.targetView = view;
        this.prefConfig = prefConfig;
        this.handler = new Handler(Looper.getMainLooper());
        this.touchSlop = ViewConfiguration.get(view.getContext()).getScaledTouchSlop();
    }

    public void setPointerSpeed(float multiplier) {
        if (!Float.isFinite(multiplier) || multiplier < 0.5f || multiplier > 3f) {
            throw new IllegalArgumentException("Pointer speed must be between 0.5 and 3");
        }
        pointerSpeed = multiplier;
        remainderX = remainderY = 0;
    }

    public void setOnRightPress(Runnable listener) {
        onRightPress = listener;
    }

    public void setMoveOnly() {
        moveOnly = true;
    }

    @Override
    public int getActionIndex()
    {
        return actionIndex;
    }

    private boolean isWithinSlop(float touchX, float touchY, int slop)
    {
        return FarLoomGestures.withinSlop(touchX - originalTouchX, touchY - originalTouchY, slop);
    }

    private boolean isTap(long eventTime)
    {
        if (confirmedDrag || confirmedMove || confirmedScroll) {
            return false;
        }

        // If this input wasn't the last finger down, do not report
        // a tap. This ensures we don't report duplicate taps for each
        // finger on a multi-finger tap gesture
        if (actionIndex + 1 != maxPointerCountInGesture) {
            return false;
        }

        long timeDelta = eventTime - originalTouchTime;
        return FarLoomGestures.isClickDuration(timeDelta);
    }

    private byte getMouseButtonIndex()
    {
        if (actionIndex == 1) {
            return MouseButtonPacket.BUTTON_RIGHT;
        }
        else {
            return primaryButton;
        }
    }

    @Override
    public boolean touchDownEvent(int eventX, int eventY, long eventTime, boolean isNewFinger)
    {
        return touchDownEvent((float) eventX, (float) eventY, eventTime, isNewFinger);
    }

    public boolean touchDownEvent(float eventX, float eventY, long eventTime, boolean isNewFinger)
    {
        // Get the view dimensions to scale inputs on this touch
        xFactor = referenceWidth / (double)targetView.getWidth();
        yFactor = referenceHeight / (double)targetView.getHeight();

        originalTouchX = lastTouchX = eventX;
        originalTouchY = lastTouchY = eventY;
        remainderX = remainderY = 0;

        if (isNewFinger) {
            // Finish the preceding tap before assigning this context to a new finger.
            handler.removeCallbacks(finishClick);
            releaseButton();
            maxPointerCountInGesture = pointerCount;
            originalTouchTime = eventTime;
            cancelled = confirmedDrag = confirmedScroll = false;
            confirmedMove = moveOnly;
            cancelDragTimer();
            if (actionIndex == 0 && !moveOnly) {
                handler.postDelayed(dragTimerRunnable, FarLoomGestures.CLICK_TIMEOUT_MS);
            }
        }

        return true;
    }

    @Override
    public void touchUpEvent(int eventX, int eventY, long eventTime)
    {
        touchUpEvent((float) eventX, (float) eventY, eventTime);
    }

    public void touchUpEvent(float eventX, float eventY, long eventTime)
    {
        if (cancelled) {
            return;
        }

        // The final sample can turn a tap into a move before we decide whether to click.
        touchMoveEvent(eventX, eventY, eventTime);

        // Cancel the drag timer
        cancelDragTimer();

        if (confirmedDrag) {
            // Raise the button after a drag
            releaseButton();
        }
        else if (!moveOnly && isTap(eventTime))
        {
            // Lower the mouse button
            pressButton();

            handler.removeCallbacks(finishClick);
            handler.postDelayed(finishClick, FarLoomGestures.clickHoldMillis());
        }
    }

    private void cancelDragTimer() {
        handler.removeCallbacks(dragTimerRunnable);
    }

    private void checkForConfirmedMove(float eventX, float eventY) {
        // If we've already confirmed something, get out now
        if (confirmedMove || confirmedDrag) {
            return;
        }

        // Crossing half the slop cancels a pending drag while a tap remains possible.
        if (!isWithinSlop(eventX, eventY, touchSlop / 2)) {
            cancelDragTimer();
        }
        confirmedMove = !isWithinSlop(eventX, eventY, touchSlop);
    }

    private void checkForConfirmedScroll() {
        // Enter scrolling mode if we've already left the tap zone
        // and we have 2 fingers on screen. Leave scroll mode if
        // we no longer have 2 fingers on screen
        confirmedScroll = (actionIndex == 0 && pointerCount == 2 && confirmedMove);
    }

    @Override
    public boolean touchMoveEvent(int eventX, int eventY, long eventTime)
    {
        return touchMoveEvent((float) eventX, (float) eventY, eventTime);
    }

    public boolean touchMoveEvent(float eventX, float eventY, long eventTime)
    {
        if (cancelled) {
            return true;
        }

        if (eventX != lastTouchX || eventY != lastTouchY)
        {
            boolean wasMoving = confirmedMove;
            checkForConfirmedMove(eventX, eventY);
            checkForConfirmedScroll();

            // We only send moves and drags for the primary touch point
            if (actionIndex == 0) {
                double rawX = eventX - lastTouchX;
                double rawY = eventY - lastTouchY;
                int deltaX, deltaY;

                if (pointerCount != 2) {
                    if (!confirmedMove && !confirmedDrag) {
                        lastTouchX = eventX;
                        lastTouchY = eventY;
                        return true;
                    }
                    // A confirmed swipe includes motion held back while it could still be a tap.
                    if (confirmedMove && !wasMoving && maxPointerCountInGesture == 1) {
                        rawX = eventX - originalTouchX;
                        rawY = eventY - originalTouchY;
                    }

                    // Preserve subpixel movement across events rather than rounding
                    // every sample independently. Always advance the raw origin so
                    // a direction change cannot reuse an old displacement.
                    double scaledX = rawX * xFactor * pointerSpeed + remainderX;
                    double scaledY = rawY * yFactor * pointerSpeed + remainderY;
                    deltaX = (int) Math.max(Short.MIN_VALUE, Math.min(Short.MAX_VALUE, scaledX));
                    deltaY = (int) Math.max(Short.MIN_VALUE, Math.min(Short.MAX_VALUE, scaledY));
                    remainderX = scaledX - deltaX;
                    remainderY = scaledY - deltaY;
                    lastTouchX = eventX;
                    lastTouchY = eventY;
                    if (deltaX != 0 || deltaY != 0) {
                        if (prefConfig.absoluteMouseMode) {
                            conn.sendMouseMoveAsMousePosition((short) deltaX, (short) deltaY,
                                    (short) targetView.getWidth(), (short) targetView.getHeight());
                        } else {
                            conn.sendMouseMove((short) deltaX, (short) deltaY);
                        }
                    }
                    return true;
                }

                // Scale the deltas based on the factors passed to our constructor
                deltaX = (int) Math.round(Math.abs(rawX) * xFactor);
                deltaY = (int) Math.round(Math.abs(rawY) * yFactor);

                // Fix up the signs
                if (eventX < lastTouchX) {
                    deltaX = -deltaX;
                }
                if (eventY < lastTouchY) {
                    deltaY = -deltaY;
                }

                if (confirmedScroll) {
                    conn.sendMouseHighResScroll((short)(deltaY * SCROLL_SPEED_FACTOR));
                }

                // If the scaling factor ended up rounding deltas to zero, wait until they are
                // non-zero to update lastTouch that way devices that report small touch events often
                // will work correctly
                if (deltaX != 0) {
                    lastTouchX = eventX;
                }
                if (deltaY != 0) {
                    lastTouchY = eventY;
                }
            }
            else {
                lastTouchX = eventX;
                lastTouchY = eventY;
            }
        }

        return true;
    }

    @Override
    public void cancelTouch() {
        cancelled = true;
        remainderX = remainderY = 0;

        // Cancel the drag timer
        cancelDragTimer();

        handler.removeCallbacks(finishClick);
        releaseButton();
    }

    @Override
    public boolean isCancelled() {
        return cancelled;
    }

    @Override
    public void setPointerCount(int pointerCount) {
        this.pointerCount = pointerCount;

        if (pointerCount > maxPointerCountInGesture) {
            maxPointerCountInGesture = pointerCount;
        }
    }
}
