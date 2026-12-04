package com.limelight.ui;

import android.app.Activity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.Toast;

import com.limelight.FarLoomEventLog;
import com.limelight.R;
import com.limelight.preferences.FarLoomVideoMode;
import com.limelight.preferences.FarLoomResolutionChoice;
import com.limelight.preferences.FarLoomStreamDraft;
import com.limelight.preferences.FarLoomVideoOptions;
import com.limelight.preferences.PreferenceConfiguration;

/** Session quality edits share the native preferences and apply through an explicit safe resume. */
public final class FarLoomSessionQuality {
    public interface Apply { void request(FarLoomStreamDraft draft); }
    private final Activity activity;
    private final FarLoomSheet sheet;
    private final FarLoomVideoOptions options;
    private final PreferenceConfiguration config;
    private final FarLoomStreamDraft draft;
    private final boolean hevc, av1;
    private final Apply apply;
    private int expanded = View.NO_ID;
    private LinearLayout inline;

    public FarLoomSessionQuality(Activity activity, FarLoomSheet sheet, boolean hevc, boolean av1, Apply apply) {
        this.activity = activity; this.sheet = sheet; this.hevc = hevc; this.av1 = av1; this.apply = apply;
        options = new FarLoomVideoOptions(activity);
        config = options.current();
        draft = new FarLoomStreamDraft(config.width, config.height, config.fps, config.bitrate, config.videoFormat.preferenceValue());
    }

    public void renderInline(LinearLayout column) {
        inline = new LinearLayout(column.getContext());
        inline.setOrientation(LinearLayout.VERTICAL);
        column.addView(inline);
        refreshInline(View.NO_ID);
    }

    private void refreshInline(int focusId) {
        inline.removeAllViews();
        render(inline);
        if (focusId != View.NO_ID) inline.findViewById(focusId).requestFocus();
    }

    private void expand(View source, String section) {
        int id = source.getId();
        expanded = id == expanded ? View.NO_ID : id;
        FarLoomEventLog.record("stream", "quality_expand", expanded == View.NO_ID ? "collapsed" : section);
        refreshInline(source.hasFocus() ? id : View.NO_ID);
    }

    private void selected(View source) {
        FarLoomEventLog.record("stream", "quality_selected",
                "width=" + draft.width + " height=" + draft.height + " fps=" + draft.fps
                        + " bitrate_kbps=" + draft.bitrate + " codec=" + draft.codec);
        int focusId = source.hasFocus() ? expanded : View.NO_ID;
        expanded = View.NO_ID;
        refreshInline(focusId);
    }

    private void render(LinearLayout column) {
        FarLoomSheet.section(column, R.string.fls_quality_section);
        LinearLayout group = FarLoomSheet.group(column);
        LinearLayout video = presetRow(group);
        option(video, R.id.flsResolution, R.string.flp_resolution,
                FarLoomVideoMode.nameOf(draft.width, draft.height), "resolution");
        option(video, R.id.flsFps, R.string.flp_fps, draft.fps + " fps", "fps");
        if (expanded == R.id.flsResolution) resolutions(group);
        if (expanded == R.id.flsFps) rates(group);
        LinearLayout encoding = presetRow(group);
        option(encoding, R.id.flsBitrate, R.string.flp_bitrate, mbps(draft.bitrate) + " Mbps", "bitrate");
        option(encoding, R.id.flsCodec, R.string.fls_codec, codecName(draft.codec), "codec");
        if (expanded == R.id.flsBitrate) bitrate(group);
        if (expanded == R.id.flsCodec) codecs(group);
        Button applyButton = FarLoomSheet.primary(column, R.id.flsApplyQuality, R.string.fls_apply_quality, false,
                v -> sheet.push(R.string.fls_apply_quality, R.string.fl_panel_cancel, confirm -> {
                    FarLoomSheet.field(FarLoomSheet.group(confirm), R.string.fls_quality_section,
                            FarLoomVideoMode.nameOf(draft.width, draft.height) + " · " +
                            draft.fps + " fps · " + mbps(draft.bitrate) + " Mbps · " + codecName(draft.codec), false);
                    FarLoomSheet.body(confirm, R.string.fls_quality_resume);
                    FarLoomSheet.primary(confirm, R.id.flsConfirmQuality, R.string.fls_apply_resume, false, button -> {
                        if (!available(draft.width, draft.height) ||
                                (draft.fps != config.fps && !options.offersRate(activity.getWindowManager().getDefaultDisplay(),
                                        draft.fps, config.unlockFps))) {
                            Toast.makeText(activity, R.string.fls_quality_unavailable, Toast.LENGTH_LONG).show();
                            return;
                        }
                        button.setEnabled(false); draft.validate(); apply.request(draft);
                    });
                    FarLoomSheet.action(FarLoomSheet.group(confirm), R.id.flsCancelQuality, R.string.fl_panel_cancel,
                            false, false, button -> sheet.goBack());
                }));
        applyButton.setEnabled(draft.width != config.width || draft.height != config.height ||
                draft.fps != config.fps || draft.bitrate != config.bitrate ||
                !draft.codec.equals(config.videoFormat.preferenceValue()));
    }

    private boolean available(int width, int height) {
        boolean original = width == config.width && height == config.height &&
                draft.fps == config.fps && draft.codec.equals(config.videoFormat.preferenceValue());
        return options.resolutionChoice(activity.getWindowManager().getDefaultDisplay(), width, height,
                draft.fps, PreferenceConfiguration.FormatOption.fromPreferenceValue(draft.codec),
                config.enableHdr, original) != FarLoomResolutionChoice.UNAVAILABLE;
    }

    private LinearLayout presetRow(LinearLayout group) {
        LinearLayout row = new FarLoomAdaptiveRow(group.getContext());
        group.addView(row, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        return row;
    }

    private void option(LinearLayout row, int id, int label, String value, String key) {
        LinearLayout cell = new LinearLayout(row.getContext());
        cell.setOrientation(LinearLayout.VERTICAL);
        row.addView(cell, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1));
        boolean open = id == expanded;
        Button button = FarLoomSheet.action(cell, id, label, 0, open ? R.drawable.fl_session_collapse
                : R.drawable.fl_session_expand, false, v -> expand(v, key));
        FarLoomSheet.summary(button, activity.getText(label), value);
        if (android.os.Build.VERSION.SDK_INT >= 30)
            button.setStateDescription(activity.getText(open ? R.string.fls_expanded : R.string.fls_collapsed));
    }

    private Button choice(LinearLayout group, String label, boolean selected, View.OnClickListener action) {
        Button button = FarLoomSheet.action(group, View.NO_ID, R.string.fl_done, false, false, action);
        button.setText(label);
        FarLoomSheet.markChoice(button, selected);
        return button;
    }

    private LinearLayout optionsGroup(LinearLayout parent) {
        LinearLayout group = new LinearLayout(parent.getContext());
        group.setOrientation(LinearLayout.VERTICAL);
        group.setBackgroundResource(R.color.fl_sheet);
        group.setPaddingRelative(Math.round(activity.getResources().getDisplayMetrics().density * 12), 0, 0, 0);
        parent.addView(group, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));
        return group;
    }

    private void resolutions(LinearLayout column) {
        LinearLayout group = optionsGroup(column);
        boolean included = false;
        for (FarLoomVideoMode mode : FarLoomVideoMode.values()) {
            int width = mode.width, height = mode.height;
            boolean selected = width == draft.width && height == draft.height;
            included |= selected;
            boolean enabled = available(width, height);
            Button button = choice(group, mode.title, selected,
                    v -> { mode.select(draft); selected(v); });
            FarLoomSheet.summary(button, mode.title, width + " × " + height +
                    (enabled ? "" : " · " + activity.getString(R.string.flp_resolution_unavailable)));
            button.setEnabled(enabled);
        }
        if (!included) FarLoomSheet.body(group, activity.getString(R.string.flp_saved_value, draft.width + " × " + draft.height));
    }

    private void rates(LinearLayout column) {
        LinearLayout group = optionsGroup(column);
        boolean included = false;
        for (int fps : FarLoomVideoMode.rates()) {
            boolean selected = fps == draft.fps;
            boolean enabled = selected || options.offersRate(activity.getWindowManager().getDefaultDisplay(), fps, config.unlockFps);
            included |= selected;
            Button button = choice(group, fps + " fps" + (enabled ? "" : "\n" + activity.getString(R.string.flp_rate_unavailable)),
                    selected, v -> { draft.fps = fps; selected(v); });
            button.setEnabled(enabled);
        }
        if (!included) FarLoomSheet.body(group, activity.getString(R.string.flp_saved_value, draft.fps + " fps"));
    }

    private void codecs(LinearLayout column) {
        LinearLayout group = optionsGroup(column);
        String[] values = {"auto", "neverh265", "forceh265", "forceav1"};
        for (String value : values) {
            if ("forceh265".equals(value) && !hevc && !value.equals(draft.codec)) continue;
            if ("forceav1".equals(value) && !av1 && !value.equals(draft.codec)) continue;
            choice(group, codecName(value), value.equals(draft.codec), v -> { draft.codec = value; selected(v); });
        }
    }

    private void bitrate(LinearLayout column) {
        LinearLayout group = optionsGroup(column);
        int[] bitrates = FarLoomVideoMode.bitrates();
        boolean included = false;
        for (int kbps : bitrates) {
            included |= draft.bitrate == kbps;
            choice(group, mbps(kbps) + " Mbps", draft.bitrate == kbps,
                    v -> { draft.bitrate = kbps; selected(v); });
        }
        if (!included) FarLoomSheet.body(group, activity.getString(R.string.flp_saved_value, mbps(draft.bitrate) + " Mbps"));
    }

    private String codecName(String value) {
        return "forceh265".equals(value) ? "HEVC" : "forceav1".equals(value) ? "AV1"
                : "neverh265".equals(value) ? "H.264" : activity.getString(R.string.fls_auto);
    }

    private String mbps(int kbps) { return FarLoomVideoOptions.mbps(kbps); }
}
