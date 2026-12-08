package com.limelight.preferences;

import android.content.Context;
import android.content.SharedPreferences;
import android.preference.PreferenceManager;
import com.limelight.nvstream.StreamConfiguration;
import com.limelight.nvstream.FarLoomVideoContract;
import java.util.Map;

/** Real preference/Apply/builder logic against an in-memory Android preference API.
 * No decoder, JNI, network or device is started. */
public final class FarLoomMinimumResolutionTest {
    private static int checks;
    private static void check(boolean ok, String why) { checks++; if (!ok) throw new AssertionError(why); }
    private static void rejected(Runnable work) {
        try { work.run(); throw new AssertionError("Unsupported resolution was accepted"); }
        catch (IllegalArgumentException expected) { checks++; }
    }
    public static void main(String[] args) {
        Context fresh = new Context();
        PreferenceConfiguration defaults = PreferenceConfiguration.readPreferences(fresh);
        check(defaults.width==1920 && defaults.height==1080 && defaults.fps==60 && defaults.bitrate==10000,
                "new mobile install must change only resolution default");
        StreamConfiguration plain = new StreamConfiguration.Builder().build();
        check(plain.getWidth()==1920 && plain.getHeight()==1080 && plain.getRefreshRate()==60 && plain.getBitrate()==10000,
                "native builder defaults must agree with preference defaults");
        check(FarLoomVideoMode.values().length==3, "only three selectable tiers");

        for (String old : new String[]{"1280x720", "720p", "1920x1200", "not-a-resolution"}) {
            Context context = new Context();
            SharedPreferences prefs = PreferenceManager.getDefaultSharedPreferences(context);
            prefs.edit().putString("list_resolution", old).putString("list_fps", "90")
                    .putInt("seekbar_bitrate_kbps", 18500).putString("native_host_uuid", "keep-identity")
                    .putString("future_option", "keep-unknown").putBoolean("checkbox_small_icon_mode", false).apply();
            Map<String, ?> before = prefs.getAll();
            FarLoomVideoOptions options = new FarLoomVideoOptions(context);
            PreferenceConfiguration saved = options.current();
            check(prefs.getAll().equals(before), "read must not rewrite old preferences");
            rejected(() -> new StreamConfiguration.Builder().setResolution(saved.width, saved.height).build());
            rejected(() -> options.setFormat(old, saved.fps));
            check(prefs.getAll().equals(before), "rejection must preserve the complete preference map");
            for (FarLoomVideoMode mode : FarLoomVideoMode.values()) {
                FarLoomStreamDraft draft = new FarLoomStreamDraft(saved.width,saved.height,saved.fps,saved.bitrate,"auto");
                mode.select(draft);
                check(prefs.getAll().equals(before), "draft selection/cancel must not save");
                options.applyStream(draft);
                PreferenceConfiguration reopened = new FarLoomVideoOptions(context).current();
                check(reopened.width==mode.width && reopened.height==mode.height && reopened.fps==90 && reopened.bitrate==18500,
                        "explicit Apply/reopen preserves independent FPS and bitrate");
                check(prefs.getString("native_host_uuid", "").equals("keep-identity") && prefs.getString("future_option", "").equals("keep-unknown"),
                        "Apply retains identity and unknown preferences");
                StreamConfiguration nativeRequest = new StreamConfiguration.Builder().setResolution(reopened.width,reopened.height)
                        .setRefreshRate(reopened.fps).setBitrate(reopened.bitrate).build();
                check(nativeRequest.getWidth()==mode.width && nativeRequest.getHeight()==mode.height && nativeRequest.getRefreshRate()==90 && nativeRequest.getBitrate()==18500,
                        "builder must carry the exact selected parameters");
                before=prefs.getAll();
            }
        }
        Context legacy = new Context();
        SharedPreferences prefs = PreferenceManager.getDefaultSharedPreferences(legacy);
        prefs.edit().putString("list_resolution_fps", "720p30").putInt("seekbar_bitrate_kbps", 4000)
                .putBoolean("checkbox_small_icon_mode", true).apply();
        Map<String, ?> before = prefs.getAll();
        FarLoomVideoOptions options = new FarLoomVideoOptions(legacy);
        PreferenceConfiguration old = options.current();
        check(old.width==1280 && old.height==720 && old.fps==30 && old.bitrate==4000 && before.equals(prefs.getAll()),
                "combined historical selector remains read-only");
        options.setFormat("1920x1080", old.fps);
        check(!prefs.contains("list_resolution_fps") && options.current().width==1920 && options.current().bitrate==4000,
                "only explicit Apply removes the obsolete combined key");
        rejected(() -> new StreamConfiguration.Builder().enableAdaptiveResolution(true).build());
        check(FarLoomVideoContract.matchesRequestedSize(1920,1080,1920,1080), "exact actual size accepted");
        check(!FarLoomVideoContract.matchesRequestedSize(2560,1440,1920,1080), "negotiated/decoded size mismatch rejected");
        check(!FarLoomVideoContract.matchesRequestedSize(1280,720,1280,720), "old low size cannot validate as actual media");
        check(FarLoomVideoContract.visibleExtent(1088,0,1079,1080)==1080, "codec padding crop does not change visible request");
        System.out.println("FarLoom minimum resolution: " + checks + " checks passed; production preference/builder logic, platform stubs only, no media");
    }
}
