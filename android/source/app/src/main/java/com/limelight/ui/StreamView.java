package com.limelight.ui;

import android.annotation.TargetApi;
import android.content.Context;
import android.util.AttributeSet;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.SurfaceView;
import android.os.Build;
import android.text.InputType;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import java.util.HashSet;
import java.util.Set;

public class StreamView extends SurfaceView {
    private final FarLoomVideoGeometry geometry = new FarLoomVideoGeometry();
    private InputCallbacks inputCallbacks;
    private FarLoomInputConnection editor;
    private long editorGeneration;
    private int pendingKeyModifiers;
    private final Set<Long> preImeKeys = new HashSet<>();

    public boolean setVideoSize(int width, int height) {
        if (!geometry.setVideoSize(width, height, getHolder()::setFixedSize)) return false;
        requestLayout();
        return true;
    }

    public float getVideoAspectRatio() { return geometry.aspectRatio(); }

    public void setInputCallbacks(InputCallbacks callbacks) {
        dismissTextInput();
        preImeKeys.clear();
        this.inputCallbacks = callbacks;
    }

    public void cancelTextInput() {
        if (editor != null) editor.cancel();
        editorGeneration++;
        editor = null;
    }

    public void dismissTextInput() {
        takePendingKeyModifiers();
        cancelTextInput();
    }

    public boolean toggleKeyModifier(int mask) {
        if ((pendingKeyModifiers & mask) == 0 && editor != null && editor.isComposing()) return false;
        pendingKeyModifiers ^= mask;
        return true;
    }

    public int getPendingKeyModifiers() { return pendingKeyModifiers; }

    public boolean hasComposingText() { return editor != null && editor.isComposing(); }

    public int takePendingKeyModifiers() {
        int modifiers = pendingKeyModifiers;
        pendingKeyModifiers = 0;
        return modifiers;
    }

    public void clearKeyTracking() { preImeKeys.clear(); }

    boolean isCurrentEditor(FarLoomInputConnection connection, long generation) {
        return editor == connection && editorGeneration == generation;
    }

    boolean textInputAvailable() {
        return inputCallbacks != null && inputCallbacks.textInputAvailable();
    }

    void commitImeText(String text) { inputCallbacks.handleTextInput(text); }
    boolean dispatchImeKey(KeyEvent event) { return inputCallbacks.handleImeKeyEvent(event); }
    void releaseImeModifiers() { inputCallbacks.releaseImeModifiers(); }

    boolean consumeShortcutPreedit(CharSequence text) {
        if (pendingKeyModifiers == 0 || text.length() != 1 || text.charAt(0) < ' ' || text.charAt(0) > '~') return false;
        String shortcut = text.toString();
        inputCallbacks.handleTextInput(shortcut);
        cancelTextInput();
        ((InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE)).restartInput(this);
        return true;
    }

    @Override public boolean onCheckIsTextEditor() { return inputCallbacks != null; }

    @Override public InputConnection onCreateInputConnection(EditorInfo info) {
        if (inputCallbacks == null) return null;
        cancelTextInput();
        info.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE;
        info.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN;
        if (Build.VERSION.SDK_INT >= 26) info.imeOptions |= EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING;
        info.initialSelStart = info.initialSelEnd = 0;
        // No remote surrounding text is fabricated or retained as a local document.
        editor = new FarLoomInputConnection(this, editorGeneration);
        return editor;
    }

    public StreamView(Context context) {
        super(context);
    }

    public StreamView(Context context, AttributeSet attrs) {
        super(context, attrs);
    }

    public StreamView(Context context, AttributeSet attrs, int defStyleAttr) {
        super(context, attrs, defStyleAttr);
    }

    public StreamView(Context context, AttributeSet attrs, int defStyleAttr, int defStyleRes) {
        super(context, attrs, defStyleAttr, defStyleRes);
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        geometry.fit(MeasureSpec.getSize(widthMeasureSpec), MeasureSpec.getSize(heightMeasureSpec));
        setMeasuredDimension(geometry.viewWidth, geometry.viewHeight);
    }

    @Override
    public boolean onKeyPreIme(int keyCode, KeyEvent event) {
        if (isNavigationBack(event)) return super.onKeyPreIme(keyCode, event);
        // This callbacks allows us to override dumb IME behavior like when
        // Samsung's default keyboard consumes Shift+Space.
        boolean composing = editor != null && editor.isComposing();
        boolean shortcut = event.isCtrlPressed() || event.isMetaPressed()
                || (!composing && (event.isAltPressed() || (event.isShiftPressed() && keyCode == KeyEvent.KEYCODE_SPACE)
                || (pendingKeyModifiers != 0 && !KeyEvent.isModifierKey(keyCode))));
        long physicalKey = physicalKeyId(event);
        if (inputCallbacks != null && event.getAction() == KeyEvent.ACTION_UP && preImeKeys.remove(physicalKey)) {
            inputCallbacks.handleKeyUp(event);
            return true;
        }
        // Let the IME consume letters, candidate selection and backspace during composition.
        if (inputCallbacks != null && (editor == null || shortcut || preImeKeys.contains(physicalKey))) {
            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                if (inputCallbacks.handleKeyDown(event)) {
                    preImeKeys.add(physicalKey);
                    return true;
                }
            }
            else if (event.getAction() == KeyEvent.ACTION_UP) {
                if (inputCallbacks.handleKeyUp(event)) {
                    return true;
                }
            }
        }

        return super.onKeyPreIme(keyCode, event);
    }

    public static long physicalKeyId(KeyEvent event) {
        return ((long) event.getDeviceId() << 32) | (event.getKeyCode() & 0xffffffffL);
    }

    public static boolean isNavigationBack(KeyEvent event) {
        return event.getKeyCode() == KeyEvent.KEYCODE_BACK && !event.isFromSource(InputDevice.SOURCE_MOUSE)
                && !event.isFromSource(InputDevice.SOURCE_MOUSE_RELATIVE) && !event.isFromSource(InputDevice.SOURCE_GAMEPAD)
                && !event.isFromSource(InputDevice.SOURCE_JOYSTICK);
    }

    public interface InputCallbacks {
        boolean handleKeyUp(KeyEvent event);
        boolean handleKeyDown(KeyEvent event);
        default boolean textInputAvailable() { return false; }
        default void handleTextInput(String text) {}
        default void releaseImeModifiers() {}
        default boolean handleImeKeyEvent(KeyEvent event) {
            return event.getAction() == KeyEvent.ACTION_DOWN ? handleKeyDown(event)
                    : event.getAction() == KeyEvent.ACTION_UP && handleKeyUp(event);
        }
    }
}
