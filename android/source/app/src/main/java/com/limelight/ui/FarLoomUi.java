package com.limelight.ui;

import android.app.Activity;
import android.content.Context;
import android.graphics.Insets;
import android.os.Build;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.LinearLayout;

import com.limelight.R;

/** Centres the content column and applies insets only to FarLoom's non-stream screens. */
public final class FarLoomUi {
    private FarLoomUi() {}

    public static void installPage(Activity activity, boolean followKeyboard) {
        Window window = activity.getWindow();
        View root = activity.findViewById(android.R.id.content);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            window.setDecorFitsSystemWindows(false);
            root.setOnApplyWindowInsetsListener((v, insets) -> {
                Insets safe = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                int bottom = followKeyboard ? Math.max(safe.bottom, insets.getInsets(WindowInsets.Type.ime()).bottom) : safe.bottom;
                v.setPadding(safe.left, safe.top, safe.right, bottom);
                return insets;
            });
            root.requestApplyInsets();
        } else {
            root.setOnApplyWindowInsetsListener((v, insets) -> {
                v.setPadding(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(),
                        insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom());
                return insets;
            });
            root.requestApplyInsets();
        }
        applySystemBars(activity);
        FarLoomMotion.controls(root);
    }

    public static void applySystemBars(Activity activity) {
        Window window = activity.getWindow();
        int canvas = activity.getResources().getColor(R.color.fl_canvas);
        boolean lightBars = activity.getResources().getBoolean(R.bool.fl_light_system_bars);
        window.setStatusBarColor(Build.VERSION.SDK_INT >= Build.VERSION_CODES.M ? canvas : 0xff17212c);
        window.setNavigationBarColor(Build.VERSION.SDK_INT >= Build.VERSION_CODES.O ? canvas : 0xff17212c);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            WindowInsetsController controller = window.getInsetsController();
            int mask = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            if (controller != null) controller.setSystemBarsAppearance(lightBars ? mask : 0, mask);
        } else {
            View decor = window.getDecorView();
            int mask = Build.VERSION.SDK_INT >= Build.VERSION_CODES.M ? View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR : 0;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) mask |= View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
            decor.setSystemUiVisibility((decor.getSystemUiVisibility() & ~mask) | (lightBars ? mask : 0));
        }
    }

    public static final class PageColumn extends LinearLayout {
        public PageColumn(Context context, android.util.AttributeSet attrs) { super(context, attrs); }

        @Override
        protected void onMeasure(int widthSpec, int heightSpec) {
            int width = MeasureSpec.getSize(widthSpec);
            int contentWidth = getResources().getDimensionPixelSize(R.dimen.fl_ui_content_width);
            int outer = Math.max(0, (width - contentWidth) / 2);
            int gutter = getResources().getDimensionPixelSize(R.dimen.fl_gutter);
            if (getPaddingLeft() != gutter + outer) setPadding(gutter + outer, getPaddingTop(), gutter + outer, getPaddingBottom());
            super.onMeasure(widthSpec, heightSpec);
        }
    }
}
