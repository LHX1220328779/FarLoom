package com.limelight.ui;

import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.content.res.Configuration;
import android.graphics.Insets;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.style.ForegroundColorSpan;
import android.text.style.RelativeSizeSpan;
import android.view.Gravity;
import android.view.ContextThemeWrapper;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewGroup.LayoutParams;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.window.OnBackInvokedDispatcher;

import com.limelight.FarLoomEventLog;
import com.limelight.R;

import java.util.ArrayDeque;

/** A modal, native sheet. A child page replaces the contents without opening a second window. */
public final class FarLoomSheet extends Dialog {
    public interface Content { void render(LinearLayout column); }

    private static final int MATCH = LayoutParams.MATCH_PARENT;
    private static final int WRAP = LayoutParams.WRAP_CONTENT;
    private final ArrayDeque<Page> pages = new ArrayDeque<>();
    private final Screen screen;
    private final boolean session;
    private final LinearLayout surface;
    private final LinearLayout navigation;
    private final SheetScroll sheet;
    private final LinearLayout column;

    private static Context sheetContext(Activity owner, boolean session) {
        if (!session) return owner;
        ContextThemeWrapper context = new ContextThemeWrapper(owner, R.style.FarLoomSheetTheme);
        Configuration colors = new Configuration();
        colors.uiMode = (owner.getResources().getConfiguration().uiMode & ~Configuration.UI_MODE_NIGHT_MASK)
                | Configuration.UI_MODE_NIGHT_YES;
        context.applyOverrideConfiguration(colors);
        return context;
    }

    public FarLoomSheet(Activity owner, boolean keepImmersive) {
        super(sheetContext(owner, keepImmersive), R.style.FarLoomSheetTheme);
        session = keepImmersive;
        Context context = getContext();
        Window window = getWindow();
        window.setDimAmount(session ? 0.22f : 0.34f);
        window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
        window.setWindowAnimations(0);
        if (keepImmersive) {
            // Prepare the dialog's system UI before it takes focus from the stream window.
            window.getDecorView().setSystemUiVisibility(owner.getWindow().getDecorView().getSystemUiVisibility());
        }

        screen = new Screen(context);
        int edge = dp(context, 10);
        screen.setPadding(edge, edge, edge, edge);
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        if (Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false);
            screen.setOnApplyWindowInsetsListener((view, insets) -> {
                Insets safe = insets.getInsets(WindowInsets.Type.displayCutout() | WindowInsets.Type.systemBars());
                int bottom = Math.max(safe.bottom, insets.getInsets(WindowInsets.Type.ime()).bottom);
                view.setPadding(safe.left + edge, safe.top + edge, safe.right + edge, bottom + edge);
                return insets;
            });
        }
        screen.setOnClickListener(v -> goBack());
        screen.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        surface = new LinearLayout(context);
        surface.setOrientation(LinearLayout.VERTICAL);
        surface.setBackgroundResource(session ? R.drawable.fl_session_panel_surface : R.drawable.fl_sheet_surface);
        surface.setClipToOutline(true);
        surface.setElevation(dp(context, 12));
        surface.setClickable(true);
        navigation = new LinearLayout(context);
        navigation.setOrientation(LinearLayout.VERTICAL);
        if (session) {
            navigation.setPadding(dp(context, 16), dp(context, 8), dp(context, 16), dp(context, 6));
            surface.addView(navigation, new LinearLayout.LayoutParams(MATCH, WRAP));
        }
        sheet = new SheetScroll(context);
        sheet.setVerticalScrollBarEnabled(false);
        column = new LinearLayout(context);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(dp(context, 16), session ? 0 : dp(context, 9), dp(context, 16), dp(context, 16));
        sheet.addView(column, new FrameLayout.LayoutParams(MATCH, WRAP));
        surface.addView(sheet, new LinearLayout.LayoutParams(MATCH, WRAP, 1f));
        screen.addView(surface, new FrameLayout.LayoutParams(MATCH, WRAP));
        setContentView(screen);
        window.setLayout(MATCH, MATCH);
    }

    @Override
    public void show() {
        screen.addOnLayoutChangeListener(new View.OnLayoutChangeListener() {
            @Override
            public void onLayoutChange(View v, int left, int top, int right, int bottom,
                                       int oldLeft, int oldTop, int oldRight, int oldBottom) {
                v.removeOnLayoutChangeListener(this);
                FarLoomMotion.enter(surface, 1, session ? 10f : 28f, !screen.side);
            }
        });
        super.show();
        if (Build.VERSION.SDK_INT >= 33) {
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::goBack);
        }
    }

    public void push(int title, Content content) {
        push(title, R.string.fl_ui_close, content);
    }

    public void push(int title, int closeLabel, Content content) {
        if (FarLoomEventLog.enabled()) {
            FarLoomEventLog.record("sheet", "open", "page=" + getContext().getResources().getResourceEntryName(title));
        }
        pages.push(new Page(title, closeLabel, content, surface.findFocus(), sheet.getScrollY()));
        render(View.NO_ID, 0);
        if (!session && isShowing()) FarLoomMotion.enter(column, 1, 14f, !screen.side);
    }

    public void goBack() {
        FarLoomEventLog.record("sheet", pages.size() <= 1 ? "close" : "back");
        if (pages.size() <= 1) {
            dismiss();
        } else {
            Page child = pages.pop();
            render(child.previousFocusId, child.previousScroll);
            if (!session) FarLoomMotion.enter(column, -1, 14f, !screen.side);
        }
    }

    @Override
    public void onBackPressed() { goBack(); }

    public void refresh() {
        View focused = surface.findFocus();
        render(focused == null ? View.NO_ID : focused.getId(), sheet.getScrollY());
    }

    private void render(int previousFocusId, int scrollY) {
        Page page = pages.peek();
        Context c = getContext();
        column.removeAllViews();
        navigation.removeAllViews();
        LinearLayout heading = session ? navigation : column;
        if (Build.VERSION.SDK_INT >= 28) surface.setAccessibilityPaneTitle(c.getString(page.title));
        boolean child = pages.size() > 1;

        if (!session) {
            View grabber = new View(c);
            grabber.setBackgroundResource(R.drawable.fl_sheet_grabber);
            LinearLayout.LayoutParams handle = new LinearLayout.LayoutParams(dp(c, 34), dp(c, 4));
            handle.gravity = Gravity.CENTER_HORIZONTAL;
            column.addView(grabber, handle);
        }
        LinearLayout header = new FarLoomAdaptiveRow(c);
        header.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams headerParams = new LinearLayout.LayoutParams(MATCH, WRAP);
        if (!session) headerParams.topMargin = dp(c, 7);
        headerParams.bottomMargin = dp(c, session ? 2 : 10);
        heading.addView(header, headerParams);
        TextView title = text(c, page.title, session ? 24 : 22, R.color.fl_text);
        title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        if (Build.VERSION.SDK_INT >= 28) title.setAccessibilityHeading(true);
        int backLabel = child && page.closeLabel == R.string.fl_ui_close ? R.string.fl_back : page.closeLabel;
        Button back = newButton(header, R.layout.fl_sheet_header_action, R.id.flSheetBack, backLabel);
        if (session) {
            String name = back.getText().toString();
            back.setText("");
            back.setContentDescription(name);
            if (Build.VERSION.SDK_INT >= 26) back.setTooltipText(name);
            back.setBackgroundResource(R.drawable.fl_session_control);
            back.setCompoundDrawablesRelativeWithIntrinsicBounds(
                    icon(c, child && backLabel == R.string.fl_back ? R.drawable.fl_ic_back : R.drawable.fl_session_close),
                    null, null, null);
            back.setPaddingRelative(dp(c, 14), 0, dp(c, 14), 0);
            back.setStateListAnimator(null);
        }
        back.setOnClickListener(v -> goBack());
        if (session && child) header.addView(back);
        header.addView(title, new LinearLayout.LayoutParams(0, WRAP, 1f));
        if (!session || !child) header.addView(back);

        page.content.render(column);
        if (!session) FarLoomMotion.controls(column);
        sheet.nextScroll = scrollY;
        sheet.requestLayout();
        View previous = previousFocusId == View.NO_ID ? null : column.findViewById(previousFocusId);
        if (previous != null) previous.requestFocus();
        else back.requestFocus();
    }

    public static LinearLayout group(LinearLayout column) {
        LinearLayout group = new LinearLayout(column.getContext());
        group.setOrientation(LinearLayout.VERTICAL);
        group.setBackgroundResource(R.drawable.fl_group);
        group.setClipToOutline(true);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(MATCH, WRAP);
        if (column.getChildCount() > 0 && column.getChildAt(column.getChildCount() - 1) instanceof LinearLayout) {
            lp.topMargin = dp(column.getContext(), 8);
        }
        column.addView(group, lp);
        return group;
    }

    public static void body(LinearLayout column, int textRes) {
        body(column, column.getContext().getText(textRes));
    }

    public static void body(LinearLayout column, CharSequence value) {
        Context c = column.getContext();
        TextView text = text(c, 0, 14, R.color.fl_muted);
        text.setText(value);
        text.setLineSpacing(dp(c, 3), 1f);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(MATCH, WRAP);
        lp.setMargins(dp(c, 2), dp(c, 4), dp(c, 2), dp(c, 12));
        column.addView(text, lp);
    }

    public static void section(LinearLayout column, int label) {
        Context c = column.getContext();
        TextView title = text(c, label, 13, R.color.fl_muted);
        title.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        if (Build.VERSION.SDK_INT >= 28) title.setAccessibilityHeading(true);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(MATCH, WRAP);
        lp.setMargins(dp(c, 2), column.getChildCount() == 0 ? dp(c, 4) : dp(c, 16), dp(c, 2), dp(c, 6));
        column.addView(title, lp);
    }

    public static TextView field(LinearLayout group, int labelRes, CharSequence value, boolean selectable) {
        if (value == null || value.length() == 0) return null;
        Context c = group.getContext();
        if (group.getChildCount() > 0) divider(group);
        LinearLayout row = new LinearLayout(c);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(dp(c, 14), dp(c, 10), dp(c, 14), dp(c, 10));
        row.addView(text(c, labelRes, 13, R.color.fl_muted));
        TextView detail = text(c, 0, 16, R.color.fl_text);
        detail.setText(value);
        detail.setTextIsSelectable(selectable);
        if (selectable) detail.setTextDirection(View.TEXT_DIRECTION_LTR);
        row.addView(detail, new LinearLayout.LayoutParams(MATCH, WRAP));
        group.addView(row, new LinearLayout.LayoutParams(MATCH, WRAP));
        return detail;
    }

    public static Button action(LinearLayout group, int id, int label, boolean disclosure,
                                boolean destructive, View.OnClickListener click) {
        return action(group, id, label, 0, disclosure ? R.drawable.fl_ic_chevron : 0, destructive, click);
    }

    public static Button action(LinearLayout group, int id, int label, int icon, int accessory,
                                boolean destructive, View.OnClickListener click) {
        if (group.getChildCount() > 0) divider(group);
        Button button = newButton(group, R.layout.fl_sheet_row_action, id, label);
        button.setCompoundDrawablesRelativeWithIntrinsicBounds(icon == 0 ? null : icon(group.getContext(), icon), null,
                accessory == 0 ? null : group.getContext().getDrawable(accessory), null);
        if (destructive) button.setTextColor(group.getResources().getColorStateList(R.color.fl_sheet_danger_text));
        activate(button, id, label, click);
        group.addView(button);
        return button;
    }

    public static Button primary(LinearLayout column, int id, int label, boolean destructive,
                                 View.OnClickListener click) {
        Context c = column.getContext();
        Button button = new Button(c, null, 0, R.style.FlPrimary);
        button.setId(id);
        button.setText(label);
        button.setBackgroundResource(destructive ? R.drawable.fl_session_critical : R.drawable.fl_session_primary);
        button.setTextColor(c.getResources().getColorStateList(destructive ? R.color.fl_sheet_danger_text : R.color.fl_primary_text));
        button.setStateListAnimator(null);
        activate(button, id, label, click);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(MATCH, WRAP);
        lp.topMargin = dp(c, 10);
        column.addView(button, lp);
        return button;
    }

    public static void summary(Button button, CharSequence label, CharSequence value) {
        SpannableStringBuilder lines = new SpannableStringBuilder(label).append('\n');
        int start = lines.length();
        lines.append(value);
        lines.setSpan(new RelativeSizeSpan(.84f), start, lines.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        lines.setSpan(new ForegroundColorSpan(button.getResources().getColor(R.color.fl_muted)),
                start, lines.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        button.setText(lines);
    }

    public static void markChoice(Button button, boolean selected) {
        button.setSelected(selected);
        button.setCompoundDrawablesRelativeWithIntrinsicBounds(0, 0, selected ? R.drawable.fl_session_check : 0, 0);
        if (Build.VERSION.SDK_INT >= 30)
            button.setStateDescription(selected ? button.getContext().getText(R.string.flp_selected) : null);
    }

    private static void activate(Button button, int id, int label, View.OnClickListener click) {
        button.setOnClickListener(v -> {
            if (FarLoomEventLog.enabled()) {
                FarLoomEventLog.record("sheet", "activate", "control=" + v.getResources().getResourceEntryName(
                        id == View.NO_ID ? label : id));
            }
            click.onClick(v);
        });
    }

    private static Button newButton(ViewGroup parent, int layout, int id, int label) {
        Button button = (Button) LayoutInflater.from(parent.getContext()).inflate(layout, parent, false);
        button.setId(id);
        button.setText(label);
        return button;
    }

    private static Drawable icon(Context c, int res) {
        Drawable icon = c.getDrawable(res).mutate();
        icon.setTint(c.getResources().getColor(R.color.fl_muted));
        return icon;
    }

    private static TextView text(Context c, int label, int size, int color) {
        TextView view = new TextView(c);
        if (label != 0) view.setText(label);
        view.setTextSize(size);
        view.setTextColor(c.getResources().getColor(color));
        return view;
    }

    private static void divider(LinearLayout group) {
        Context c = group.getContext();
        View line = new View(c);
        line.setBackgroundResource(R.color.fl_line);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(MATCH, dp(c, 1));
        lp.setMargins(dp(c, 14), 0, dp(c, 14), 0);
        group.addView(line, lp);
    }

    private static int dp(Context c, int value) {
        return Math.round(c.getResources().getDisplayMetrics().density * value);
    }

    private static final class Page {
        final int title, closeLabel, previousFocusId, previousScroll;
        final Content content;

        Page(int title, int closeLabel, Content content, View previousFocus, int previousScroll) {
            this.title = title;
            this.closeLabel = closeLabel;
            this.content = content;
            previousFocusId = previousFocus == null ? View.NO_ID : previousFocus.getId();
            this.previousScroll = previousScroll;
        }
    }

    private static final class SheetScroll extends ScrollView {
        private int nextScroll = -1;

        SheetScroll(Context c) { super(c); }

        @Override public boolean shouldDelayChildPressedState() { return false; }

        @Override
        protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
            super.onLayout(changed, left, top, right, bottom);
            if (nextScroll >= 0) {
                scrollTo(0, nextScroll);
                nextScroll = -1;
            }
        }
    }

    private final class Screen extends FrameLayout {
        private boolean side;

        Screen(Context c) { super(c); }

        @Override
        protected void onMeasure(int widthSpec, int heightSpec) {
            int width = MeasureSpec.getSize(widthSpec) - getPaddingLeft() - getPaddingRight();
            int height = MeasureSpec.getSize(heightSpec) - getPaddingTop() - getPaddingBottom();
            side = width > height * 1.17f;
            FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) surface.getLayoutParams();
            lp.width = Math.max(0, side ? Math.min(dp(getContext(), session ? 366 : 420), (int)(width * 0.65f))
                    : Math.min(dp(getContext(), 520), width));
            lp.gravity = side ? Gravity.END | Gravity.CENTER_VERTICAL : Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL;
            super.onMeasure(widthSpec, heightSpec);
        }
    }
}
