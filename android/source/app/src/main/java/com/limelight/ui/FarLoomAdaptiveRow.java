package com.limelight.ui;

import android.content.Context;
import android.util.AttributeSet;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;

import java.util.IdentityHashMap;
import java.util.Map;

/** Keeps native controls and their order while stacking rows that no longer fit. */
public final class FarLoomAdaptiveRow extends LinearLayout {
    private final Map<View, LayoutParams> original = new IdentityHashMap<>();
    private boolean stacked;

    public FarLoomAdaptiveRow(Context context) { this(context, null); }

    public FarLoomAdaptiveRow(Context context, AttributeSet attrs) {
        super(context, attrs);
        setBaselineAligned(false);
    }

    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        int available = Math.max(0, MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight());
        int required = 0;
        int natural = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED);
        for (int i = 0; i < getChildCount(); i++) {
            View child = getChildAt(i);
            if (!original.containsKey(child)) original.put(child, new LayoutParams((LayoutParams) child.getLayoutParams()));
            if (child.getVisibility() == GONE) continue;
            child.measure(natural, natural);
            LayoutParams lp = original.get(child);
            required += child.getMeasuredWidth() + lp.getMarginStart() + lp.getMarginEnd();
        }
        boolean compact = MeasureSpec.getMode(widthSpec) != MeasureSpec.UNSPECIFIED && required > available;
        if (compact != stacked) {
            stacked = compact;
            setOrientation(stacked ? VERTICAL : HORIZONTAL);
            int gap = Math.round(4 * getResources().getDisplayMetrics().density);
            int visible = 0;
            for (int i = 0; i < getChildCount(); i++) {
                View child = getChildAt(i);
                LayoutParams lp = new LayoutParams(original.get(child));
                if (stacked) {
                    lp.width = ViewGroup.LayoutParams.MATCH_PARENT;
                    lp.weight = 0;
                    if (child.getVisibility() != GONE && visible++ > 0) lp.topMargin += gap;
                }
                child.setLayoutParams(lp);
            }
        }
        super.onMeasure(widthSpec, heightSpec);
    }
}
