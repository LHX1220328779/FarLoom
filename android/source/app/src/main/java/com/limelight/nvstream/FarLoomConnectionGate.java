package com.limelight.nvstream;

import java.util.concurrent.Semaphore;
import java.util.concurrent.atomic.AtomicBoolean;

/** A cancelled attempt cannot enter native streaming or release another connection's permit. */
public final class FarLoomConnectionGate {
    private static final Semaphore NATIVE_PERMIT = new Semaphore(1, true);
    private final Semaphore permit;
    private final AtomicBoolean cancelled = new AtomicBoolean();
    private final AtomicBoolean acquiring = new AtomicBoolean();
    private final AtomicBoolean held = new AtomicBoolean();

    public FarLoomConnectionGate() { this(NATIVE_PERMIT); }
    public FarLoomConnectionGate(Semaphore permit) { this.permit = permit; }

    public void cancel() { cancelled.set(true); }
    public boolean isCancelled() { return cancelled.get(); }

    public boolean acquire() throws InterruptedException {
        if (!acquiring.compareAndSet(false, true)) throw new IllegalStateException("connection already attempted");
        if (isCancelled()) return false;
        permit.acquire();
        held.set(true);
        if (isCancelled()) { release(); return false; }
        return true;
    }

    public void release() {
        if (held.compareAndSet(true, false)) permit.release();
    }
}
