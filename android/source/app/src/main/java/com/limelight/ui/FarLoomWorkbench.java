package com.limelight.ui;

import android.app.Activity;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.os.Build;
import android.provider.Settings;
import android.view.ViewGroup;
import android.view.WindowInsetsController;
import android.webkit.JavascriptInterface;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import com.limelight.FarLoomEventLog;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.Collections;
import java.util.function.Function;
import java.util.function.Supplier;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Runs only the immutable APK workbench asset. No page can navigate the bridge to another origin. */
public final class FarLoomWorkbench {
    public interface Container {
        WebView workbenchSurface();
        void whenSurfaceReady(Runnable action);
    }
    private static final String ENTRY = "https://workbench.farloom.invalid/index.html";
    private static final String BRIDGE = "FarLoomWorkbench";
    private static final int LIGHT = 0xfff2f2f7, DARK = 0xff161618;
    private static final Pattern CHROMIUM = Pattern.compile("\\bChrome/(\\d+)");
    private final Activity activity;
    private final WebView view;
    private final Supplier<JSONObject> snapshot;
    private final Function<JSONObject, Boolean> command;
    private final SharedPreferences prefs;
    private boolean ready, disposed;
    private String lastSnapshot;

    private FarLoomWorkbench(Activity activity, WebView view, Supplier<JSONObject> snapshot, Function<JSONObject, Boolean> command) {
        this.activity = activity;
        this.view = view;
        this.snapshot = snapshot;
        this.command = command;
        prefs = activity.getSharedPreferences("farloom-workbench-appearance", Activity.MODE_PRIVATE);
    }

    public static FarLoomWorkbench mount(Activity activity, boolean keyboard, Supplier<JSONObject> snapshot,
                                         Function<JSONObject, Boolean> command) {
        if (activity instanceof Container) {
            WebView surface = ((Container)activity).workbenchSurface();
            FarLoomWorkbench workbench = new FarLoomWorkbench(activity, surface, snapshot, command);
            surface.addJavascriptInterface(workbench.new Port(), BRIDGE);
            FarLoomUi.installPage(activity, keyboard);
            workbench.applyBars();
            return workbench;
        }
        final byte[] html;
        try (InputStream input = activity.getAssets().open("workbench/index.html")) {
            ByteArrayOutputStream buffer = new ByteArrayOutputStream();
            byte[] chunk = new byte[8192];
            for (int bytes; (bytes = input.read(chunk)) != -1; ) buffer.write(chunk, 0, bytes);
            html = buffer.toByteArray();
        } catch (IOException absent) { return null; }

        final WebView view;
        try { view = new WebView(activity); }
        catch (RuntimeException unavailable) { return null; }
        WebSettings settings = view.getSettings();
        Matcher engine = CHROMIUM.matcher(settings.getUserAgentString());
        if (!engine.find() || Integer.parseInt(engine.group(1)) < 105) { view.destroy(); return null; }
        settings.setJavaScriptEnabled(true);
        settings.setBlockNetworkLoads(true);
        settings.setDomStorageEnabled(false);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        settings.setJavaScriptCanOpenWindowsAutomatically(false);
        settings.setSupportMultipleWindows(false);
        settings.setTextZoom(100);
        if (Build.VERSION.SDK_INT >= 29) settings.setForceDark(WebSettings.FORCE_DARK_OFF);
        view.setOverScrollMode(WebView.OVER_SCROLL_NEVER);
        view.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView webView, WebResourceRequest request) { return true; }
            @Override public boolean shouldOverrideUrlLoading(WebView webView, String url) { return true; }
            @Override public WebResourceResponse shouldInterceptRequest(WebView webView, WebResourceRequest request) {
                if (request.isForMainFrame() && "GET".equals(request.getMethod()) && ENTRY.equals(request.getUrl().toString())) {
                    return new WebResourceResponse("text/html", "UTF-8", new ByteArrayInputStream(html));
                }
                return new WebResourceResponse("text/plain", "UTF-8", 403, "Forbidden", Collections.emptyMap(),
                        new ByteArrayInputStream(new byte[0]));
            }
        });

        FarLoomWorkbench workbench = new FarLoomWorkbench(activity, view, snapshot, command);
        view.addJavascriptInterface(workbench.new Port(), BRIDGE);
        activity.setContentView(view);
        FarLoomUi.installPage(activity, keyboard);
        workbench.applyBars();
        view.loadUrl(ENTRY);
        return workbench;
    }

    public final class Port {
        @JavascriptInterface public void postMessage(String raw) {
            if (raw == null || raw.length() > 4096) return;
            activity.runOnUiThread(() -> receive(raw));
        }

        @JavascriptInterface public void logEvent(String event) {
            switch (event) {
                case "activate": case "field.edit": case "form.submit":
                case "composition.start": case "composition.end":
                case "tab.devices": case "tab.settings":
                case "input.open": case "input.close": case "appearance.open": case "appearance.close":
                case "quality.resolution": case "quality.fps": case "quality.bitrate":
                case "quality.host_audio": case "quality.dimension_back":
                    FarLoomEventLog.record("workbench.ui", event);
                    break;
                default: break;
            }
        }
    }

    private static String commandLabel(String action) {
        switch (action) {
            case "ready": case "back.root": case "add.open": case "help": case "history":
            case "device.select": case "device.menu": case "device.primary": case "device.details":
            case "device.add": case "device.apps": case "apps.pinned": case "apps.refresh":
            case "apps.launch": case "apps.menu": case "advanced.open": case "update.open":
            case "quality.begin": case "quality.preview": case "quality.apply": case "quality.cancel":
            case "input.set": case "stats.set": case "appearance.set":
                return action;
            default: return "unknown";
        }
    }

    private void receive(String raw) {
        if (disposed || activity.isFinishing() || activity.isDestroyed() || !atEntry()) return;
        try {
            JSONObject frame = new JSONObject(raw);
            int id = integer(frame, "id");
            if (id < 1) return;
            String action = frame.getString("action");
            if (!ready && !"ready".equals(action)) return;
            boolean trace = FarLoomEventLog.enabled();
            String label = trace ? commandLabel(action) : null;
            if (trace) FarLoomEventLog.record("workbench", label, "request=" + id + " state=received");
            boolean ok;
            switch (action) {
                case "ready": ready = true; ok = true; break;
                case "appearance.set": ok = setAppearance(frame.optJSONObject("prefs")); break;
                default: ok = command.apply(frame);
            }
            if (trace) FarLoomEventLog.record("workbench", label, "request=" + id + " state=" + (ok ? "accepted" : "rejected"));
            publish(id, ok);
        } catch (JSONException ignored) {
            FarLoomEventLog.record("workbench", "message.invalid", "state=rejected");
        }
    }

    public void publish() { publish(0, true); }
    private boolean atEntry() {
        if (!(activity instanceof Container)) return ENTRY.equals(view.getUrl());
        android.net.Uri uri = android.net.Uri.parse(view.getUrl() == null ? "" : view.getUrl());
        return "https".equals(uri.getScheme()) && "tauri.localhost".equals(uri.getHost()) &&
                uri.getPort() == -1 && ("/".equals(uri.getPath()) || "/index.html".equals(uri.getPath()));
    }

    private void publish(int id, boolean ok) {
        if (!ready || disposed || activity.isFinishing() || !atEntry()) return;
        JSONObject state = snapshot.get();
        Configuration config = activity.getResources().getConfiguration();
        boolean reduce = Settings.Global.getFloat(activity.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1) == 0;
        put(state, "appearance", json("theme", theme(), "solid", prefs.getBoolean("solid", false),
                "reduceMotion", prefs.getBoolean("reduceMotion", false), "contrast", prefs.getBoolean("contrast", false)));
        put(state, "darkSystem", darkSystem());
        put(state, "reduceSystem", reduce);
        put(state, "fontScale", config.fontScale);
        put(state, "eventLog", FarLoomEventLog.enabled());
        String current = state.toString();
        if (id == 0 && current.equals(lastSnapshot)) return;
        lastSnapshot = current;
        JSONObject update = json("state", state);
        if (id != 0) { put(update, "id", id); put(update, "ok", ok); }
        view.evaluateJavascript("window.farloomReceive?.(" + update + ");", null);
    }

    private static boolean validTheme(String mode) { return "system".equals(mode) || "dark".equals(mode) || "light".equals(mode); }
    private String theme() {
        String mode = prefs.getString("theme", "system");
        return validTheme(mode) ? mode : "system";
    }
    private boolean darkSystem() {
        return (activity.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES;
    }
    private boolean setAppearance(JSONObject next) {
        if (next == null || !validTheme(next.optString("theme"))) return false;
        SharedPreferences.Editor edit = prefs.edit().putString("theme", next.optString("theme"));
        for (String key : new String[]{"solid", "reduceMotion", "contrast"}) {
            Object value = next.opt(key);
            if (!(value instanceof Boolean)) return false;
            edit.putBoolean(key, (Boolean) value);
        }
        edit.apply();
        applyBars();
        return true;
    }

    public void applyBars() {
        String mode = theme();
        boolean dark = "system".equals(mode) ? darkSystem() : "dark".equals(mode);
        view.setBackgroundColor(dark ? DARK : LIGHT);
        activity.getWindow().setStatusBarColor(dark || Build.VERSION.SDK_INT < 23 ? DARK : LIGHT);
        activity.getWindow().setNavigationBarColor(dark || Build.VERSION.SDK_INT < 26 ? DARK : LIGHT);
        if (Build.VERSION.SDK_INT >= 30) {
            int mask = WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS | WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS;
            WindowInsetsController controller = activity.getWindow().getInsetsController();
            if (controller != null) controller.setSystemBarsAppearance(dark ? 0 : mask, mask);
        } else {
            int mask = (Build.VERSION.SDK_INT >= 23 ? WebView.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR : 0) |
                    (Build.VERSION.SDK_INT >= 26 ? WebView.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR : 0);
            android.view.View decor = activity.getWindow().getDecorView();
            decor.setSystemUiVisibility((decor.getSystemUiVisibility() & ~mask) | (dark ? 0 : mask));
        }
    }

    public void pause() { if (!disposed) view.onPause(); }

    public void resume() {
        if (disposed) return;
        view.onResume();
        applyBars();
        publish();
    }

    public boolean back() {
        if (!ready || disposed) return false;
        FarLoomEventLog.record("workbench", "back");
        view.evaluateJavascript("window.farloomBack?.();", null);
        return true;
    }

    public void close() {
        disposed = true;
        view.removeJavascriptInterface(BRIDGE);
        if (view.getParent() instanceof ViewGroup) ((ViewGroup) view.getParent()).removeView(view);
        if (!(activity instanceof Container)) view.destroy();
    }

    public static JSONObject json(Object... pairs) {
        JSONObject result = new JSONObject();
        for (int i = 0; i < pairs.length; i += 2) put(result, (String) pairs[i], pairs[i + 1]);
        return result;
    }

    public static void put(JSONObject target, String key, Object value) {
        try { target.put(key, value); }
        catch (JSONException impossible) { throw new IllegalArgumentException("Invalid workbench state: " + key, impossible); }
    }

    public static int integer(JSONObject object, String key) {
        Object value = object.opt(key);
        return value instanceof Integer ? (Integer) value : -1;
    }
}
