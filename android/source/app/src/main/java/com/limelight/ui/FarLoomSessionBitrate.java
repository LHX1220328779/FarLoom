package com.limelight.ui;

import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import com.limelight.FarLoomEventLog;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/** Opt-in congestion control. Requests stay within the selected bitrate ceiling. */
public final class FarLoomSessionBitrate {
    public interface Source { int[] read() throws Exception; }
    public interface Actions {
        boolean valid();
        void send(int percent);
        void changed();
        long received();
        long missing();
        long lastDecoded();
        int rtt();
    }
    private final Source source;
    private final Actions actions;
    private final int ceiling;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ScheduledExecutorService io = Executors.newSingleThreadScheduledExecutor();
    private int actual = -1, encoderKbps, generation, baselineRtt = Integer.MAX_VALUE, delayedSamples;
    private boolean enabled, busy, closed, started, failed, recovering;
    private int pending = -1;
    private long previousReceived, previousMissing, lastChange, stableSince;
    private final Runnable tick = this::sample;

    public FarLoomSessionBitrate(int ceiling, boolean enabled, Source source, Actions actions) {
        this.ceiling = ceiling; this.enabled = enabled; this.source = source; this.actions = actions;
    }
    public int actual() { return actual; }
    public int targetKbps() { return actual > 0 ? ceiling * actual / 100 : 0; }
    public boolean enabled() { return enabled; }
    public boolean busy() { return busy; }
    public boolean failed() { return failed; }
    public boolean recovering() { return recovering; }

    public void start() {
        if (closed || started || !actions.valid()) return;
        started = true; busy = true;
        read(++generation, -1, SystemClock.uptimeMillis() + 3000, 0);
    }
    public void set(boolean value) {
        if (closed || busy || actual < 1 || !actions.valid()) return;
        enabled = value; stableSince = 0;
        request(value ? Math.min(actual, Math.max(1, 20000 * 100 / ceiling)) : 100, "mode");
        actions.changed();
    }
    private void request(int percent, String reason) {
        if (percent == actual && !failed) return;
        busy = true; failed = false; recovering = false; pending = percent;
        lastChange = SystemClock.uptimeMillis(); stableSince = 0;
        FarLoomEventLog.record("stream", "bitrate_request", "percent=" + percent + " reason=" + reason);
        actions.send(percent);
        read(++generation, percent, lastChange + 3000, 100);
        actions.changed();
    }
    private void read(int request, int wanted, long deadline, int delay) {
        io.schedule(() -> {
            try {
                int[] value = source.read();
                main.post(() -> {
                    if (closed || request != generation || !actions.valid()) return;
                    actual = value[0]; encoderKbps = value[1];
                    if (wanted > 0 && actual > 0 && actual != wanted && SystemClock.uptimeMillis() < deadline) {
                        read(request, wanted, deadline, 180); return;
                    }
                    busy = false; recovering = false; pending = -1;
                    failed = wanted > 0 && actual != wanted;
                    FarLoomEventLog.record("stream", "bitrate_state", "percent=" + actual +
                            " encoder_kbps=" + encoderKbps + " automatic=" + enabled + " failed=" + failed);
                    actions.changed();
                    if (wanted < 0 && enabled && actual > 0)
                        request(Math.min(actual, Math.max(1, 20000 * 100 / ceiling)), "start");
                    main.removeCallbacks(tick); main.postDelayed(tick, 1000);
                });
            } catch (Exception error) {
                main.post(() -> {
                    if (closed || request != generation || !actions.valid()) return;
                    // A congested status connection must not permanently stop congestion control.
                    // Reconcile the encrypted command already sent; never replay it on timeout.
                    recovering = error instanceof java.io.InterruptedIOException ||
                            error instanceof java.net.SocketException || error instanceof java.io.EOFException;
                    pending = wanted; busy = false; failed = true; actions.changed();
                    FarLoomEventLog.record("stream", "bitrate_state", "status_unavailable recovering=" +
                            recovering + " error=" + error.getClass().getSimpleName());
                    main.removeCallbacks(tick); main.postDelayed(tick, recovering ? 1000 : 3000);
                });
            }
        }, delay, TimeUnit.MILLISECONDS);
    }
    private void sample() {
        if (closed || !actions.valid()) return;
        long now = SystemClock.uptimeMillis(), received = actions.received(), missing = actions.missing();
        long good = Math.max(0, received - previousReceived), lost = Math.max(0, missing - previousMissing);
        previousReceived = received; previousMissing = missing;
        if (recovering && !busy) {
            busy = true;
            read(++generation, pending, now + 3000, 0);
            actions.changed();
        }
        int rtt = actions.rtt();
        if (rtt > 0) baselineRtt = Math.min(baselineRtt, rtt);
        long decoded = actions.lastDecoded();
        boolean stalled = decoded > 0 && now - decoded > 800;
        double loss = good + lost > 0 ? (double) lost / (good + lost) : 0;
        boolean delayed = rtt > 0 && rtt > baselineRtt + 60;
        delayedSamples = delayed ? Math.min(2, delayedSamples + 1) : 0;
        // Loss/stalls need an immediate response. A single cellular RTT spike
        // does not establish a growing send queue.
        boolean congested = loss > .02 || stalled || delayedSamples >= 2;
        if (enabled && !busy && !failed && actual > 0) {
            if (congested && now - lastChange >= 1500) {
                int floor = Math.min(100, Math.max(1, 4000 * 100 / ceiling));
                int next = Math.max(floor, actual * (loss > .15 || stalled ? 60 : 80) / 100);
                stableSince = 0;
                if (next < actual) {
                    FarLoomEventLog.record("stream", "bitrate_network", "received=" + good + " missing=" + lost +
                            " rtt_ms=" + rtt + " baseline_ms=" + baselineRtt + " stalled=" + stalled);
                    request(next, "congestion");
                }
            } else if (!delayed && !congested && good > 0 && loss < .003) {
                if (stableSince == 0) stableSince = now;
                if (now - stableSince >= 6000 && actual < 100) {
                    // Recover useful detail after congestion clears: at least
                    // 2 Mbps, or 10% of the current target, within the user ceiling.
                    int step = Math.max((2000 * 100 + ceiling - 1) / ceiling, (actual + 9) / 10);
                    request(Math.min(100, actual + step), "recovery");
                    stableSince = 0;
                }
            } else stableSince = 0;
        }
        main.postDelayed(tick, 1000);
    }
    public void close() {
        closed = true; generation++; main.removeCallbacks(tick); io.shutdownNow();
    }
}
