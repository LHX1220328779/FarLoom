package com.limelight.ui;

import com.limelight.FarLoomEventLog;
import android.text.Editable;
import android.text.Selection;
import android.view.KeyEvent;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.CompletionInfo;
import android.view.inputmethod.EditorInfo;

/** Local IME preedit with committed Unicode delivered through the native text-input channel. */
final class FarLoomInputConnection extends BaseInputConnection {
    private final StreamView view;
    private final long generation;
    private boolean closed;

    FarLoomInputConnection(StreamView view, long generation) {
        super(view, true);
        this.view = view;
        this.generation = generation;
        Selection.setSelection(getEditable(), 0);
    }

    private boolean available() {
        return !closed && view.isCurrentEditor(this, generation) && view.textInputAvailable();
    }

    boolean isComposing() {
        return !closed && getComposingSpanStart(getEditable()) >= 0;
    }

    void cancel() {
        if (closed) return;
        closed = true;
        if (view.isCurrentEditor(this, generation)) view.releaseImeModifiers();
        clearEditor();
    }

    private void clearEditor() {
        Editable text = getEditable();
        removeComposingSpans(text);
        text.clear();
        Selection.setSelection(text, 0);
    }

    @Override public boolean setComposingText(CharSequence text, int newCursorPosition) {
        if (!available() || text == null) return false;
        FarLoomEventLog.record("ime", "composition", text.length() == 0 ? "cleared" : "updated");
        if (getEditable().length() == 0 && view.consumeShortcutPreedit(text)) return true;
        return super.setComposingText(text, newCursorPosition);
    }

    @Override public boolean setComposingRegion(int start, int end) {
        if (!available() || start < 0 || end < 0 || start > getEditable().length() || end > getEditable().length()) return false;
        return super.setComposingRegion(start, end);
    }

    @Override public boolean commitText(CharSequence text, int newCursorPosition) {
        if (!available() || text == null) return false;
        FarLoomEventLog.record("ime", "commit", text.length() == 0 ? "empty" : "text");
        // Preedit never reached the host. Replacing it must not backspace or resend it there.
        String committed = text.toString();
        clearEditor();
        if (!committed.isEmpty()) view.commitImeText(committed);
        return true;
    }

    @Override public boolean finishComposingText() {
        if (!available()) return false;
        FarLoomEventLog.record("ime", "composition", "finished");
        String committed = getEditable().toString();
        clearEditor();
        if (!committed.isEmpty()) view.commitImeText(committed);
        return true;
    }

    @Override public boolean commitCompletion(CompletionInfo completion) {
        return completion != null && commitText(completion.getText(), 1);
    }

    @Override public boolean deleteSurroundingText(int beforeLength, int afterLength) {
        return delete(beforeLength, afterLength, false);
    }

    @Override public boolean deleteSurroundingTextInCodePoints(int beforeLength, int afterLength) {
        return delete(beforeLength, afterLength, true);
    }

    private boolean delete(int before, int after, boolean codePoints) {
        if (!available() || before < 0 || after < 0 || before > 4096 || after > 4096) return false;
        Editable text = getEditable();
        int start = Selection.getSelectionStart(text), end = Selection.getSelectionEnd(text);
        if (start < 0 || end < 0) return false;
        int left = Math.min(start, end), right = Math.max(start, end);
        int localBefore = Math.min(before, codePoints ? Character.codePointCount(text, 0, left) : left);
        int localAfter = Math.min(after, codePoints ? Character.codePointCount(text, right, text.length()) : text.length() - right);
        int deleteFrom = codePoints ? Character.offsetByCodePoints(text, left, -localBefore) : left - localBefore;
        int deleteTo = codePoints ? Character.offsetByCodePoints(text, right, localAfter) : right + localAfter;
        if (codePoints && (!codePointBoundary(text, left) || !codePointBoundary(text, right)
                || !validCodePoints(text, deleteFrom, left) || !validCodePoints(text, right, deleteTo))) return false;
        // BaseInputConnection expands deletion bounds around the composing span; that would
        // swallow backspace inside a candidate. Edit just the local caret surroundings here.
        text.delete(right, deleteTo);
        text.delete(deleteFrom, left);
        Selection.setSelection(text, deleteFrom, right - (left - deleteFrom));
        if (text.length() == 0) removeComposingSpans(text);
        // The remote document is unknown. Only deletions outside our local preedit cross JNI.
        for (int i = localBefore; i < before; i++) if (!tap(KeyEvent.KEYCODE_DEL)) return false;
        for (int i = localAfter; i < after; i++) if (!tap(KeyEvent.KEYCODE_FORWARD_DEL)) return false;
        return true;
    }

    private static boolean codePointBoundary(CharSequence text, int offset) {
        return offset <= 0 || offset >= text.length() || !Character.isHighSurrogate(text.charAt(offset - 1))
                || !Character.isLowSurrogate(text.charAt(offset));
    }

    private static boolean validCodePoints(CharSequence text, int start, int end) {
        if (!codePointBoundary(text, start) || !codePointBoundary(text, end)) return false;
        for (int i = start; i < end; i++) {
            char ch = text.charAt(i);
            if (Character.isLowSurrogate(ch)) return false;
            if (Character.isHighSurrogate(ch) && (++i >= end || !Character.isLowSurrogate(text.charAt(i)))) return false;
        }
        return true;
    }

    private boolean tap(int code) {
        return available() && view.dispatchImeKey(new KeyEvent(KeyEvent.ACTION_DOWN, code))
                && view.dispatchImeKey(new KeyEvent(KeyEvent.ACTION_UP, code));
    }

    @Override public boolean sendKeyEvent(KeyEvent event) {
        return available() && event != null && view.dispatchImeKey(event);
    }

    @Override public boolean performEditorAction(int actionCode) {
        return actionCode != EditorInfo.IME_ACTION_NONE && tap(KeyEvent.KEYCODE_ENTER);
    }

    @Override public void closeConnection() {
        cancel();
        super.closeConnection();
    }
}
