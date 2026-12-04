package com.limelight.ui;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;

import com.limelight.nvstream.http.FarLoomDisplays;

import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/** On-demand authenticated reads and bounded switch confirmation; never runs on the media thread. */
public final class FarLoomSessionDisplays {
    public interface Source { FarLoomDisplays read() throws Exception; }
    public interface Actions {
        boolean valid();
        boolean switchTo(int index);
        void changed(FarLoomDisplays inventory, boolean busy, boolean failed);
    }

    private final Source source;
    private final Actions actions;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ScheduledExecutorService io = Executors.newSingleThreadScheduledExecutor(r -> {
        Thread thread = new Thread(r, "FarLoom displays");
        thread.setDaemon(true);
        return thread;
    });
    private FarLoomDisplays inventory;
    private int generation;
    private boolean busy, closed;

    public FarLoomSessionDisplays(Source source, Actions actions) {
        this.source = source; this.actions = actions;
    }

    public FarLoomDisplays inventory() { return inventory; }
    public boolean isBusy() { return busy; }

    public void refresh() {
        if (busy || closed || !actions.valid()) return;
        int request = ++generation;
        busy = true; actions.changed(inventory, true, false);
        read(request, fresh -> finish(request, fresh, false));
    }

    public void adjacent(int direction) {
        FarLoomDisplays.Display target = inventory == null ? null : inventory.adjacent(direction);
        if (target != null) select(target.id);
        else refresh();
    }

    public void select(String id) {
        if (busy || closed || !actions.valid() || inventory == null ||
                !inventory.supported || inventory.find(id) == null) return;
        int request = ++generation;
        busy = true; actions.changed(inventory, true, false);
        // Recheck the connection's selector and resolve the stable ID to its current slot.
        read(request, fresh -> {
            FarLoomDisplays.Display target = fresh.find(id);
            if (!fresh.supported || fresh.current() == null || target == null) {
                finish(request, fresh, true); return;
            }
            inventory = fresh;
            if (target.current) { finish(request, fresh, false); return; }
            if (!actions.switchTo(target.index)) { finish(request, fresh, true); return; }
            confirm(request, id, SystemClock.uptimeMillis() + 8000, 0);
        });
    }

    private interface Loaded { void accept(FarLoomDisplays fresh); }

    private boolean active(int request) {
        return !closed && request == generation && actions.valid();
    }

    private void read(int request, Loaded loaded) {
        io.execute(() -> {
            try {
                FarLoomDisplays fresh = source.read();
                main.post(() -> { if (active(request)) loaded.accept(fresh); });
            } catch (Exception error) {
                main.post(() -> { if (active(request)) finish(request, inventory, true); });
            }
        });
    }

    private void confirm(int request, String id, long deadline, int attempt) {
        io.schedule(() -> {
            try {
                FarLoomDisplays fresh = source.read();
                main.post(() -> {
                    if (!active(request)) return;
                    FarLoomDisplays.Display current = fresh.current();
                    if (!fresh.supported || fresh.find(id) == null) finish(request, fresh, true);
                    else if (current != null && current.id.equals(id)) finish(request, fresh, false);
                    else if (SystemClock.uptimeMillis() >= deadline || attempt >= 4) finish(request, fresh, true);
                    else confirm(request, id, deadline, attempt + 1);
                });
            } catch (Exception error) {
                main.post(() -> { if (active(request)) finish(request, inventory, true); });
            }
        }, attempt == 0 ? 250 : 400, TimeUnit.MILLISECONDS);
    }

    private void finish(int request, FarLoomDisplays fresh, boolean failed) {
        if (!active(request)) return;
        inventory = fresh; busy = false;
        actions.changed(inventory, false, failed);
    }

    public void cancel() { generation++; busy = false; }
    public void close() { closed = true; cancel(); io.shutdownNow(); }
}
