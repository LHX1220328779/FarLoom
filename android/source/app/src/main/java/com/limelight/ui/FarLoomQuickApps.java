package com.limelight.ui;

import android.content.Context;
import android.content.SharedPreferences;

import com.limelight.nvstream.http.NvApp;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Set;

/** Persisted homepage pins bind the exact native ID and name selected by the user. */
public final class FarLoomQuickApps {
    public static final int MAX_PINNED = 12;
    private static final int DEFAULT_PINNED = 6;
    private static final String LEGACY = "v1;", PREFIX = "v2\n";
    private static final Object LOCK = new Object();

    private FarLoomQuickApps() {}

    public static final class Pin {
        public final int id;
        public final String name;

        public Pin(int id, String name) {
            if (id == 0 || !validName(name)) throw new IllegalArgumentException("quick app identity");
            this.id = id;
            this.name = name;
        }
    }

    private static boolean validName(String name) {
        if (name == null || name.trim().isEmpty() || name.length() > 512) return false;
        for (int i = 0; i < name.length(); i++) {
            char ch = name.charAt(i);
            if (Character.isHighSurrogate(ch)) {
                if (++i >= name.length() || !Character.isLowSurrogate(name.charAt(i))) return false;
            } else if (Character.isLowSurrogate(ch)) return false;
        }
        return true;
    }

    private static SharedPreferences store(Context context) {
        return context.getSharedPreferences("farloom_quick_apps", Context.MODE_PRIVATE);
    }

    private static String key(String uuid) {
        if (!FarLoomHistory.validUuid(uuid)) throw new IllegalArgumentException("host ID");
        return "host." + uuid.toLowerCase(Locale.ROOT);
    }

    public static List<NvApp> catalog(Iterable<NvApp> source, Set<Integer> hiddenIds) {
        LinkedHashMap<Integer, NvApp> apps = new LinkedHashMap<>();
        HashSet<Integer> ambiguous = new HashSet<>();
        if (source != null) for (NvApp app : source) {
            if (app == null || !app.isInitialized() || app.getAppId() == 0 || !validName(app.getAppName()) ||
                    hiddenIds.contains(app.getAppId())) continue;
            NvApp old = apps.get(app.getAppId());
            if (old != null && !old.getAppName().equals(app.getAppName())) ambiguous.add(app.getAppId());
            apps.put(app.getAppId(), new NvApp(app.getAppName(), app.getAppId(), app.isHdrSupported()));
        }
        for (int id : ambiguous) apps.remove(id);
        ArrayList<NvApp> sorted = new ArrayList<>(apps.values());
        Collections.sort(sorted, (a, b) -> {
            int names = a.getAppName().compareToIgnoreCase(b.getAppName());
            return names != 0 ? names : Integer.compare(a.getAppId(), b.getAppId());
        });
        return Collections.unmodifiableList(sorted);
    }

    public static NvApp resolve(NvApp selected, Iterable<NvApp> liveApps) {
        if (selected == null || selected.getAppId() == 0 || !validName(selected.getAppName()) || liveApps == null) return null;
        NvApp found = null;
        for (NvApp app : liveApps) {
            if (app == null || app.getAppId() != selected.getAppId()) continue;
            if (!app.isInitialized() || !selected.getAppName().equals(app.getAppName())) return null;
            found = app;
        }
        return found;
    }

    private static List<Pin> storedPins(Context context, String uuid, List<NvApp> apps) {
        synchronized (LOCK) {
            SharedPreferences prefs = store(context);
            String raw = prefs.getString(key(uuid), null);
            if (raw == null) {
                ArrayList<Pin> defaults = new ArrayList<>();
                for (NvApp app : catalog(apps, Collections.emptySet())) {
                    if (defaults.size() == DEFAULT_PINNED) break;
                    defaults.add(new Pin(app.getAppId(), app.getAppName()));
                }
                // An unavailable catalogue is not an explicit empty choice. Bind defaults only
                // after the first real applications arrive, then preserve their identities.
                if (!defaults.isEmpty()) prefs.edit().putString(key(uuid), encodePins(defaults)).apply();
                return Collections.unmodifiableList(defaults);
            }
            if (LEGACY.equals(raw)) {
                prefs.edit().putString(key(uuid), PREFIX).apply();
                return Collections.emptyList();
            }
            List<Pin> pins = decodePins(raw);
            // Legacy ID-only or corrupt selections require an explicit new selection and Save.
            return pins == null ? Collections.emptyList() : pins;
        }
    }

    public static List<Integer> pinnedIds(Context context, String uuid, List<NvApp> apps) {
        ArrayList<Integer> ids = new ArrayList<>();
        for (NvApp app : visible(context, uuid, apps)) ids.add(app.getAppId());
        return Collections.unmodifiableList(ids);
    }

    public static List<NvApp> visible(Context context, String uuid, List<NvApp> apps) {
        ArrayList<NvApp> result = new ArrayList<>();
        for (Pin pin : storedPins(context, uuid, apps)) {
            NvApp live = resolve(new NvApp(pin.name, pin.id, false), apps);
            if (live != null) result.add(live);
        }
        return Collections.unmodifiableList(result);
    }

    public static boolean requiresReview(Context context, String uuid, List<NvApp> apps) {
        synchronized (LOCK) {
            String raw = store(context).getString(key(uuid), null);
            if (raw == null || LEGACY.equals(raw)) return false;
            List<Pin> pins = decodePins(raw);
            if (pins == null) return true;
            for (Pin pin : pins) if (resolve(new NvApp(pin.name, pin.id, false), apps) == null) return true;
            return false;
        }
    }

    /** Saving an empty selection is explicit; it must not restore the default apps next launch. */
    public static void save(Context context, String uuid, List<Integer> chosen, List<NvApp> liveApps) {
        LinkedHashMap<Integer, NvApp> available = new LinkedHashMap<>();
        for (NvApp app : catalog(liveApps, Collections.emptySet())) available.put(app.getAppId(), app);
        ArrayList<Pin> pins = new ArrayList<>();
        HashSet<Integer> seen = new HashSet<>();
        for (Integer id : chosen) {
            if (id == null || !available.containsKey(id) || !seen.add(id)) continue;
            if (pins.size() == MAX_PINNED) break;
            pins.add(new Pin(id, available.get(id).getAppName()));
        }
        synchronized (LOCK) { store(context).edit().putString(key(uuid), encodePins(pins)).apply(); }
    }

    public static void forgetHost(Context context, String uuid) {
        if (!FarLoomHistory.validUuid(uuid)) return;
        synchronized (LOCK) { store(context).edit().remove(key(uuid)).apply(); }
    }

    /** Retained only for tests and explicit detection of the old ID-only representation. */
    @Deprecated public static String encode(List<Integer> ids) {
        StringBuilder value = new StringBuilder(LEGACY);
        for (Integer id : ids) if (id != null && id != 0) value.append(id).append(',');
        return value.toString();
    }

    @Deprecated public static List<Integer> decode(String raw) {
        if (raw == null || raw.length() > 2048 || !raw.startsWith(LEGACY)) return Collections.emptyList();
        ArrayList<Integer> ids = new ArrayList<>();
        for (String value : raw.substring(LEGACY.length()).split(",", MAX_PINNED * 4 + 1)) {
            try {
                int id = Integer.parseInt(value);
                if (id != 0 && !ids.contains(id)) ids.add(id);
                if (ids.size() == MAX_PINNED) break;
            } catch (NumberFormatException ignored) {}
        }
        return Collections.unmodifiableList(ids);
    }

    public static String encodePins(List<Pin> pins) {
        if (pins.size() > MAX_PINNED) throw new IllegalArgumentException("too many quick apps");
        StringBuilder value = new StringBuilder(PREFIX);
        HashSet<Integer> seen = new HashSet<>();
        for (Pin pin : pins) {
            if (pin == null || !seen.add(pin.id)) throw new IllegalArgumentException("duplicate quick app");
            value.append(pin.id).append('\t');
            for (byte b : pin.name.getBytes(StandardCharsets.UTF_8)) {
                value.append(Character.forDigit((b & 0xff) >>> 4, 16)).append(Character.forDigit(b & 15, 16));
            }
            value.append('\n');
        }
        return value.toString();
    }

    /** Null means the selection has no reliable identities and needs explicit review. */
    public static List<Pin> decodePins(String raw) {
        if (raw == null || raw.length() > 65536 || !raw.startsWith(PREFIX)) return null;
        ArrayList<Pin> pins = new ArrayList<>();
        LinkedHashMap<Integer, String> names = new LinkedHashMap<>();
        String[] lines = raw.substring(PREFIX.length()).split("\n", -1);
        if (lines.length > MAX_PINNED * 4 + 1) return null;
        for (int row = 0; row < lines.length; row++) {
            String line = lines[row];
            if (line.isEmpty() && row == lines.length - 1) continue;
            int split = line.indexOf('\t');
            if (split < 1 || line.length() - split - 1 > 4096) return null;
            String encoded = line.substring(split + 1);
            if (encoded.isEmpty() || (encoded.length() & 1) != 0) return null;
            byte[] bytes = new byte[encoded.length() / 2];
            for (int i = 0; i < bytes.length; i++) {
                int high = Character.digit(encoded.charAt(i * 2), 16), low = Character.digit(encoded.charAt(i * 2 + 1), 16);
                if (high < 0 || low < 0) return null;
                bytes[i] = (byte) ((high << 4) | low);
            }
            String name = new String(bytes, StandardCharsets.UTF_8);
            if (!validName(name) || !Arrays.equals(bytes, name.getBytes(StandardCharsets.UTF_8))) return null;
            try {
                int id = Integer.parseInt(line.substring(0, split));
                if (id == 0) return null;
                if (names.containsKey(id)) {
                    if (!names.get(id).equals(name)) return null;
                    continue;
                }
                if (pins.size() == MAX_PINNED) return null;
                names.put(id, name);
                pins.add(new Pin(id, name));
            } catch (IllegalArgumentException invalid) { return null; }
        }
        return Collections.unmodifiableList(pins);
    }
}
