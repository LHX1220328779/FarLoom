package com.limelight.ui;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/** Session-scoped audio routing, acknowledged by the host without restarting video. */
public final class FarLoomSessionAudio {
    public interface Source { int read() throws Exception; }
    public interface Actions {
        boolean valid();
        void send(boolean enabled);
        void changed(int actual, boolean busy, boolean failed);
    }
    private final Source source;
    private final Actions actions;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ScheduledExecutorService io = Executors.newSingleThreadScheduledExecutor();
    private int actual = -1, generation;
    private boolean busy, closed;

    public FarLoomSessionAudio(Source source, Actions actions) { this.source = source; this.actions = actions; }
    public int actual() { return actual; }
    public boolean busy() { return busy; }
    public void refresh() {
        if (closed || busy || !actions.valid()) return;
        busy = true; actions.changed(actual, true, false);
        read(++generation, -1, 0, 0);
    }
    public void set(boolean enabled) {
        if (closed || busy || actual < 0 || !actions.valid()) return;
        busy = true; actions.changed(actual, true, false);
        actions.send(enabled);
        read(++generation, enabled ? 1 : 0, SystemClock.uptimeMillis() + 4000, 100);
    }
    private void read(int request, int wanted, long deadline, int delay) {
        io.schedule(() -> {
            try {
                int value = source.read();
                main.post(() -> {
                    if (closed || request != generation || !actions.valid()) return;
                    actual = value;
                    if (wanted >= 0 && value >= 0 && value != wanted && SystemClock.uptimeMillis() < deadline) {
                        read(request, wanted, deadline, 180); return;
                    }
                    busy = false; actions.changed(actual, false, wanted >= 0 && value != wanted);
                });
            } catch (Exception error) {
                main.post(() -> {
                    if (closed || request != generation || !actions.valid()) return;
                    busy = false; actions.changed(actual, false, true);
                });
            }
        }, delay, TimeUnit.MILLISECONDS);
    }
    public void cancel() { generation++; busy = false; }
    public void close() { closed = true; cancel(); io.shutdownNow(); }
}
