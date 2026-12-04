package com.limelight.ui;

import android.content.Context;
import android.os.Build;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.ImageButton;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Switch;

import com.limelight.R;

public final class FarLoomOperationControls {
    private FarLoomOperationControls() {}

    public static void addQuickActions(LinearLayout column, String[] labels, int[] icons,
                                       boolean[] active, Runnable[] actions) {
        Context context = column.getContext();
        LinearLayout row = row(column);
        row.setBackgroundResource(R.drawable.fl_operation_strip);
        row.setClipToOutline(true);
        for (int i = 0; i < actions.length; i++) {
            ImageButton button = new ImageButton(context);
            button.setBackgroundResource(R.drawable.fl_operation_cell);
            button.setImageResource(icons[i]);
            button.setImageTintList(context.getResources().getColorStateList(R.color.fl_operation_ink));
            button.setScaleType(ImageView.ScaleType.CENTER_INSIDE);
            button.setPadding(0, 0, 0, 0);
            button.setContentDescription(labels[i]);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) button.setTooltipText(labels[i]);
            markSelected(button, active[i]);
            Runnable action = actions[i];
            button.setOnClickListener(view -> action.run());
            row.addView(button, cell(dp(context, 48)));
        }
    }

    public static void addInputModes(LinearLayout column, boolean pointer, Runnable touch, Runnable pointerMode,
                                     boolean tablet, boolean virtualMouse, Runnable toggleTablet,
                                     Runnable toggleVirtualMouse, boolean showPointerButtons,
                                     Runnable togglePointerButtons) {
        FarLoomSheet.section(column, R.string.fl_mode);
        Context context = column.getContext();
        LinearLayout controls = new LinearLayout(context);
        controls.setOrientation(LinearLayout.VERTICAL);
        controls.setBackgroundResource(R.drawable.fl_operation_strip);
        controls.setClipToOutline(true);
        column.addView(controls, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        LinearLayout row = row(controls);
        addMode(row, R.string.fl_mode_direct, !pointer, touch);
        addMode(row, R.string.fl_mode_trackpad, pointer, pointerMode);
        View divider = new View(context);
        divider.setBackgroundColor(context.getResources().getColor(R.color.fl_operation_edge));
        LinearLayout.LayoutParams line = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                dp(context, 1));
        line.setMarginStart(dp(context, 10));
        line.setMarginEnd(dp(context, 10));
        controls.addView(divider, line);
        LinearLayout options = new FarLoomAdaptiveRow(context);
        controls.addView(options, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        if (pointer) {
            addToggle(options, R.string.fl_operation_pointer_buttons, showPointerButtons, togglePointerButtons);
        } else {
            addToggle(options, R.string.fl_operation_tablet, tablet, toggleTablet);
            addToggle(options, R.string.fl_operation_virtual_mouse, virtualMouse, toggleVirtualMouse);
        }
    }

    private static void addMode(LinearLayout row, int label, boolean selected, Runnable action) {
        Context context = row.getContext();
        Button button = new Button(context, null, 0, R.style.FlAction);
        button.setBackgroundResource(R.drawable.fl_operation_cell);
        button.setTextColor(context.getResources().getColorStateList(R.color.fl_operation_ink));
        button.setGravity(Gravity.CENTER);
        button.setText(label);
        button.setStateListAnimator(null);
        markSelected(button, selected);
        button.setOnClickListener(view -> { if (!selected) action.run(); });
        row.addView(button, cell(LinearLayout.LayoutParams.MATCH_PARENT));
    }

    private static void addToggle(LinearLayout group, int label, boolean checked, Runnable action) {
        Context context = group.getContext();
        Switch toggle = new Switch(context, null, 0, R.style.FlPointerSwitch);
        toggle.setBackgroundResource(R.drawable.fl_operation_cell);
        toggle.setText(label);
        toggle.setTextColor(context.getResources().getColor(R.color.fl_operation_silver));
        toggle.setTextSize(14);
        toggle.setPaddingRelative(dp(context, 10), 0, dp(context, 10), 0);
        toggle.setThumbTintList(context.getResources().getColorStateList(R.color.fl_operation_switch_thumb));
        toggle.setTrackTintList(context.getResources().getColorStateList(R.color.fl_operation_switch_track));
        toggle.setChecked(checked);
        toggle.setOnCheckedChangeListener((button, enabled) -> action.run());
        group.addView(toggle, cell(LinearLayout.LayoutParams.WRAP_CONTENT));
    }

    private static void markSelected(View view, boolean selected) {
        view.setSelected(selected);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && selected) {
            view.setStateDescription(view.getContext().getText(R.string.flp_selected));
        }
    }

    private static LinearLayout row(LinearLayout column) {
        LinearLayout row = new LinearLayout(column.getContext());
        row.setBaselineAligned(false);
        column.addView(row, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        return row;
    }

    private static LinearLayout.LayoutParams cell(int height) {
        return new LinearLayout.LayoutParams(0, height, 1f);
    }

    private static int dp(Context context, int value) {
        return Math.round(value * context.getResources().getDisplayMetrics().density);
    }
}
