package com.limelight.ui;

import android.content.Context;
import android.content.SharedPreferences;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.Objects;
import java.util.UUID;

/** Local host state and bounded connection history, without credentials. */
public final class FarLoomHistory {
    public static final int MAX_ENTRIES = 30;
    public static final int MAX_DEVICE_NAME_LENGTH = 128;
    private static final String HISTORY_KEY = "connection_history_v1";
    private static final String LEGACY_KEY = "last_connected_uuid";
    private static final String PREFIX = "v1\n";
    private static final String ACTIVE = "a1:", REMOVED = "x1:";
    private static final Object LOCK = new Object();

    private FarLoomHistory() {}

    public static final class Entry {
        public final String uuid;
        /** Zero means the legacy record did not contain a connection time. */
        public final long connectedAtMillis;

        public Entry(String uuid, long connectedAtMillis) {
            if (!validUuid(uuid) || connectedAtMillis < 0) throw new IllegalArgumentException("history entry");
            this.uuid = uuid;
            this.connectedAtMillis = connectedAtMillis;
        }
    }

    private static SharedPreferences store(Context context) {
        return context.getSharedPreferences("farloom_recent", Context.MODE_PRIVATE);
    }

    private static String stateKey(String uuid) { return "host_epoch." + uuid.toLowerCase(Locale.ROOT); }
    private static String nameKey(String uuid) { return "host_name." + uuid.toLowerCase(Locale.ROOT); }

    public static String nameOverride(Context context, String uuid) {
        if (!validUuid(uuid)) return null;
        return store(context).getString(nameKey(uuid), null);
    }

    public static String displayName(Context context, String uuid, String fallback) {
        String name = nameOverride(context, uuid);
        return name == null ? fallback : name;
    }

    public static boolean validDeviceName(String name) {
        if (name == null || name.isEmpty() || name.length() > MAX_DEVICE_NAME_LENGTH) return false;
        boolean visible = false;
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (Character.isISOControl(c) || c == '\u2028' || c == '\u2029') return false;
            if (!Character.isWhitespace(c) && !Character.isSpaceChar(c)) visible = true;
        }
        return visible;
    }

    public static boolean renameHost(Context context, String uuid, String epoch, String previous, String name) {
        if (!validDeviceName(name)) return false;
        synchronized (LOCK) {
            if (!isCurrentConnection(context, uuid, epoch)) return false;
            SharedPreferences prefs = store(context);
            String key = nameKey(uuid);
            if (!Objects.equals(previous, prefs.getString(key, null))) return false;
            prefs.edit().putString(key, name).apply();
            return true;
        }
    }

    private static boolean validEpoch(String epoch) {
        return epoch != null && epoch.matches("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");
    }

    private static boolean active(String state) {
        return state != null && state.startsWith(ACTIVE) && validEpoch(state.substring(ACTIVE.length()));
    }

    /** Capture before starting any host request. Deleted or corrupt host states fail closed. */
    public static String beginConnection(Context context, String uuid) {
        if (!validUuid(uuid)) return null;
        synchronized (LOCK) {
            SharedPreferences prefs = store(context);
            String state = prefs.getString(stateKey(uuid), null);
            if (state == null) {
                state = ACTIVE + UUID.randomUUID();
                prefs.edit().putString(stateKey(uuid), state).apply();
            }
            return active(state) ? state.substring(ACTIVE.length()) : null;
        }
    }

    /** Only an explicit successful add or pair may reactivate a removed identity. */
    public static String hostAdded(Context context, String uuid) {
        if (!validUuid(uuid)) return null;
        synchronized (LOCK) {
            SharedPreferences prefs = store(context);
            String state = prefs.getString(stateKey(uuid), null);
            if (!active(state)) {
                state = ACTIVE + UUID.randomUUID();
                prefs.edit().putString(stateKey(uuid), state).apply();
            }
            return state.substring(ACTIVE.length());
        }
    }

    public static boolean isRemoved(Context context, String uuid) {
        if (!validUuid(uuid)) return true;
        synchronized (LOCK) {
            String state = store(context).getString(stateKey(uuid), null);
            return state != null && !active(state);
        }
    }

    public static boolean isCurrentConnection(Context context, String uuid, String epoch) {
        if (!validUuid(uuid) || !validEpoch(epoch)) return false;
        synchronized (LOCK) {
            return (ACTIVE + epoch).equals(store(context).getString(stateKey(uuid), null));
        }
    }

    static boolean validUuid(String uuid) {
        if (uuid == null || uuid.isEmpty() || uuid.length() > 128) return false;
        for (int i = 0; i < uuid.length(); i++) {
            char c = uuid.charAt(i);
            if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') &&
                    c != '-' && c != '_' && c != '.' && c != ':') return false;
        }
        return true;
    }

    public static List<Entry> read(Context context) {
        synchronized (LOCK) {
            SharedPreferences prefs = store(context);
            String raw = prefs.getString(HISTORY_KEY, null);
            if (raw != null) {
                ArrayList<Entry> visible = new ArrayList<>();
                for (Entry entry : decode(raw)) if (!isRemoved(context, entry.uuid)) visible.add(entry);
                return Collections.unmodifiableList(visible);
            }

            String previous = prefs.getString(LEGACY_KEY, null);
            List<Entry> migrated = validUuid(previous) && !isRemoved(context, previous)
                    ? Collections.singletonList(new Entry(previous, 0)) : Collections.emptyList();
            write(prefs, migrated);
            return migrated;
        }
    }

    public static String latestUuid(Context context) {
        List<Entry> entries = read(context);
        return entries.isEmpty() ? null : entries.get(0).uuid;
    }

    /** Legacy callers have no attempt epoch; they may write only never-marked legacy hosts. */
    @Deprecated public static void recordStarted(Context context, String uuid) {
        recordStarted(context, uuid, System.currentTimeMillis());
    }

    @Deprecated public static void recordStarted(Context context, String uuid, long timeMillis) {
        if (!validUuid(uuid) || timeMillis <= 0) return;
        synchronized (LOCK) {
            if (store(context).getString(stateKey(uuid), null) != null) return;
            appendStarted(context, uuid, timeMillis);
        }
    }

    public static boolean recordStarted(Context context, String uuid, String epoch) {
        return recordStarted(context, uuid, epoch, System.currentTimeMillis());
    }

    public static boolean recordStarted(Context context, String uuid, String epoch, long timeMillis) {
        if (!validUuid(uuid) || !validEpoch(epoch) || timeMillis <= 0) return false;
        synchronized (LOCK) {
            if (!isCurrentConnection(context, uuid, epoch)) return false;
            appendStarted(context, uuid, timeMillis);
            return true;
        }
    }

    private static void appendStarted(Context context, String uuid, long timeMillis) {
        ArrayList<Entry> entries = new ArrayList<>();
        entries.add(new Entry(uuid, timeMillis));
        for (Entry old : read(context)) {
            if (old.uuid.equalsIgnoreCase(uuid) &&
                    (old.connectedAtMillis == 0 || old.connectedAtMillis == timeMillis)) continue;
            entries.add(old);
        }
        write(store(context), bounded(entries));
    }

    public static void remove(Context context, Entry selected) {
        if (selected == null) return;
        synchronized (LOCK) {
            ArrayList<Entry> entries = new ArrayList<>();
            for (Entry entry : read(context)) {
                if (entry.connectedAtMillis != selected.connectedAtMillis ||
                        !entry.uuid.equalsIgnoreCase(selected.uuid)) entries.add(entry);
            }
            write(store(context), entries);
        }
    }

    public static void forgetHost(Context context, String uuid) {
        if (!validUuid(uuid)) return;
        synchronized (LOCK) {
            ArrayList<Entry> entries = new ArrayList<>();
            for (Entry entry : read(context)) if (!entry.uuid.equalsIgnoreCase(uuid)) entries.add(entry);
            SharedPreferences prefs = store(context);
            historyEdit(prefs, entries).remove(nameKey(uuid)).putString(stateKey(uuid), REMOVED + UUID.randomUUID()).apply();
        }
    }

    public static void clear(Context context) {
        synchronized (LOCK) {
            // Retain the empty history marker so a legacy value cannot be migrated again.
            write(store(context), Collections.emptyList());
        }
    }

    private static void write(SharedPreferences prefs, List<Entry> entries) {
        historyEdit(prefs, entries).apply();
    }

    private static SharedPreferences.Editor historyEdit(SharedPreferences prefs, List<Entry> entries) {
        SharedPreferences.Editor edit = prefs.edit().putString(HISTORY_KEY, encode(entries));
        if (entries.isEmpty()) edit.remove(LEGACY_KEY);
        else edit.putString(LEGACY_KEY, entries.get(0).uuid);
        return edit;
    }

    private static List<Entry> bounded(List<Entry> input) {
        ArrayList<Entry> entries = new ArrayList<>(input);
        Collections.sort(entries, (a, b) -> Long.compare(b.connectedAtMillis, a.connectedAtMillis));
        if (entries.size() > MAX_ENTRIES) entries.subList(MAX_ENTRIES, entries.size()).clear();
        return Collections.unmodifiableList(entries);
    }

    public static String encode(List<Entry> entries) {
        StringBuilder value = new StringBuilder(PREFIX);
        for (Entry entry : bounded(entries)) {
            value.append(entry.connectedAtMillis).append('\t').append(entry.uuid).append('\n');
        }
        return value.toString();
    }

    public static List<Entry> decode(String raw) {
        if (raw == null || raw.length() > 32768 || !raw.startsWith(PREFIX)) return Collections.emptyList();
        ArrayList<Entry> entries = new ArrayList<>();
        for (String line : raw.substring(PREFIX.length()).split("\n", MAX_ENTRIES * 4 + 1)) {
            int split = line.indexOf('\t');
            if (split < 1) continue;
            String uuid = line.substring(split + 1);
            if (!validUuid(uuid)) continue;
            try {
                long time = Long.parseLong(line.substring(0, split));
                if (time < 0) continue;
                boolean duplicate = false;
                for (Entry old : entries) {
                    if (old.connectedAtMillis == time && old.uuid.equalsIgnoreCase(uuid)) duplicate = true;
                }
                if (!duplicate) entries.add(new Entry(uuid, time));
            } catch (NumberFormatException ignored) {}
        }
        return bounded(entries);
    }
}
