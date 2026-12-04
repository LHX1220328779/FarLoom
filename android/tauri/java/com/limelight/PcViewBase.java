package com.limelight;

import android.os.Bundle;
import android.webkit.WebView;
import com.limelight.ui.FarLoomWorkbench;
import dev.farloom.android.TauriActivity;

public abstract class PcViewBase extends TauriActivity implements FarLoomWorkbench.Container {
    private WebView surface;
    private Runnable waiting;
    @Override protected void onCreate(Bundle saved) {
        setTheme(R.style.FarLoomShellTheme);
        super.onCreate(saved);
    }
    @Override public void onWebViewCreate(WebView view) {
        super.onWebViewCreate(view);
        surface = view;
        if (waiting != null) { Runnable attach = waiting; waiting = null; attach.run(); }
    }
    @Override public WebView workbenchSurface() { return surface; }
    @Override public void whenSurfaceReady(Runnable action) {
        if (surface == null) waiting = action; else action.run();
    }
    @Override protected void onResume() {
        super.onResume();
        FarLoomEventLog.record("activity", "resume", "screen=workbench");
    }
    @Override protected void onPause() {
        FarLoomEventLog.record("activity", "pause", "screen=workbench");
        super.onPause();
    }
}
