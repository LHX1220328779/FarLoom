package com.limelight.ui;

import android.content.Context;
import android.os.Bundle;
import android.os.Parcelable;
import android.util.AttributeSet;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;

import com.limelight.R;
import com.limelight.nvstream.input.KeyboardPacket;

import java.util.LinkedHashMap;
import java.util.Map;

/** Grouped native office keys. Every control leaves focus with the stream editor. */
public final class FarLoomKeyBar extends LinearLayout {
    public interface Actions {
        void key(int code);
        void shortcut(int code, int modifiers);
        void modifier(int mask);
        boolean inputMode(boolean keyboard);
        void hide();
    }
    private Actions actions;
    private final Map<Integer, Button> modifiers = new LinkedHashMap<>();
    private final Button[] tabs = new Button[3];
    private final Button keyboardModeButton, shortcutsModeButton;
    private final HorizontalScrollView navigation;
    private final ScrollView keyScroll;
    private final KeyFlow keys;
    private int selectedGroup;
    private int builtGroup = -1;
    private int modifierFlags;
    private boolean keyboardMode = true;

    public FarLoomKeyBar(Context context, AttributeSet attrs) {
        super(context, attrs);
        setOrientation(VERTICAL);
        setBackgroundResource(R.drawable.fl_tools_button);
        setClipToOutline(true);
        setPadding(dp(6), dp(4), dp(6), dp(4));
        setClickable(true); // Gaps between keys belong to this dock, not the remote desktop.
        setFocusable(false);
        setFocusableInTouchMode(false);
        setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);

        LinearLayout header = row();
        addView(header, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
        keyboardModeButton = button(header, "Aa");
        keyboardModeButton.setId(R.id.flInputTextMode);
        keyboardModeButton.setContentDescription(getContext().getString(R.string.flk_input_text));
        keyboardModeButton.setOnClickListener(view -> requestInputMode(true));
        shortcutsModeButton = button(header, "Ctrl");
        shortcutsModeButton.setId(R.id.flInputShortcutMode);
        shortcutsModeButton.setContentDescription(getContext().getString(R.string.flk_input_shortcuts));
        shortcutsModeButton.setOnClickListener(view -> requestInputMode(false));

        navigation = horizontalScroll();
        LinearLayout groups = row();
        navigation.addView(groups);
        header.addView(navigation, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1));
        int[] titles = {R.string.flk_common, R.string.flk_navigation, R.string.flk_function};
        int[] ids = {R.id.flKeysCommon, R.id.flKeysNavigation, R.id.flKeysFunction};
        for (int i = 0; i < titles.length; i++) {
            final int group = i;
            tabs[i] = button(groups, getResources().getString(titles[i]));
            tabs[i].setId(ids[i]);
            tabs[i].setOnClickListener(view -> showGroup(group));
        }
        Button hide = button(header, "⌄");
        hide.setId(R.id.flKeysHide);
        hide.setContentDescription(getResources().getString(R.string.fls_hide_keyboard));
        hide.setOnClickListener(view -> { if (actions != null) actions.hide(); });

        keyScroll = new ScrollView(context);
        keyScroll.setId(R.id.flInputKeyPalette);
        keyScroll.setFillViewport(false);
        keyScroll.setClipToPadding(false);
        keyScroll.setFocusable(false);
        keyScroll.setFocusableInTouchMode(false);
        keyScroll.setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
        keys = new KeyFlow(context);
        keyScroll.addView(keys, new ScrollView.LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));
        addView(keyScroll, new LayoutParams(LayoutParams.MATCH_PARENT, 0, 1));
        FarLoomMotion.controls(header);
        updateInputMode();
    }

    private HorizontalScrollView horizontalScroll() {
        HorizontalScrollView scroll = new HorizontalScrollView(getContext());
        scroll.setHorizontalScrollBarEnabled(false);
        scroll.setFillViewport(false);
        scroll.setFocusable(false);
        scroll.setFocusableInTouchMode(false);
        scroll.setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
        return scroll;
    }

    private LinearLayout row() {
        LinearLayout row = new LinearLayout(getContext());
        row.setOrientation(HORIZONTAL);
        row.setLayoutParams(new ViewGroup.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
        return row;
    }

    public void setActions(Actions actions) { this.actions = actions; }

    public void setKeyboardMode(boolean keyboard) {
        if (keyboardMode == keyboard) return;
        keyboardMode = keyboard;
        updateInputMode();
    }

    public boolean isKeyboardMode() { return keyboardMode; }

    private void requestInputMode(boolean keyboard) {
        if (keyboardMode == keyboard) return;
        if (actions != null && actions.inputMode(keyboard)) setKeyboardMode(keyboard);
    }

    private void updateInputMode() {
        keyboardModeButton.setSelected(keyboardMode);
        shortcutsModeButton.setSelected(!keyboardMode);
        navigation.setVisibility(keyboardMode ? GONE : VISIBLE);
        if (!keyboardMode) buildSelectedGroup();
        keyScroll.setVisibility(keyboardMode ? GONE : VISIBLE);
        requestLayout();
    }

    /** Layout measures this at the real width/font scale before reserving dock space. */
    public int getHeaderHeight() {
        return getChildAt(0).getMeasuredHeight() + getPaddingTop() + getPaddingBottom();
    }

    public void setModifiers(int flags) {
        if (flags == modifierFlags) return;
        modifierFlags = flags;
        updateModifiers();
    }

    private void updateModifiers() {
        for (Map.Entry<Integer, Button> entry : modifiers.entrySet()) {
            boolean selected = (modifierFlags & entry.getKey()) != 0;
            entry.getValue().setSelected(selected);
            entry.getValue().setContentDescription(entry.getValue().getText() + getContext().getString(
                    selected ? R.string.fls_modifier_selected : R.string.fls_modifier_once));
        }
    }

    private void showGroup(int group) {
        selectedGroup = Math.max(0, Math.min(tabs.length - 1, group));
        if (!keyboardMode) buildSelectedGroup();
        keyScroll.scrollTo(0, 0);
    }

    private void buildSelectedGroup() {
        if (builtGroup == selectedGroup) return;
        builtGroup = selectedGroup;
        keys.removeAllViews();
        modifiers.clear();
        for (int i = 0; i < tabs.length; i++) {
            tabs[i].setSelected(i == selectedGroup);
            tabs[i].setContentDescription(tabs[i].getText() + getContext().getString(
                    i == selectedGroup ? R.string.flk_group_selected : R.string.flk_group_open));
        }
        if (selectedGroup == 0) common();
        else if (selectedGroup == 1) navigation();
        else function();
        updateModifiers();
        FarLoomMotion.controls(keys);
    }

    private void common() {
        shortcut(R.string.flk_copy, KeyEvent.KEYCODE_C, KeyboardPacket.MODIFIER_CTRL);
        shortcut(R.string.flk_paste, KeyEvent.KEYCODE_V, KeyboardPacket.MODIFIER_CTRL);
        shortcut(R.string.flk_cut, KeyEvent.KEYCODE_X, KeyboardPacket.MODIFIER_CTRL);
        shortcut(R.string.flk_select_all, KeyEvent.KEYCODE_A, KeyboardPacket.MODIFIER_CTRL);
        shortcut(R.string.flk_undo, KeyEvent.KEYCODE_Z, KeyboardPacket.MODIFIER_CTRL);
        shortcut(R.string.flk_redo, KeyEvent.KEYCODE_Y, KeyboardPacket.MODIFIER_CTRL);
        shortcut(R.string.flk_redo_shift, KeyEvent.KEYCODE_Z,
                KeyboardPacket.MODIFIER_CTRL | KeyboardPacket.MODIFIER_SHIFT);
        shortcut(R.string.flk_save, KeyEvent.KEYCODE_S, KeyboardPacket.MODIFIER_CTRL);
        shortcut(R.string.flk_find, KeyEvent.KEYCODE_F, KeyboardPacket.MODIFIER_CTRL);
        shortcut("Ctrl+P", KeyEvent.KEYCODE_P, KeyboardPacket.MODIFIER_CTRL);
        shortcut("Ctrl+O", KeyEvent.KEYCODE_O, KeyboardPacket.MODIFIER_CTRL);
        shortcut("Ctrl+N", KeyEvent.KEYCODE_N, KeyboardPacket.MODIFIER_CTRL);
        shortcut("Ctrl+T", KeyEvent.KEYCODE_T, KeyboardPacket.MODIFIER_CTRL);
        shortcut("Ctrl+W", KeyEvent.KEYCODE_W, KeyboardPacket.MODIFIER_CTRL);
        shortcut("Ctrl+Tab", KeyEvent.KEYCODE_TAB, KeyboardPacket.MODIFIER_CTRL);
        shortcut("Ctrl+Shift+Tab", KeyEvent.KEYCODE_TAB,
                KeyboardPacket.MODIFIER_CTRL | KeyboardPacket.MODIFIER_SHIFT);
        shortcut(R.string.flk_switch_window, KeyEvent.KEYCODE_TAB, KeyboardPacket.MODIFIER_ALT);
        shortcut(R.string.flk_close_window, KeyEvent.KEYCODE_F4, KeyboardPacket.MODIFIER_ALT);
        modifiers();
        key("Esc", KeyEvent.KEYCODE_ESCAPE);
        key("Tab", KeyEvent.KEYCODE_TAB);
        key("Enter", KeyEvent.KEYCODE_ENTER);
        key("Space", KeyEvent.KEYCODE_SPACE);
    }

    private void navigation() {
        modifiers();
        key("Esc", KeyEvent.KEYCODE_ESCAPE);
        key("Tab", KeyEvent.KEYCODE_TAB);
        key("←", KeyEvent.KEYCODE_DPAD_LEFT).setContentDescription(getContext().getString(R.string.fls_key_left));
        key("↑", KeyEvent.KEYCODE_DPAD_UP).setContentDescription(getContext().getString(R.string.fls_key_up));
        key("↓", KeyEvent.KEYCODE_DPAD_DOWN).setContentDescription(getContext().getString(R.string.fls_key_down));
        key("→", KeyEvent.KEYCODE_DPAD_RIGHT).setContentDescription(getContext().getString(R.string.fls_key_right));
        key("Home", KeyEvent.KEYCODE_MOVE_HOME);
        key("End", KeyEvent.KEYCODE_MOVE_END);
        key("PgUp", KeyEvent.KEYCODE_PAGE_UP);
        key("PgDn", KeyEvent.KEYCODE_PAGE_DOWN);
        key("Insert", KeyEvent.KEYCODE_INSERT);
        key("⌫", KeyEvent.KEYCODE_DEL).setContentDescription(getContext().getString(R.string.fls_key_backspace));
        key("Delete", KeyEvent.KEYCODE_FORWARD_DEL).setContentDescription(getContext().getString(R.string.fls_key_delete));
        key("Enter", KeyEvent.KEYCODE_ENTER);
        key("Space", KeyEvent.KEYCODE_SPACE);
        key("CapsLk", KeyEvent.KEYCODE_CAPS_LOCK);
    }

    private void function() {
        modifiers();
        for (int i = 0; i < 12; i++) key("F" + (i + 1), KeyEvent.KEYCODE_F1 + i);
        key("PrtSc", KeyEvent.KEYCODE_SYSRQ).setContentDescription(getContext().getString(R.string.flk_print_screen));
        key("Pause", KeyEvent.KEYCODE_BREAK);
        key("ScrLk", KeyEvent.KEYCODE_SCROLL_LOCK);
        key("NumLk", KeyEvent.KEYCODE_NUM_LOCK);
    }

    private void modifiers() {
        modifier("Ctrl", KeyboardPacket.MODIFIER_CTRL);
        modifier("Alt", KeyboardPacket.MODIFIER_ALT);
        modifier("Shift", KeyboardPacket.MODIFIER_SHIFT);
        modifier("Win / ⌘", KeyboardPacket.MODIFIER_META);
    }

    private void shortcut(int title, int code, int flags) {
        shortcut(getContext().getString(title), code, flags);
    }

    private void shortcut(String title, int code, int flags) {
        Button button = button(keys, title);
        button.setOnClickListener(view -> { if (actions != null) actions.shortcut(code, flags); });
    }

    private Button key(String title, int code) {
        Button button = button(keys, title);
        button.setOnClickListener(view -> { if (actions != null) actions.key(code); });
        return button;
    }

    private void modifier(String title, int mask) {
        Button button = button(keys, title);
        modifiers.put(mask, button);
        button.setOnClickListener(view -> { if (actions != null) actions.modifier(mask); });
    }

    private Button button(ViewGroup row, String text) {
        Button button = new Button(getContext(), null, 0, R.style.FlSessionKey);
        button.setText(text);
        button.setSingleLine(true);
        button.setContentDescription(text);
        button.setFocusable(false);
        button.setFocusableInTouchMode(false);
        if (row instanceof LinearLayout) {
            LayoutParams lp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
            lp.setMarginEnd(dp(3));
            row.addView(button, lp);
        } else {
            row.addView(button, new ViewGroup.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));
        }
        return button;
    }

    /** Native wrapping keys retain comfortable touch targets inside one scroll area. */
    private final class KeyFlow extends ViewGroup {
        private int[] positions = new int[0];

        KeyFlow(Context context) {
            super(context);
            setFocusable(false);
            setDescendantFocusability(FOCUS_BLOCK_DESCENDANTS);
            setPadding(0, dp(3), 0, dp(3));
        }

        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            int width = MeasureSpec.getSize(widthSpec);
            int available = Math.max(1, width - getPaddingLeft() - getPaddingRight());
            int x = getPaddingLeft(), y = getPaddingTop(), lineHeight = 0;
            int gap = dp(4);
            int minWidth = dp(56), minHeight = dp(48);
            if (positions.length < 2 * getChildCount()) positions = new int[2 * getChildCount()];
            for (int index = 0; index < getChildCount(); index++) {
                View key = getChildAt(index);
                if (key.getVisibility() == GONE) continue;
                key.measure(MeasureSpec.makeMeasureSpec(available, MeasureSpec.AT_MOST),
                        MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
                int keyWidth = Math.min(available, Math.max(minWidth, key.getMeasuredWidth()));
                if (x > getPaddingLeft() && x + keyWidth > width - getPaddingRight()) {
                    x = getPaddingLeft();
                    y += lineHeight + gap;
                    lineHeight = 0;
                }
                if (keyWidth != key.getMeasuredWidth()) {
                    key.measure(MeasureSpec.makeMeasureSpec(keyWidth, MeasureSpec.EXACTLY),
                            MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED));
                }
                int keyHeight = Math.max(minHeight, key.getMeasuredHeight());
                positions[2 * index] = x;
                positions[2 * index + 1] = y;
                x += keyWidth + gap;
                lineHeight = Math.max(lineHeight, keyHeight);
            }
            setMeasuredDimension(resolveSize(width, widthSpec),
                    resolveSize(y + lineHeight + getPaddingBottom(), heightSpec));
        }

        @Override protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
            int minHeight = dp(48);
            for (int index = 0; index < getChildCount(); index++) {
                View key = getChildAt(index);
                if (key.getVisibility() == GONE) continue;
                int x = positions[2 * index], y = positions[2 * index + 1];
                key.layout(x, y, x + key.getMeasuredWidth(), y + Math.max(minHeight, key.getMeasuredHeight()));
            }
        }
    }

    @Override protected Parcelable onSaveInstanceState() {
        Bundle state = new Bundle();
        state.putParcelable("parent", super.onSaveInstanceState());
        state.putInt("group", selectedGroup);
        return state;
    }

    @Override protected void onRestoreInstanceState(Parcelable saved) {
        if (!(saved instanceof Bundle)) { super.onRestoreInstanceState(saved); return; }
        Bundle state = (Bundle) saved;
        super.onRestoreInstanceState(state.getParcelable("parent"));
        showGroup(state.getInt("group", 0));
    }

    private int dp(int value) { return Math.round(value * getResources().getDisplayMetrics().density); }
}
