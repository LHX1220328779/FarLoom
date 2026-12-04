package com.limelight.preferences;

import android.app.Activity;
import android.view.Display;

import com.limelight.R;

import org.json.JSONArray;
import org.json.JSONObject;

import static com.limelight.ui.FarLoomWorkbench.integer;
import static com.limelight.ui.FarLoomWorkbench.json;
import static com.limelight.ui.FarLoomWorkbench.put;

/** Adapts the current native video preferences to one explicitly applied editing session. */
public final class FarLoomWorkbenchVideo {
    private final Activity activity;
    private final FarLoomVideoOptions options;
    private PreferenceConfiguration original;
    private JSONObject choices;
    private String error = "";

    public FarLoomWorkbenchVideo(Activity activity) {
        this.activity = activity;
        options = new FarLoomVideoOptions(activity);
    }

    public void state(JSONObject payload) {
        PreferenceConfiguration current = options.current();
        put(payload, "quality", json("width", current.width, "height", current.height, "fps", current.fps, "bitrateKbps", current.bitrate));
        if (choices != null) put(payload, "qualityChoices", choices);
        put(payload, "stats", current.enablePerfOverlay);
        put(payload, "trackpad", current.touchscreenTrackpad);
        if (!error.isEmpty()) put(payload, "error", error);
    }

    public boolean handle(JSONObject frame) {
        switch (frame.optString("action")) {
            case "quality.begin": begin(); return true;
            case "quality.cancel": cancel(); return true;
            case "quality.preview": return preview(frame.optJSONObject("draft"));
            case "quality.apply": return apply(frame.optJSONObject("draft"));
            case "stats.set":
                if (!(frame.opt("value") instanceof Boolean)) return false;
                options.setStats(frame.optBoolean("value"));
                return true;
            case "input.set":
                if (!(frame.opt("value") instanceof Boolean)) return false;
                PreferenceConfiguration.saveTouchscreenTrackpad(activity, frame.optBoolean("value"));
                return true;
            default: return false;
        }
    }

    private void begin() {
        error = "";
        original = options.current();
        refreshChoices(original.fps);
    }

    private void refreshChoices(int fps) {
        Display display = activity.getWindowManager().getDefaultDisplay();
        JSONArray resolutions = new JSONArray(), rates = new JSONArray(), bitrates = new JSONArray();
        boolean knownMode = false, knownRate = false, knownBitrate = false;
        for (FarLoomVideoMode mode : FarLoomVideoMode.values()) {
            boolean selected = mode.width == original.width && mode.height == original.height;
            knownMode |= selected;
            boolean available = resolutionAvailable(display, mode.width, mode.height, fps);
            resolutions.put(json("value", mode.width + "x" + mode.height, "label", mode.title,
                    "note", mode.width + " × " + mode.height + (available ? "" : " · " + activity.getString(R.string.flp_resolution_unavailable)), "disabled", !available));
        }
        if (!knownMode) {
            JSONObject saved = legacy(original.width + "x" + original.height, original.width + " × " + original.height);
            put(saved, "disabled", !resolutionAvailable(display, original.width, original.height, fps));
            resolutions.put(saved);
        }
        for (int rate : FarLoomVideoMode.rates()) {
            knownRate |= rate == original.fps;
            boolean available = rateAvailable(display, rate);
            rates.put(json("value", String.valueOf(rate), "label", rate + " fps", "disabled", !available,
                    "note", available ? "" : activity.getString(R.string.flp_rate_unavailable)));
        }
        if (!knownRate) rates.put(legacy(String.valueOf(original.fps), original.fps + " fps"));
        for (int bitrate : FarLoomVideoMode.bitrates()) {
            knownBitrate |= bitrate == original.bitrate;
            bitrates.put(json("value", String.valueOf(bitrate), "label", FarLoomVideoOptions.mbps(bitrate) + " Mbps"));
        }
        if (!knownBitrate) bitrates.put(legacy(String.valueOf(original.bitrate), FarLoomVideoOptions.mbps(original.bitrate) + " Mbps"));
        choices = json("resolution", resolutions, "fps", rates, "bitrate", bitrates);
    }

    private JSONObject legacy(String value, String label) { return json("value", value, "label", label + "（历史）"); }

    private boolean resolutionAvailable(Display display, int width, int height, int fps) {
        boolean savedResolution = width == original.width && height == original.height;
        if (!savedResolution && FarLoomVideoMode.match(width, height) == null) return false;
        return options.resolutionChoice(display, width, height, fps, original.videoFormat, original.enableHdr,
                savedResolution && fps == original.fps)
                != FarLoomResolutionChoice.UNAVAILABLE;
    }

    private boolean rateAvailable(Display display, int fps) {
        return fps == original.fps || contains(FarLoomVideoMode.rates(), fps) && options.offersRate(display, fps, original.unlockFps);
    }

    private boolean currentEdit() {
        if (original == null) return fail("画质修改已关闭。请重新打开画质设置。");
        PreferenceConfiguration actual = options.current();
        if (original.width != actual.width || original.height != actual.height || original.fps != actual.fps ||
                original.bitrate != actual.bitrate || original.videoFormat != actual.videoFormat ||
                original.enableHdr != actual.enableHdr || original.unlockFps != actual.unlockFps) {
            return fail("画质已在其他页面更改。请关闭后重新打开。");
        }
        return true;
    }

    private boolean preview(JSONObject draft) {
        if (!currentEdit()) return false;
        int fps = draft == null ? -1 : integer(draft, "fps");
        if (!rateAvailable(activity.getWindowManager().getDefaultDisplay(), fps)) {
            return fail("此帧率当前不可用。请选择可用帧率后重试。");
        }
        error = "";
        refreshChoices(fps);
        return true;
    }

    private boolean apply(JSONObject draft) {
        if (!currentEdit()) return false;
        if (draft == null) return fail("画质选项不完整。请重新打开画质设置。");
        int width = integer(draft, "width"), height = integer(draft, "height"), fps = integer(draft, "fps"), bitrate = integer(draft, "bitrateKbps");
        Display display = activity.getWindowManager().getDefaultDisplay();
        if (!rateAvailable(display, fps)) return fail("此帧率当前不可用。请选择可用帧率后重试。");
        if (!resolutionAvailable(display, width, height, fps)) {
            return fail("此分辨率与帧率组合当前不可用。请选择可用分辨率，或降低帧率后重试。");
        }
        if (bitrate != original.bitrate && !contains(FarLoomVideoMode.bitrates(), bitrate)) {
            return fail("此码率不在可用选项中。请选择码率后重试。");
        }
        if (width != original.width || height != original.height || fps != original.fps || bitrate != original.bitrate) {
            options.setQuality(width, height, fps, bitrate);
        }
        cancel();
        return true;
    }

    private boolean fail(String message) { error = message; return false; }

    private static boolean contains(int[] options, int value) {
        for (int option : options) if (option == value) return true;
        return false;
    }

    private void cancel() { original = null; choices = null; error = ""; }
}
