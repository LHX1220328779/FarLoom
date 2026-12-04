package com.limelight;

import android.os.SystemClock;
import android.util.Log;

import java.util.concurrent.atomic.AtomicLong;

/** Local diagnostic events. Callers pass fixed labels and non-sensitive measurements only. */
public final class FarLoomEventLog {
    private static final String TAG = "FarLoomEvent";
    private static final AtomicLong sequence = new AtomicLong();

    private FarLoomEventLog() {}

    public static boolean enabled() {
        return BuildConfig.DEBUG || Log.isLoggable(TAG, Log.DEBUG);
    }

    public static void record(String source, String event) {
        record(source, event, "");
    }

    public static void record(String source, String event, String outcome) {
        if (enabled()) {
            Log.i(TAG, "seq=" + sequence.incrementAndGet() + " elapsed_ms=" + SystemClock.elapsedRealtime()
                    + " source=" + source + " event=" + event + (outcome.isEmpty() ? "" : " " + outcome));
        }
    }
}
