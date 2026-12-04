package com.limelight.preferences;

import com.limelight.FarLoomActivity;
import com.limelight.FarLoomEventLog;

import android.app.AlertDialog;
import android.app.Dialog;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.res.Configuration;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.preference.CheckBoxPreference;
import android.preference.DialogPreference;
import android.preference.ListPreference;
import android.preference.Preference;
import android.preference.PreferenceCategory;
import android.preference.PreferenceFragment;
import android.preference.PreferenceGroup;
import android.preference.PreferenceScreen;
import android.view.Display;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ListView;
import android.graphics.drawable.ColorDrawable;

import com.limelight.LimeLog;
import com.limelight.PcView;
import com.limelight.R;
import com.limelight.utils.UiHelper;


public class StreamSettings extends FarLoomActivity {
    private PreferenceConfiguration previousPrefs;
    private int previousDisplayPixelCount;

    void reloadSettings() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            Display.Mode mode = getWindowManager().getDefaultDisplay().getMode();
            previousDisplayPixelCount = mode.getPhysicalWidth() * mode.getPhysicalHeight();
        }
        getFragmentManager().beginTransaction().replace(
                R.id.stream_settings, new SettingsFragment()
        ).commitAllowingStateLoss();
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        previousPrefs = PreferenceConfiguration.readPreferences(this);

        UiHelper.setLocale(this);

        setContentView(R.layout.activity_stream_settings);
        findViewById(R.id.flAdvancedBack).setOnClickListener(view -> onBackPressed());
        UiHelper.notifyNewRootView(this);
        if (getResources().getBoolean(R.bool.fl_light_system_bars)) {
            View decor = getWindow().getDecorView();
            int flags = decor.getSystemUiVisibility();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) flags |= View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) flags |= View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
            decor.setSystemUiVisibility(flags);
        }
    }

    @Override
    public void onAttachedToWindow() {
        super.onAttachedToWindow();

        reloadSettings();
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            Display.Mode mode = getWindowManager().getDefaultDisplay().getMode();

            // If the display's physical pixel count has changed, we consider that it's a new display
            // and we should reload our settings (which include display-dependent values).
            //
            // NB: We aren't using displayId here because that stays the same (DEFAULT_DISPLAY) when
            // switching between screens on a foldable device.
            if (mode.getPhysicalWidth() * mode.getPhysicalHeight() != previousDisplayPixelCount) {
                reloadSettings();
            }
        }
    }

    @Override
    // NOTE: This will NOT be called on Android 13+ with android:enableOnBackInvokedCallback="true"
    public void onBackPressed() {
        FarLoomEventLog.record("advanced", "back");
        finish();

        // Language changes are handled via configuration changes in Android 13+,
        // so manual activity relaunching is no longer required.
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) {
            PreferenceConfiguration newPrefs = PreferenceConfiguration.readPreferences(this);
            if (!newPrefs.language.equals(previousPrefs.language)) {
                // Restart the PC view to apply UI changes
                Intent intent = new Intent(this, PcView.class);
                intent.setFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK | Intent.FLAG_ACTIVITY_NEW_TASK);
                startActivity(intent, null);
            }
        }
    }

    public static class SettingsFragment extends PreferenceFragment {
        @Override
        public View onCreateView(LayoutInflater inflater, ViewGroup container, Bundle savedInstanceState) {
            View view = super.onCreateView(inflater, container, savedInstanceState);
            UiHelper.applyStatusBarPadding(view);
            ListView rows = view.findViewById(android.R.id.list);
            int gutter = getResources().getDimensionPixelSize(R.dimen.fl_gutter);
            rows.setPaddingRelative(gutter, 0, gutter, gutter);
            rows.setDrawSelectorOnTop(true);
            rows.setDivider(new ColorDrawable(getResources().getColor(R.color.fl_line)));
            rows.setDividerHeight(1);
            return view;
        }

        private void styleRows(PreferenceGroup group) {
            for (int index = 0; index < group.getPreferenceCount(); index++) {
                Preference entry = group.getPreference(index);
                if (entry instanceof PreferenceCategory) {
                    entry.setLayoutResource(R.layout.fl_advanced_group);
                    styleRows((PreferenceCategory) entry);
                } else {
                    entry.setLayoutResource(R.layout.fl_advanced_row);
                }
            }
        }

        private static String control(Preference preference) {
            // Keys originate in the packaged preferences XML, never in an editor.
            String key = preference.getKey();
            return key == null ? "unkeyed" : key;
        }

        private void traceRows(PreferenceGroup group) {
            for (int index = 0; index < group.getPreferenceCount(); index++) {
                Preference entry = group.getPreference(index);
                if (entry instanceof PreferenceGroup) {
                    traceRows((PreferenceGroup) entry);
                    continue;
                }
                Preference.OnPreferenceChangeListener original = entry.getOnPreferenceChangeListener();
                entry.setOnPreferenceChangeListener((preference, value) -> {
                    boolean accepted = original == null || original.onPreferenceChange(preference, value);
                    String choice = value instanceof Boolean ? ((Boolean) value ? "enabled" : "disabled") :
                            preference instanceof ListPreference && value instanceof String ?
                                    "choice_" + ((ListPreference) preference).findIndexOfValue((String) value) :
                                    value instanceof Integer ? "value_" + value : "choice";
                    FarLoomEventLog.record("advanced",
                            preference instanceof CheckBoxPreference ? "toggle" : "apply",
                            "control=" + control(preference) + " " + choice + " " + (accepted ? "accepted" : "rejected"));
                    return accepted;
                });
            }
        }

        @Override
        public boolean onPreferenceTreeClick(PreferenceScreen screen, Preference preference) {
            FarLoomEventLog.record("advanced", preference instanceof DialogPreference || preference.getIntent() != null
                    ? "open" : "row", "control=" + control(preference));
            if (preference instanceof DialogPreference) {
                DialogPreference dialogPreference = (DialogPreference) preference;
                Dialog dialog = dialogPreference.getDialog();
                if (dialog != null) {
                    dialog.setOnCancelListener(ignored ->
                            FarLoomEventLog.record("advanced", "cancel", "control=" + control(preference)));
                    if (dialog instanceof AlertDialog) {
                        View cancel = ((AlertDialog) dialog).getButton(DialogInterface.BUTTON_NEGATIVE);
                        if (cancel != null) cancel.setOnClickListener(view -> {
                            FarLoomEventLog.record("advanced", "cancel", "control=" + control(preference));
                            dialogPreference.onClick(dialog, DialogInterface.BUTTON_NEGATIVE);
                            dialog.dismiss();
                        });
                    }
                }
            }
            return super.onPreferenceTreeClick(screen, preference);
        }

        @Override
        public void onCreate(Bundle savedInstanceState) {
            super.onCreate(savedInstanceState);

            addPreferencesFromResource(R.xml.preferences);
            PreferenceScreen screen = getPreferenceScreen();
            styleRows(screen);

            // Hide remote desktop mouse mode on pre-Oreo (which doesn't have pointer capture)
            // and NVIDIA SHIELD devices (which support raw mouse input in pointer capture mode)
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O ||
                    getActivity().getPackageManager().hasSystemFeature("com.nvidia.feature.shield")) {
                PreferenceCategory category =
                        (PreferenceCategory) findPreference("category_input_settings");
                category.removePreference(findPreference("checkbox_absolute_mouse_mode"));
            }

            // Remove PiP mode on devices pre-Oreo, where the feature is not available (some low RAM devices),
            // and on Fire OS where it violates the Amazon App Store guidelines for some reason.
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O ||
                    !getActivity().getPackageManager().hasSystemFeature("android.software.picture_in_picture") ||
                    getActivity().getPackageManager().hasSystemFeature("com.amazon.software.fireos")) {
                PreferenceCategory category =
                        (PreferenceCategory) findPreference("category_ui_settings");
                category.removePreference(findPreference("checkbox_enable_pip"));
            }

            // Fire TV apps are not allowed to use WebViews or browsers, so hide the Help category
            /*if (getActivity().getPackageManager().hasSystemFeature("amazon.hardware.fire_tv")) {
                PreferenceCategory category =
                        (PreferenceCategory) findPreference("category_help");
                screen.removePreference(category);
            }*/
            Display display = getActivity().getWindowManager().getDefaultDisplay();
            // Android L introduces the drop duplicate behavior of releaseOutputBuffer()
            // that the unlock FPS option relies on to not massively increase latency.
            findPreference(PreferenceConfiguration.UNLOCK_FPS_STRING).setOnPreferenceChangeListener(new Preference.OnPreferenceChangeListener() {
                @Override
                public boolean onPreferenceChange(Preference preference, Object newValue) {
                    // HACK: We need to let the preference change succeed before reinitializing to ensure
                    // it's reflected in the new layout.
                    final Handler h = new Handler();
                    h.postDelayed(new Runnable() {
                        @Override
                        public void run() {
                            // Ensure the activity is still open when this timeout expires
                            StreamSettings settingsActivity = (StreamSettings) SettingsFragment.this.getActivity();
                            if (settingsActivity != null) {
                                settingsActivity.reloadSettings();
                            }
                        }
                    }, 500);

                    // Allow the original preference change to take place
                    return true;
                }
            });

            // Remove HDR preference for devices below Nougat
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N) {
                LimeLog.info("Excluding HDR toggle based on OS");
                PreferenceCategory category =
                        (PreferenceCategory) findPreference("category_advanced_settings");
                category.removePreference(findPreference("checkbox_enable_hdr"));
            }
            else {
                Display.HdrCapabilities hdrCaps = display.getHdrCapabilities();

                // We must now ensure our display is compatible with HDR10
                boolean foundHdr10 = false;
                if (hdrCaps != null) {
                    // getHdrCapabilities() returns null on Lenovo Lenovo Mirage Solo (vega), Android 8.0
                    for (int hdrType : hdrCaps.getSupportedHdrTypes()) {
                        if (hdrType == Display.HdrCapabilities.HDR_TYPE_HDR10) {
                            foundHdr10 = true;
                            break;
                        }
                    }
                }

                if (!foundHdr10) {
                    LimeLog.info("Excluding HDR toggle based on display capabilities");
                    PreferenceCategory category =
                            (PreferenceCategory) findPreference("category_advanced_settings");
                    category.removePreference(findPreference("checkbox_enable_hdr"));
                }
                else if (PreferenceConfiguration.isShieldAtvFirmwareWithBrokenHdr()) {
                    LimeLog.info("Disabling HDR toggle on old broken SHIELD TV firmware");
                    PreferenceCategory category =
                            (PreferenceCategory) findPreference("category_advanced_settings");
                    CheckBoxPreference hdrPref = (CheckBoxPreference) category.findPreference("checkbox_enable_hdr");
                    hdrPref.setEnabled(false);
                    hdrPref.setChecked(false);
                    hdrPref.setSummary("Update the firmware on your NVIDIA SHIELD Android TV to enable HDR");
                }
            }

            String[] keys = {"fl_video_resolution", "fl_video_fps", "fl_video_bitrate"};
            String[] pages = {"RESOLUTION", "FPS", "BITRATE"};
            for (int i = 0; i < keys.length; i++) {
                findPreference(keys[i]).setIntent(new Intent(getActivity(), com.limelight.FarLoomPreferences.class)
                        .putExtra("flp.page", pages[i]));
            }
            // Install after the FPS listener so its reload behavior is preserved.
            traceRows(screen);
        }

        @Override
        public void onResume() {
            super.onResume();
            PreferenceConfiguration config = PreferenceConfiguration.readPreferences(getActivity());
            findPreference("fl_video_resolution").setSummary(FarLoomVideoMode.nameOf(config.width, config.height));
            findPreference("fl_video_fps").setSummary(config.fps + " fps");
            findPreference("fl_video_bitrate").setSummary(FarLoomVideoOptions.mbps(config.bitrate) + " Mbps");
        }
    }
}
