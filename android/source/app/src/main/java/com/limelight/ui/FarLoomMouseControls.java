package com.limelight.ui;

import android.content.Context;
import android.graphics.Rect;
import android.graphics.drawable.InsetDrawable;
import android.os.Build;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;

import com.limelight.FarLoomEventLog;
import com.limelight.R;
import com.limelight.nvstream.input.MouseButtonPacket;

/** Native mouse controls. Touches between controls still go to the stream. */
public final class FarLoomMouseControls extends FrameLayout {
    public interface Actions {
        void move(float dx, float dy);
        void button(byte button, boolean down);
        void scroll(short delta);
    }

    private enum Gesture { TOGGLE, HANDLE, PAD, BUTTON, WHEEL }

    private final Actions actions;
    private final Rect usable = new Rect();
    private final Rect area = new Rect();
    private final int touchSlop;
    private final Control left, middle, right, pointerWheel, shortcut, handle, pad, virtualLeft, virtualRight, virtualMiddle, wheel;
    private final LinearLayout mouse;
    private final ImageButton collapse;
    private boolean suppliedArea, pointer, virtualEnabled, expanded;
    private float anchorX = 1f, anchorY = .76f;

    public FarLoomMouseControls(Context context, Actions actions) {
        super(context);
        this.actions = actions;
        touchSlop = ViewConfiguration.get(context).getScaledTouchSlop();
        setMotionEventSplittingEnabled(true);
        left = new Control(Gesture.BUTTON, MouseButtonPacket.BUTTON_LEFT,
                R.drawable.fl_mouse_left, R.string.fl_mouse_pointer_left);
        middle = new Control(Gesture.BUTTON, MouseButtonPacket.BUTTON_MIDDLE,
                R.drawable.fl_mouse_middle, R.string.fl_mouse_pointer_middle);
        right = new Control(Gesture.BUTTON, MouseButtonPacket.BUTTON_RIGHT,
                R.drawable.fl_mouse_right, R.string.fl_mouse_pointer_right);
        left.setBackground(new InsetDrawable(left.getBackground(), dp(2)));
        middle.setBackground(new InsetDrawable(middle.getBackground(), dp(2)));
        middle.setAlpha(.78f);
        right.setBackground(new InsetDrawable(right.getBackground(), dp(2)));
        pointerWheel = new Control(Gesture.WHEEL, (byte) 0,
                R.drawable.fl_mouse_wheel, R.string.fl_mouse_wheel);
        shortcut = new Control(Gesture.TOGGLE, (byte) 0,
                R.drawable.fl_mouse_icon, R.string.fl_mouse_open);
        shortcut.setBackground(new InsetDrawable(shortcut.getBackground(), dp(6)));
        addView(left);
        addView(middle);
        addView(right);
        addView(pointerWheel);
        addView(shortcut);

        mouse = new LinearLayout(context);
        mouse.setGravity(Gravity.CENTER_VERTICAL);
        addView(mouse);
        handle = new Control(Gesture.HANDLE, (byte) 0,
                R.drawable.fl_mouse_icon, R.string.fl_mouse_move_panel);
        handle.setBackground(new InsetDrawable(handle.getBackground(), dp(6)));
        mouse.addView(handle, new LinearLayout.LayoutParams(dp(36), dp(40)));
        LinearLayout main = new LinearLayout(context);
        main.setOrientation(LinearLayout.VERTICAL);
        main.setBackgroundResource(R.drawable.fl_mouse_panel);
        main.setClipToOutline(true);
        mouse.addView(main, new LinearLayout.LayoutParams(0, LayoutParams.MATCH_PARENT, 1f));
        FrameLayout upper = new FrameLayout(context);
        main.addView(upper, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, dp(70)));
        LinearLayout keys = new LinearLayout(context);
        upper.addView(keys, new FrameLayout.LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));
        virtualLeft = new Control(Gesture.BUTTON, MouseButtonPacket.BUTTON_LEFT,
                R.drawable.fl_mouse_left, R.string.fl_mouse_left);
        virtualRight = new Control(Gesture.BUTTON, MouseButtonPacket.BUTTON_RIGHT,
                R.drawable.fl_mouse_right, R.string.fl_mouse_right);
        virtualLeft.setBackgroundResource(R.drawable.fl_mouse_left_lobe);
        virtualRight.setBackgroundResource(R.drawable.fl_mouse_right_lobe);
        virtualLeft.setScaleType(ImageView.ScaleType.FIT_START);
        virtualRight.setScaleType(ImageView.ScaleType.FIT_END);
        virtualLeft.setPadding(dp(12), dp(13), dp(31), dp(19));
        virtualRight.setPadding(dp(31), dp(13), dp(12), dp(19));
        keys.addView(virtualLeft, new LinearLayout.LayoutParams(0, LayoutParams.MATCH_PARENT, 1f));
        keys.addView(virtualRight, new LinearLayout.LayoutParams(0, LayoutParams.MATCH_PARENT, 1f));
        wheel = new Control(Gesture.WHEEL, (byte) 0, R.drawable.fl_mouse_wheel, R.string.fl_mouse_wheel);
        FrameLayout.LayoutParams wheelParams = new FrameLayout.LayoutParams(dp(26), dp(31), Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        wheelParams.topMargin = dp(6);
        upper.addView(wheel, wheelParams);
        virtualMiddle = new Control(Gesture.BUTTON, MouseButtonPacket.BUTTON_MIDDLE,
                R.drawable.fl_mouse_middle, R.string.fl_mouse_middle);
        FrameLayout.LayoutParams middleParams = new FrameLayout.LayoutParams(dp(26), dp(28), Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        middleParams.bottomMargin = dp(2);
        upper.addView(virtualMiddle, middleParams);
        pad = new Control(Gesture.PAD, MouseButtonPacket.BUTTON_LEFT,
                R.drawable.fl_mouse_pad, R.string.fl_mouse_pad);
        pad.setBackgroundResource(R.drawable.fl_mouse_body);
        main.addView(pad, new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, 0, 1f));

        collapse = new ImageButton(context);
        styleButton(collapse, R.drawable.fl_mouse_collapse, R.string.fl_mouse_close);
        collapse.setBackground(new InsetDrawable(collapse.getBackground(), dp(6)));
        collapse.setOnClickListener(v -> setExpanded(false));
        mouse.addView(collapse, new LinearLayout.LayoutParams(dp(36), dp(40)));

        applyVisibility();
        setVisibility(GONE);
    }

    public void update(boolean pointer, boolean virtualEnabled, boolean visible) {
        if (this.pointer != pointer || this.virtualEnabled != virtualEnabled || !visible) cancel();
        if (this.pointer != pointer || !virtualEnabled) expanded = false;
        this.pointer = pointer;
        this.virtualEnabled = virtualEnabled;
        applyVisibility();
        setVisibility(visible && (pointer || virtualEnabled) ? VISIBLE : GONE);
    }

    public void setUsableArea(Rect usable) {
        if (suppliedArea && this.usable.equals(usable)) return;
        suppliedArea = true;
        this.usable.set(usable);
        cancel();
        requestLayout();
    }

    public void cancel() {
        left.endGesture();
        middle.endGesture();
        right.endGesture();
        pointerWheel.endGesture();
        shortcut.endGesture();
        handle.endGesture();
        pad.endGesture();
        virtualLeft.endGesture();
        virtualRight.endGesture();
        virtualMiddle.endGesture();
        wheel.endGesture();
    }

    @Override protected void onDetachedFromWindow() {
        cancel();
        super.onDetachedFromWindow();
    }

    private void setExpanded(boolean expanded) {
        cancel();
        this.expanded = expanded;
        applyVisibility();
        FarLoomEventLog.record("stream", "virtual_mouse_panel", expanded ? "opened" : "collapsed");
    }

    private void applyVisibility() {
        left.setVisibility(pointer ? VISIBLE : GONE);
        middle.setVisibility(pointer ? VISIBLE : GONE);
        right.setVisibility(pointer ? VISIBLE : GONE);
        pointerWheel.setVisibility(pointer ? VISIBLE : GONE);
        shortcut.setVisibility(!pointer && virtualEnabled && !expanded ? VISIBLE : GONE);
        mouse.setVisibility(!pointer && virtualEnabled && expanded ? VISIBLE : GONE);
    }

    @Override protected void onMeasure(int widthSpec, int heightSpec) {
        int width = MeasureSpec.getSize(widthSpec);
        int height = MeasureSpec.getSize(heightSpec);
        setMeasuredDimension(width, height);
        area.set(0, 0, width, height);
        if (suppliedArea && !area.intersect(usable)) area.setEmpty();
        if (pointer) {
            int size = Math.max(0, Math.min(dp(52), Math.min(area.height(), area.width() / 4)));
            measure(left, size, size);
            measure(middle, Math.min(dp(44), size), Math.min(dp(44), size));
            measure(right, size, size);
            measure(pointerWheel, Math.min(dp(40), area.width() / 5), Math.min(dp(96), area.height() / 2));
        } else {
            int edge = Math.min(dp(8), Math.min(area.width(), area.height()) / 4);
            if (expanded) measure(mouse, Math.min(dp(182), area.width() - 2 * edge),
                    Math.min(dp(121), area.height() - 2 * edge));
            else measure(shortcut, Math.min(dp(48), area.width() - 2 * edge),
                    Math.min(dp(48), area.height() - 2 * edge));
        }
    }

    @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
        if (pointer) {
            int size = left.getMeasuredWidth();
            int edge = Math.min(dp(14), Math.min(area.width(), area.height()) / 8);
            int y = Math.max(area.top, area.bottom - size - edge);
            place(left, area.left + edge, y);
            place(right, area.right - size - edge, y);
            place(middle, area.centerX() - middle.getMeasuredWidth() / 2,
                    area.bottom - middle.getMeasuredHeight() - edge);
            int wheelWidth = pointerWheel.getMeasuredWidth();
            int wheelHeight = pointerWheel.getMeasuredHeight();
            int wheelX = area.right - wheelWidth - Math.min(dp(8), area.width() / 8);
            int wheelY = area.centerY() - wheelHeight / 2;
            wheelY = Math.max(area.top, Math.min(wheelY, y - wheelHeight - dp(8)));
            place(pointerWheel, wheelX, wheelY);
        } else {
            placeFloating(expanded ? mouse : shortcut);
        }
    }

    private void placeFloating(View view) {
        int edge = Math.min(dp(8), Math.min(area.width(), area.height()) / 4);
        int x = area.left + edge + Math.round(Math.max(0, area.width() - 2 * edge - view.getMeasuredWidth()) * anchorX);
        int y = area.top + edge + Math.round(Math.max(0, area.height() - 2 * edge - view.getMeasuredHeight()) * anchorY);
        place(view, x, y);
    }

    private void dragFloating(View view, float x, float y) {
        int edge = Math.min(dp(8), Math.min(area.width(), area.height()) / 4);
        int movableWidth = area.width() - 2 * edge - view.getWidth();
        int movableHeight = area.height() - 2 * edge - view.getHeight();
        if (movableWidth > 0) anchorX = clamp((x - area.left - edge) / movableWidth);
        if (movableHeight > 0) anchorY = clamp((y - area.top - edge) / movableHeight);
        placeFloating(view);
    }

    private static float clamp(float value) {
        return Math.max(0, Math.min(1, value));
    }

    private static void measure(View view, int width, int height) {
        view.measure(MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY));
    }

    private static void place(View view, int x, int y) {
        view.layout(x, y, x + view.getMeasuredWidth(), y + view.getMeasuredHeight());
    }

    private int dp(float value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private void styleButton(ImageButton button, int icon, int description) {
        button.setBackgroundResource(R.drawable.fl_mouse_key);
        button.setImageResource(icon);
        button.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
        button.setPadding(dp(4), dp(4), dp(4), dp(4));
        button.setContentDescription(getResources().getText(description));
        if (Build.VERSION.SDK_INT >= 26) button.setTooltipText(getResources().getText(description));
        button.setFocusable(true);
    }

    private void click(byte button) {
        actions.button(button, true);
        actions.button(button, false);
    }

    private final class Control extends ImageButton {
        private final Gesture gesture;
        private final byte button;
        private int active = -1;
        private float startX, startY, lastX, lastY, grabX, grabY, wheelFraction;
        private boolean moved, held;

        Control(Gesture gesture, byte button, int icon, int description) {
            super(FarLoomMouseControls.this.getContext());
            this.gesture = gesture;
            this.button = button;
            styleButton(this, icon, description);
            setOnClickListener(v -> {
                if (gesture == Gesture.TOGGLE) setExpanded(true);
                else if (gesture == Gesture.WHEEL) actions.scroll((short) -120);
                else if (gesture != Gesture.HANDLE) click(button);
            });
        }

        @Override public boolean onTouchEvent(MotionEvent event) {
            int action = event.getActionMasked();
            if (action == MotionEvent.ACTION_DOWN) {
                endGesture();
                active = event.getPointerId(0);
                startX = lastX = x(event, 0);
                startY = lastY = y(event, 0);
                View floating = gesture == Gesture.HANDLE ? mouse : this;
                grabX = floating.getLeft();
                grabY = floating.getTop();
                setPressed(true);
                if (gesture == Gesture.BUTTON) beginHold();
                return true;
            }
            if (action == MotionEvent.ACTION_CANCEL) {
                endGesture();
                return true;
            }
            if (active == -1) return true;
            if (action == MotionEvent.ACTION_MOVE) {
                int index = event.findPointerIndex(active);
                if (index != -1) moveTo(x(event, index), y(event, index));
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
                int index = event.getActionIndex();
                if (event.getPointerId(index) == active) {
                    moveTo(x(event, index), y(event, index));
                    boolean tap = !moved && !held;
                    endGesture();
                    if (tap) performClick();
                }
            }
            return true;
        }

        private float x(MotionEvent event, int index) {
            return gesture == Gesture.TOGGLE || gesture == Gesture.HANDLE
                    ? event.getRawX() + event.getX(index) - event.getX() : event.getX(index);
        }

        private float y(MotionEvent event, int index) {
            return gesture == Gesture.TOGGLE || gesture == Gesture.HANDLE
                    ? event.getRawY() + event.getY(index) - event.getY() : event.getY(index);
        }

        private void moveTo(float x, float y) {
            if (!moved && (Math.abs(x - startX) > touchSlop || Math.abs(y - startY) > touchSlop)) {
                moved = true;
            }
            if (!moved && !held) return;
            float dx = x - lastX;
            float dy = y - lastY;
            if (gesture == Gesture.TOGGLE || gesture == Gesture.HANDLE) {
                if (moved) dragFloating(gesture == Gesture.HANDLE ? mouse : this,
                        grabX + x - startX, grabY + y - startY);
            } else if (gesture == Gesture.WHEEL) {
                float delta = wheelFraction - dy * 3f / getResources().getDisplayMetrics().density;
                short steps = (short) Math.max(Short.MIN_VALUE, Math.min(Short.MAX_VALUE, (int) delta));
                wheelFraction = delta - steps;
                if (steps != 0) actions.scroll(steps);
            } else if (dx != 0 || dy != 0) {
                actions.move(dx, dy);
            }
            lastX = x;
            lastY = y;
        }

        private void beginHold() {
            if (active == -1 || held) return;
            held = true;
            actions.button(button, true);
        }

        private void endGesture() {
            if (held) actions.button(button, false);
            active = -1;
            held = false;
            moved = false;
            wheelFraction = 0;
            setPressed(false);
        }
    }
}
