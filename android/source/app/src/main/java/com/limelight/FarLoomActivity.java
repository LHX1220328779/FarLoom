package com.limelight;

import android.app.Activity;
import android.view.KeyEvent;
import android.view.MotionEvent;

public abstract class FarLoomActivity extends Activity {
    @Override protected void onResume() {
        super.onResume();
        FarLoomEventLog.record("activity", "resume", "screen=" + getComponentName().getShortClassName());
    }

    @Override protected void onPause() {
        FarLoomEventLog.record("activity", "pause", "screen=" + getComponentName().getShortClassName());
        super.onPause();
    }

    @Override public boolean dispatchTouchEvent(MotionEvent event) {
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: FarLoomEventLog.record("input", "touch.begin"); break;
            case MotionEvent.ACTION_POINTER_DOWN: FarLoomEventLog.record("input", "touch.pointer_added"); break;
            case MotionEvent.ACTION_POINTER_UP: FarLoomEventLog.record("input", "touch.pointer_removed"); break;
            case MotionEvent.ACTION_UP: FarLoomEventLog.record("input", "touch.end"); break;
            case MotionEvent.ACTION_CANCEL: FarLoomEventLog.record("input", "touch.cancel"); break;
            default: break;
        }
        return super.dispatchTouchEvent(event);
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        if (event.getAction() == KeyEvent.ACTION_UP) {
            FarLoomEventLog.record("input", event.getKeyCode() == KeyEvent.KEYCODE_BACK ? "back" : "key.up");
        }
        return super.dispatchKeyEvent(event);
    }
}
