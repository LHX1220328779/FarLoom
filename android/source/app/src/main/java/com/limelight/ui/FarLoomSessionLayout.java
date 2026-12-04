package com.limelight.ui;

import android.content.Context;
import android.graphics.Color;
import android.graphics.Rect;
import android.text.TextUtils;
import android.util.AttributeSet;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.TextView;
import com.limelight.R;

public final class FarLoomSessionLayout extends FrameLayout {
    private final Rect insets = new Rect();
    private final Rect baseInsets = new Rect();
    private final Rect visibleVideo = new Rect();
    private final Rect reportedVideo = new Rect();
    private FarLoomSessionRail rail;
    private FarLoomKeyBar keys;
    private View rightModifier;
    private View videoArea;
    private View stream;
    private View notices;
    private TextView warning;
    private TextView statistics;
    private boolean imeVisible;
    private int lastImeHeight;
    private int previousWidth, previousHeight;
    private Runnable visibleVideoChanged;

    public FarLoomSessionLayout(Context context, AttributeSet attrs) {
        super(context, attrs);
        setBackgroundColor(Color.BLACK);
    }

    public void setControls(FarLoomSessionRail rail, FarLoomKeyBar keys, View rightModifier) {
        this.rail = rail;
        this.keys = keys;
        this.rightModifier = rightModifier;
        videoArea = findViewById(R.id.flVideoViewport);
        stream = findViewById(R.id.surfaceView);
        notices = findViewById(R.id.flSessionNotices);
        warning = findViewById(R.id.notificationOverlay);
        statistics = findViewById(R.id.performanceOverlay);
        rail.setFocusable(false);
        rail.setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
        keys.setFocusable(false);
        keys.setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
        rightModifier.setFocusable(false);
        requestLayout();
    }

    public void setOcclusion(boolean imeVisible, int left, int top, int right, int bottom) {
        if (this.imeVisible == imeVisible && insets.left == left && insets.top == top &&
                insets.right == right && insets.bottom == bottom) return;
        this.imeVisible = imeVisible;
        insets.set(left, top, right, bottom);
        if (!imeVisible) baseInsets.set(left, top, right, bottom);
        else lastImeHeight = Math.max(lastImeHeight, Math.max(0, bottom - baseInsets.bottom));
        requestLayout();
    }

    public int getVisibleVideoBottom() { return visibleVideo.bottom; }

    public Rect getVisibleVideoRect() { return new Rect(visibleVideo); }

    public void setOnVisibleVideoChangedListener(Runnable listener) { visibleVideoChanged = listener; }

    @Override protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        if (rail != null) measureControls(getDefaultSize(0, widthMeasureSpec), getDefaultSize(0, heightMeasureSpec));
        super.onMeasure(widthMeasureSpec, heightMeasureSpec);
        measureNotices();
    }

    private void measureNotices() {
        if (notices == null || videoArea == null || stream == null) return;
        // StreamView is centered at its fitted size inside the unchanged video
        // viewport. Keep status text inside that image and the IME clipping area.
        int fittedLeft = (videoArea.getMeasuredWidth() - stream.getMeasuredWidth()) / 2;
        int fittedTop = (videoArea.getMeasuredHeight() - stream.getMeasuredHeight()) / 2;
        int left = Math.max(visibleVideo.left, fittedLeft);
        int top = Math.max(visibleVideo.top, fittedTop);
        int right = Math.min(visibleVideo.right, fittedLeft + stream.getMeasuredWidth());
        int bottom = Math.min(visibleVideo.bottom, fittedTop + stream.getMeasuredHeight());
        int insetX = Math.min(dp(8), Math.max(0, right - left) / 2);
        int insetY = Math.min(dp(8), Math.max(0, bottom - top) / 2);
        left += insetX;
        right = Math.max(left, right - insetX);
        top += insetY;
        bottom = Math.max(top, bottom - insetY);
        int availableHeight = bottom - top;
        int availableWidth = Math.min(dp(320), right - left);
        // Fit complete text lines, prioritizing the connection warning. The
        // underlying text remains available to accessibility when ellipsized.
        int warningHeight = 0;
        if (warning.getVisibility() != GONE) {
            limitLines(warning, availableHeight, 3);
            measureAtMost(warning, availableWidth, availableHeight);
            warningHeight = warning.getMeasuredHeight();
        }
        int statisticsMargin = ((ViewGroup.MarginLayoutParams) statistics.getLayoutParams()).topMargin;
        limitLines(statistics, Math.max(0, availableHeight - warningHeight - statisticsMargin), Integer.MAX_VALUE);
        measureAtMost(notices, availableWidth, availableHeight);
        int width = notices.getMeasuredWidth();
        int height = notices.getMeasuredHeight();
        place(notices, right - width, top, width, height);
        // The root lays out this direct child using the final measurement.
        // Its own clip keeps text inside even a very short IME viewport.
        notices.setClipBounds(new Rect(0, 0, width, Math.min(height, bottom - top)));
    }

    private static void limitLines(TextView text, int height, int maximum) {
        int padding = text.getCompoundPaddingTop() + text.getCompoundPaddingBottom();
        int lines = Math.min(maximum, Math.max(0, height - padding) / Math.max(1, text.getLineHeight()));
        if (text.getMaxLines() != lines) text.setMaxLines(lines);
        if (!TextUtils.equals(text.getContentDescription(), text.getText())) text.setContentDescription(text.getText());
    }

    private void measureControls(int width, int height) {
        if (previousWidth != width || previousHeight != height) {
            lastImeHeight = imeVisible ? Math.max(0, insets.bottom - baseInsets.bottom) : 0;
            previousWidth = width;
            previousHeight = height;
        }
        int gap = dp(6);
        // The base viewport is independent of IME height. Input mode changes
        // clip its lower part rather than measuring a smaller StreamView.
        int left = Math.min(width, baseInsets.left + gap);
        int right = Math.max(left, width - baseInsets.right - gap);
        int top = Math.min(height, baseInsets.top + gap);
        int baseBottom = Math.max(top, height - baseInsets.bottom - gap);
        int bottom = Math.max(top, height - Math.max(baseInsets.bottom, insets.bottom) - gap);
        int availableWidth = right - left;
        int baseHeight = baseBottom - top;
        boolean keysVisible = keys.getVisibility() != GONE;
        boolean modifierVisible = rightModifier.getVisibility() != GONE;
        boolean railVisible = rail.getVisibility() != GONE;

        int railWidth = 0;
        if (railVisible) {
            rail.setDocked(false);
            int budget = Math.min(availableWidth, Math.max(dp(72), availableWidth / 3));
            measureAtMost(rail, budget, baseHeight);
            railWidth = rail.getMeasuredWidth();
        }
        if (modifierVisible && railWidth == 0) railWidth = Math.min(dp(80), availableWidth);
        int videoRight = railWidth > 0 ? Math.max(left, right - railWidth - gap) : right;
        int dockWidth = Math.max(0, videoRight - left);
        int dockTop = bottom;
        int usableHeight = Math.max(0, bottom - top);
        int clipRight = videoRight;
        int toolsTop = top;
        boolean compact = keysVisible && keys.isKeyboardMode();
        if (compact) {
            int compactRight = Math.min(right, width - Math.max(baseInsets.right, insets.right) - gap);
            int compactTop = Math.min(bottom, Math.max(top, insets.top + gap));
            measureAtMost(keys, Math.max(0, compactRight - left), Math.max(0, bottom - compactTop));
            int compactLeft = compactRight - keys.getMeasuredWidth();
            int compactHeight = keys.getMeasuredHeight();
            place(keys, compactLeft, compactTop, keys.getMeasuredWidth(), compactHeight);
            clipRight = Math.min(videoRight, Math.max(left, compactLeft - gap));
            toolsTop = Math.min(bottom, compactTop + compactHeight + gap);
        } else if (keysVisible) {
            // Measure actual header text at the user's font scale before deciding
            // how much of the bottom input region is occupied.
            keys.measure(MeasureSpec.makeMeasureSpec(dockWidth, MeasureSpec.EXACTLY),
                    MeasureSpec.makeMeasureSpec(usableHeight, MeasureSpec.AT_MOST));
            int headerHeight = keys.getHeaderHeight();
            int rememberedHeight = lastImeHeight > 0 ? lastImeHeight : Math.round(baseHeight * .42f);
            int maximumHeight = Math.max(0, usableHeight - Math.min(dp(96), usableHeight / 3));
            int dockHeight = Math.min(maximumHeight,
                    Math.max(headerHeight + dp(96), headerHeight + rememberedHeight));
            if (imeVisible) dockHeight = Math.min(dockHeight, headerHeight);
            keys.measure(MeasureSpec.makeMeasureSpec(dockWidth, MeasureSpec.EXACTLY),
                    MeasureSpec.makeMeasureSpec(dockHeight, MeasureSpec.EXACTLY));
            dockTop = Math.max(top, bottom - dockHeight);
            place(keys, left, dockTop, dockWidth, dockHeight);
        }

        int visibleBottom = Math.max(top, dockTop - (keysVisible && !compact ? gap : 0));
        visibleVideo.set(Math.min(clipRight, baseInsets.left), baseInsets.top,
                clipRight, visibleBottom);
        if (videoArea != null) {
            place(videoArea, 0, 0, Math.max(1, videoRight), Math.max(1, height));
            videoArea.setClipBounds(new Rect(visibleVideo));
        }
        // The tool column stays beside the desktop. Limit its scroll viewport
        // to the unobscured region, preserving the desktop's width and origin.
        int toolHeight = Math.max(0, bottom - toolsTop);
        int modifierHeight = 0;
        if (modifierVisible) {
            measureAtMost(rightModifier, railWidth, toolHeight);
            modifierHeight = rightModifier.getMeasuredHeight();
            place(rightModifier, right - railWidth, bottom - modifierHeight, railWidth, modifierHeight);
        }
        if (railVisible) {
            int free = Math.max(0, toolHeight - modifierHeight - (modifierVisible ? gap : 0));
            rail.measure(MeasureSpec.makeMeasureSpec(railWidth, MeasureSpec.EXACTLY),
                    MeasureSpec.makeMeasureSpec(free, MeasureSpec.AT_MOST));
            int railHeight = Math.min(free, rail.getMeasuredHeight());
            place(rail, right - railWidth, toolsTop + (free - railHeight) / 2, railWidth, railHeight);
        }
    }

    @Override protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
        super.onLayout(changed, left, top, right, bottom);
        if (!reportedVideo.equals(visibleVideo)) {
            reportedVideo.set(visibleVideo);
            if (visibleVideoChanged != null) visibleVideoChanged.run();
        }
    }

    private static void measureAtMost(View view, int width, int height) {
        view.measure(MeasureSpec.makeMeasureSpec(width, MeasureSpec.AT_MOST), MeasureSpec.makeMeasureSpec(height, MeasureSpec.AT_MOST));
    }

    private static void place(View view, int left, int top, int width, int height) {
        LayoutParams params = (LayoutParams) view.getLayoutParams();
        params.gravity = Gravity.LEFT | Gravity.TOP;
        params.setMargins(left, top, 0, 0);
        params.width = width;
        params.height = height;
    }

    private int dp(int value) { return Math.round(value * getResources().getDisplayMetrics().density); }
}
