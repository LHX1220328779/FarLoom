package com.limelight.ui;

import android.content.Context;
import android.animation.ValueAnimator;
import android.os.Build;
import android.provider.Settings;
import android.text.Layout;
import android.util.AttributeSet;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewConfiguration;
import android.view.animation.PathInterpolator;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/** Native overlay sizing only; video and remote-input coordinates are untouched. */
public final class FarLoomSessionRail extends ScrollView {
    private boolean docked;
    public interface DisplaySwipe { void switchBy(int direction); }
    private final FarLoomRailSwipe swipe = new FarLoomRailSwipe();
    private DisplaySwipe displaySwipe;
    private boolean displaysAvailable, swipeEligible, swiping;
    private float initialTranslation;

    public FarLoomSessionRail(Context context, AttributeSet attrs) { super(context, attrs); }

    @Override public boolean shouldDelayChildPressedState() { return false; }

    public void setDisplaySwipe(boolean available, DisplaySwipe action) {
        displaysAvailable = available;
        displaySwipe = action;
        if (!available) cancelSwipe();
    }

    public void setDocked(boolean docked) {
        if (this.docked == docked) return;
        this.docked = docked;
        cancelSwipe();
        scrollTo(0, 0);
        requestLayout();
    }

    @Override public boolean onInterceptTouchEvent(MotionEvent event) {
        if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
            swipeEligible = displaysAvailable && displaySwipe != null && !docked &&
                    !canScrollVertically(-1) && !canScrollVertically(1);
            if (swipeEligible) {
                animate().cancel();
                initialTranslation = getTranslationY();
                swipe.begin(event.getRawX(), event.getRawY());
                swiping = false;
                return false;
            }
        }
        if (!swipeEligible) return super.onInterceptTouchEvent(event);
        if (event.getPointerCount() != 1 || event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
            cancelSwipe();
            return true;
        }
        if (event.getActionMasked() == MotionEvent.ACTION_MOVE &&
                swipe.move(event.getRawX(), event.getRawY(), ViewConfiguration.get(getContext()).getScaledTouchSlop())) {
            swiping = true;
            getParent().requestDisallowInterceptTouchEvent(true);
            return true; // Native dispatch cancels the button that received the initial down.
        }
        if (event.getActionMasked() == MotionEvent.ACTION_UP) cancelSwipe();
        return false;
    }

    @Override public boolean onTouchEvent(MotionEvent event) {
        if (!swipeEligible && !swiping) return super.onTouchEvent(event);
        if (event.getPointerCount() != 1 || event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
            cancelSwipe(); return true;
        }
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_MOVE:
                swipe.move(event.getRawX(), event.getRawY(), ViewConfiguration.get(getContext()).getScaledTouchSlop());
                setTranslationY(Math.max(-dp(64), Math.min(dp(64), initialTranslation + swipe.offset(dp(64)))));
                return true;
            case MotionEvent.ACTION_UP:
                int direction = swipe.finish(dp(38));
                swipeEligible = swiping = false;
                settle();
                if (direction != 0 && displaysAvailable && displaySwipe != null) displaySwipe.switchBy(direction);
                return true;
            default:
                return true;
        }
    }

    private void cancelSwipe() {
        swipe.cancel(); swipeEligible = swiping = false; settle();
    }

    private void settle() {
        animate().cancel();
        boolean motion = Build.VERSION.SDK_INT >= 26 ? ValueAnimator.areAnimatorsEnabled() :
                Settings.Global.getFloat(getContext().getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1f) > 0;
        if (motion) animate().translationY(0).setDuration(180).setInterpolator(new PathInterpolator(.22f, 1f, .34f, 1f)).start();
        else setTranslationY(0);
    }

    @Override protected void onDetachedFromWindow() {
        animate().cancel(); swipe.cancel(); swipeEligible = swiping = false; setTranslationY(0);
        super.onDetachedFromWindow();
    }

    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        if (getChildCount() == 0) {
            super.onMeasure(widthSpec, heightSpec);
            return;
        }
        LinearLayout actions = (LinearLayout) getChildAt(0);
        int padding = getPaddingLeft() + getPaddingRight();
        int available = MeasureSpec.getMode(widthSpec) == MeasureSpec.UNSPECIFIED ? dp(220) : MeasureSpec.getSize(widthSpec);
        int visible = 0, rowWidth = 0, columnWidth = dp(72);
        for (int index = 0; index < actions.getChildCount(); index++) {
            View action = actions.getChildAt(index);
            if (action.getVisibility() == GONE) continue;
            visible++;
            int width = actionWidth((TextView) action);
            rowWidth += width;
            columnWidth = Math.max(columnWidth, width + padding);
        }
        boolean horizontal = docked && visible > 0 && available >= visible * dp(48) + padding;
        actions.setOrientation(horizontal ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        int width = Math.min(available, horizontal ? rowWidth + padding : Math.min(columnWidth, dp(220)));
        for (int index = 0; index < actions.getChildCount(); index++) {
            View action = actions.getChildAt(index);
            LinearLayout.LayoutParams params = (LinearLayout.LayoutParams) action.getLayoutParams();
            params.width = !horizontal ? ViewGroup.LayoutParams.MATCH_PARENT : rowWidth + padding <= width
                    ? actionWidth((TextView) action) : (width - padding) / visible;
            params.height = horizontal ? ViewGroup.LayoutParams.MATCH_PARENT : ViewGroup.LayoutParams.WRAP_CONTENT;
            params.gravity = Gravity.CENTER;
        }
        super.onMeasure(MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY), heightSpec);
    }

    private int actionWidth(TextView action) {
        int label = (int) Math.ceil(Layout.getDesiredWidth(action.getText(), action.getPaint()));
        return Math.max(dp(48), label + action.getPaddingLeft() + action.getPaddingRight());
    }

    private int dp(int value) { return Math.round(value * getResources().getDisplayMetrics().density); }
}
