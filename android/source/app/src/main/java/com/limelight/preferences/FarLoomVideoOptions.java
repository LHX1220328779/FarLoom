package com.limelight.preferences;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.preference.PreferenceManager;
import android.view.Display;

import com.limelight.binding.video.MediaCodecDecoderRenderer;
import com.limelight.binding.video.MediaCodecHelper;

import java.util.Locale;

/** Common video requests shared by persistent settings and the session draft. */
public final class FarLoomVideoOptions {
    public static final int MIN_KBPS = 500, MAX_KBPS = 150000;
    private final Context context;
    private final SharedPreferences prefs;

    public FarLoomVideoOptions(Context context) {
        this.context = context;
        prefs = PreferenceManager.getDefaultSharedPreferences(context);
    }

    public PreferenceConfiguration current() { return PreferenceConfiguration.readPreferences(context); }

    public static String mbps(int bitrate) {
        return bitrate % 1000 == 0 ? Integer.toString(bitrate / 1000) : String.format(Locale.getDefault(), "%.1f", bitrate / 1000.0);
    }

    public FarLoomResolutionChoice resolutionChoice(Display display, int width, int height, int fps,
                                                    PreferenceConfiguration.FormatOption format, boolean hdr, boolean selected) {
        return FarLoomResolutionChoice.classify(fitsDisplay(display, width, height), selected, format, hdr, width, height, fps,
                this::supportsRequestedResolution);
    }

    private boolean supportsRequestedResolution(PreferenceConfiguration.FormatOption format, boolean hdr,
                                                int width, int height, int fps) {
        GlPreferences gl = GlPreferences.readPreferences(context);
        // Tauri can reach settings without the legacy GL cache. Codec size/rate
        // capability is queried directly; absent GL metadata is not a size limit.
        MediaCodecHelper.initialize(context, Build.FINGERPRINT.equals(gl.savedFingerprint) ? gl.glRenderer : "");
        return MediaCodecDecoderRenderer.supportsRequestedResolution(format, hdr, width, height, fps);
    }

    private static boolean fitsDisplay(Display display, int w, int h) {
        if (Build.VERSION.SDK_INT >= 23) {
            for (Display.Mode mode : display.getSupportedModes()) {
                int a=mode.getPhysicalWidth(), b=mode.getPhysicalHeight();
                if (Math.max(a,b) >= w && Math.min(a,b) >= h) return true;
            }
        } else {
            android.graphics.Point size = new android.graphics.Point();
            display.getRealSize(size);
            return Math.max(size.x,size.y) >= w && Math.min(size.x,size.y) >= h;
        }
        return false;
    }

    public boolean offersRate(Display display, int rate, boolean unlocked) {
        if (rate <= 60 || unlocked) return true;
        if (Build.VERSION.SDK_INT >= 23) {
            for (Display.Mode mode : display.getSupportedModes()) if (mode.getRefreshRate() >= rate-2) return true;
        } else {
            for (float hz : display.getSupportedRefreshRates()) if (hz >= rate-2) return true;
        }
        return false;
    }

    public void setFormat(String resolution, int rate) {
        int[] size = FarLoomStoredVideo.parseResolution(resolution);
        FarLoomVideoMode.requireSupported(size[0], size[1]);
        int bitrate = current().bitrate;
        setQuality(size[0], size[1], rate, bitrate);
    }
    void setQuality(int width, int height, int fps, int bitrate) {
        FarLoomVideoMode.requireSupported(width, height);
        prefs.edit().remove(PreferenceConfiguration.LEGACY_RES_FPS_PREF_STRING)
                .putString(PreferenceConfiguration.RESOLUTION_PREF_STRING, width + "x" + height)
                .putString(PreferenceConfiguration.FPS_PREF_STRING, Integer.toString(fps))
                .putInt(PreferenceConfiguration.BITRATE_PREF_STRING, bitrate).apply();
    }



    public void setBitrate(int kbps) {
        if (kbps < MIN_KBPS || kbps > MAX_KBPS) throw new IllegalArgumentException("bitrate");
        prefs.edit().putInt(PreferenceConfiguration.BITRATE_PREF_STRING,kbps).apply();
    }

    public void setStats(boolean enabled) { prefs.edit().putBoolean("checkbox_enable_perf_overlay",enabled).apply(); }

    public void applyStream(FarLoomStreamDraft draft) {
        draft.validate();
        prefs.edit().remove(PreferenceConfiguration.LEGACY_RES_FPS_PREF_STRING)
                .putString(PreferenceConfiguration.RESOLUTION_PREF_STRING, draft.width + "x" + draft.height)
                .putString(PreferenceConfiguration.FPS_PREF_STRING, Integer.toString(draft.fps))
                .putInt(PreferenceConfiguration.BITRATE_PREF_STRING, draft.bitrate)
                .putString("video_format", draft.codec).apply();
    }
}
