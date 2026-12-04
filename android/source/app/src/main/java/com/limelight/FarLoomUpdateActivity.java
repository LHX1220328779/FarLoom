package com.limelight;

import android.app.Activity;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import com.limelight.ui.FarLoomMotion;
import com.limelight.ui.FarLoomSheet;
import com.limelight.ui.FarLoomUi;
import com.limelight.utils.UiHelper;

public final class FarLoomUpdateActivity extends FarLoomActivity {
    private static final int MATCH = ViewGroup.LayoutParams.MATCH_PARENT;
    private static final int WRAP = ViewGroup.LayoutParams.WRAP_CONTENT;
    private FarLoomUpdater updater;
    private FarLoomUpdater.Result result;
    private TextView status;
    private TextView release;
    private ProgressBar progress;
    private Button action;
    private String loggedStatus;

    public static void open(Activity parent) {
        parent.startActivity(new Intent(parent, FarLoomUpdateActivity.class));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        UiHelper.setLocale(this);
        setTitle(R.string.flu_title);
        FarLoomUi.PageColumn root = new FarLoomUi.PageColumn(this, null);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundResource(R.drawable.fl_workspace);
        ScrollView scroll = new ScrollView(this);
        root.addView(scroll, new LinearLayout.LayoutParams(MATCH, MATCH));
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setPadding(0, dp(8), 0, dp(24));
        scroll.addView(column);
        Button back = new Button(this, null, 0, R.style.FlAction);
        back.setText(R.string.fl_back);
        back.setCompoundDrawablesRelativeWithIntrinsicBounds(R.drawable.fl_ic_back, 0, 0, 0);
        back.setOnClickListener(view -> finish());
        column.addView(back, new LinearLayout.LayoutParams(WRAP, WRAP));
        TextView title = new TextView(this);
        title.setTextAppearance(this, R.style.FlTitle);
        title.setText(R.string.flu_title);
        if (Build.VERSION.SDK_INT >= 28) title.setAccessibilityHeading(true);
        LinearLayout.LayoutParams titleParams = new LinearLayout.LayoutParams(MATCH, WRAP);
        titleParams.topMargin = dp(16);
        titleParams.bottomMargin = dp(16);
        column.addView(title, titleParams);
        LinearLayout group = FarLoomSheet.group(column);
        FarLoomSheet.field(group, R.string.flu_current,
                getString(R.string.flu_current_version, BuildConfig.VERSION_NAME, BuildConfig.VERSION_CODE), false);
        release = new TextView(this);
        release.setTextColor(getResources().getColor(R.color.fl_text));
        release.setPaddingRelative(dp(14), dp(12), dp(14), dp(4));
        release.setVisibility(View.GONE);
        group.addView(release);
        status = new TextView(this);
        status.setText(R.string.flu_checking);
        status.setTextColor(getResources().getColor(R.color.fl_muted));
        status.setTextSize(15);
        status.setPaddingRelative(dp(14), dp(12), dp(14), dp(12));
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        group.addView(status);
        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setMax(100);
        progress.setVisibility(View.GONE);
        group.addView(progress, new LinearLayout.LayoutParams(MATCH, dp(6)));
        action = new Button(this, null, 0, R.style.FlPrimary);
        LinearLayout.LayoutParams buttonParams = new LinearLayout.LayoutParams(MATCH, WRAP);
        buttonParams.topMargin = dp(16);
        column.addView(action, buttonParams);
        action.setText(R.string.flu_title);
        action.setEnabled(false);
        action.setOnClickListener(view -> next());
        setContentView(root);
        FarLoomUi.installPage(this, false);
        FarLoomMotion.controls(column);
        updater = new FarLoomUpdater(this, this::show);
        updater.check();
    }

    private void show(FarLoomUpdater.Result next) {
        result = next;
        if (!next.state.equals(loggedStatus)) {
            loggedStatus = next.state;
            FarLoomEventLog.record("update", next.state);
        }
        status.setText(next.message);
        if (next.candidate != null) {
            release.setText(getString(R.string.flu_release, next.candidate.versionName,
                    android.text.format.Formatter.formatShortFileSize(this, next.candidate.bytes)));
            release.setVisibility(View.VISIBLE);
        } else {
            release.setVisibility(View.GONE);
        }
        boolean downloading = "downloading".equals(next.state);
        progress.setVisibility(downloading ? View.VISIBLE : View.GONE);
        if (downloading && next.totalBytes > 0)
            progress.setProgress((int)(100 * next.downloadedBytes / next.totalBytes));
        updateAction();
    }

    private boolean needsPermission() {
        return "install_permission_required".equals(result.state) && Build.VERSION.SDK_INT >= 26 &&
                !getPackageManager().canRequestPackageInstalls();
    }

    private void updateAction() {
        if (result == null) return;
        boolean busy = "checking".equals(result.state) || "downloading".equals(result.state) ||
                "pending_user_confirmation".equals(result.state);
        action.setEnabled(!busy);
        action.setText(needsPermission() ? R.string.flu_allow_install :
                result.candidate != null && ("available".equals(result.state) ||
                        "install_permission_required".equals(result.state)) ? R.string.flu_install : R.string.flu_title);
    }

    private void next() {
        if (result == null) return;
        if (needsPermission()) {
            updater.requestInstallPermission();
        } else if (result.candidate != null && ("available".equals(result.state) ||
                "install_permission_required".equals(result.state))) {
            updater.downloadAndInstall(result.candidate);
        } else {
            updater.check();
        }
    }

    @Override protected void onResume() {
        super.onResume();
        updateAction();
    }

    @Override protected void onDestroy() {
        if (updater != null) updater.close();
        super.onDestroy();
    }

    private int dp(int value) { return Math.round(value * getResources().getDisplayMetrics().density); }
}
