package android.os;

import java.util.Comparator;
import java.util.PriorityQueue;

/** Deterministic main looper for the production touch classes, with no device/SDK dependencies. */
public final class Handler {
    private record Entry(long due, long order, Handler owner, Runnable action) {}
    private static final PriorityQueue<Entry> queue = new PriorityQueue<>(
            Comparator.comparingLong(Entry::due).thenComparingLong(Entry::order));
    private static long now, order;
    public Handler(Looper ignored) {}
    public boolean postDelayed(Runnable action, long delay) {
        return queue.add(new Entry(now + delay, order++, this, action));
    }
    public void removeCallbacks(Runnable action) {
        queue.removeIf(e -> e.owner == this && e.action == action);
    }
    public static void advance(long millis) {
        long end = now + millis;
        while (!queue.isEmpty() && queue.peek().due <= end) {
            Entry e = queue.remove(); now = e.due; e.action.run();
        }
        now = end;
    }
}
