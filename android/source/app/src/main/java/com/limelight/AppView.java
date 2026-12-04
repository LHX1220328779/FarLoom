package com.limelight;

import java.io.IOException;
import java.io.StringReader;
import java.util.HashSet;
import java.util.List;

import com.limelight.computers.ComputerManagerListener;
import com.limelight.computers.ComputerManagerService;
import com.limelight.grid.AppGridAdapter;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvApp;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.http.PairingManager;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.ui.AdapterFragment;
import com.limelight.ui.AdapterFragmentCallbacks;
import com.limelight.ui.FarLoomRecent;
import com.limelight.ui.FarLoomUi;
import com.limelight.utils.CacheHelper;
import com.limelight.utils.Dialog;
import com.limelight.utils.ServerHelper;
import com.limelight.utils.ShortcutHelper;
import com.limelight.utils.SpinnerDialog;
import com.limelight.utils.UiHelper;

import android.app.Activity;
import android.app.Service;
import android.content.ComponentName;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.drawable.BitmapDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.view.ContextMenu;
import android.view.Menu;
import android.view.MenuItem;
import android.view.View;
import android.view.ContextMenu.ContextMenuInfo;
import android.widget.AbsListView;
import android.widget.AdapterView;
import android.widget.AdapterView.OnItemClickListener;
import android.widget.ImageView;
import android.widget.TextView;
import android.widget.Toast;
import android.widget.AdapterView.AdapterContextMenuInfo;

import org.xmlpull.v1.XmlPullParserException;

public class AppView extends FarLoomActivity implements AdapterFragmentCallbacks {
    private AppGridAdapter appGridAdapter;
    private String uuidString;
    private String connectionEpoch;
    private ShortcutHelper shortcutHelper;

    private ComputerDetails computer;
    private ComputerDetails computerRecord;
    private boolean serviceBound;
    private boolean appActionPending;
    private ComputerManagerService.ApplistPoller poller;
    private boolean catalogLoading = true;
    private boolean catalogFailed;
    private AbsListView catalogList;
    private int restoredPosition;
    private String lastRawApplist;
    private int lastRunningAppId;
    private int menuRunningAppId;
    private NvApp menuApp;
    private String menuEpoch;
    private Bitmap menuAppBits;
    private boolean suspendGridUpdates;
    private boolean inForeground;
    private boolean showHiddenApps;
    private HashSet<Integer> hiddenAppIds = new HashSet<>();

    private final static int START_OR_RESUME_ID = 1;
    private final static int QUIT_ID = 2;
    private final static int START_WITH_QUIT = 4;
    private final static int VIEW_DETAILS_ID = 5;
    private final static int CREATE_SHORTCUT_ID = 6;
    private final static int HIDE_APP_ID = 7;

    public final static String HIDDEN_APPS_PREF_FILENAME = "HiddenApps";

    public final static String NAME_EXTRA = "Name";
    public final static String UUID_EXTRA = "UUID";
    public final static String NEW_PAIR_EXTRA = "NewPair";
    public final static String SHOW_HIDDEN_APPS_EXTRA = "ShowHiddenApps";
    public final static String CONNECTION_EPOCH_EXTRA = Game.EXTRA_CONNECTION_EPOCH;

    private ComputerManagerService.ComputerManagerBinder managerBinder;
    private final ServiceConnection serviceConnection = new ServiceConnection() {
        public void onServiceConnected(ComponentName className, IBinder binder) {
            final ComputerManagerService.ComputerManagerBinder localBinder =
                    ((ComputerManagerService.ComputerManagerBinder)binder);

            // Wait in a separate thread to avoid stalling the UI
            new Thread() {
                @Override
                public void run() {
                    // Wait for the binder to be ready
                    localBinder.waitForReady();

                    if (!guardPage()) return;

                    // Get the computer object
                    computerRecord = localBinder.getComputer(uuidString);
                    if (computerRecord == null || !guardPage()) {
                        closeStalePage();
                        return;
                    }
                    computer = ServerHelper.snapshotTarget(computerRecord);

                    // Add a launcher shortcut for this PC (forced, since this is user interaction)
                    if (!guardPage()) return;
                    shortcutHelper.createAppViewShortcut(computer, true, getIntent().getBooleanExtra(NEW_PAIR_EXTRA, false));
                    shortcutHelper.reportComputerShortcutUsed(computer);

                    try {
                        appGridAdapter = new AppGridAdapter(AppView.this,
                                PreferenceConfiguration.readPreferences(AppView.this),
                                computer, localBinder.getUniqueId(),
                                showHiddenApps);
                    } catch (Exception e) {
                        e.printStackTrace();
                        finish();
                        return;
                    }

                    appGridAdapter.updateHiddenApps(hiddenAppIds, true);

                    // Now make the binder visible. We must do this after appGridAdapter
                    // is set to prevent us from reaching updateUiWithServerinfo() and
                    // touching the appGridAdapter prior to initialization.
                    managerBinder = localBinder;
                    if (!guardPage()) return;

                    // Load the app grid with cached data (if possible).
                    // This must be done _before_ startComputerUpdates()
                    // so the initial serverinfo response can update the running
                    // icon.
                    populateAppGridWithCache();

                    // Start updates
                    startComputerUpdates();

                    runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            if (!guardPage() || isChangingConfigurations()) {
                                return;
                            }

                            // Despite my best efforts to catch all conditions that could
                            // cause the activity to be destroyed when we try to commit
                            // I haven't been able to, so we have this try-catch block.
                            try {
                                getFragmentManager().beginTransaction()
                                        .replace(R.id.appFragmentContainer, new AdapterFragment())
                                        .commitAllowingStateLoss();
                            } catch (IllegalStateException e) {
                                e.printStackTrace();
                            }
                        }
                    });
                }
            }.start();
        }

        public void onServiceDisconnected(ComponentName className) {
            managerBinder = null;
        }
    };

    private boolean isPageCurrent() {
        if (isFinishing() || isDestroyed() || !FarLoomRecent.isCurrentConnection(this, uuidString, connectionEpoch)) return false;
        return managerBinder == null || computerRecord == null || managerBinder.getComputer(uuidString) == computerRecord;
    }

    private boolean guardPage() {
        if (isPageCurrent()) return true;
        closeStalePage();
        return false;
    }

    private void closeStalePage() {
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed()) return;
            Toast.makeText(this, R.string.fl_device_unavailable, Toast.LENGTH_LONG).show();
            finish();
        });
    }

    private AppObject findSelectedApp(NvApp selected) {
        if (appGridAdapter == null || selected == null || selected.getAppId() == 0 || selected.getAppName() == null) return null;
        AppObject found = null;
        for (int i = 0; i < appGridAdapter.getCount(); i++) {
            AppObject candidate = (AppObject) appGridAdapter.getItem(i);
            if (candidate.app.getAppId() != selected.getAppId()) continue;
            if (!selected.getAppName().equals(candidate.app.getAppName())) return null;
            found = candidate;
        }
        return found;
    }

    private interface AppAction { void run(ServerHelper.AppCatalog catalog, NvApp app); }

    /** Bind an action to the selected ID/name and this page's original host epoch. */
    private void withCurrentApp(NvApp selected, String selectedEpoch, AppAction action) {
        if (!guardPage() || appActionPending || !inForeground) return;
        final ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        final NvApp chosen = ServerHelper.snapshotApp(selected);
        if (binder == null || !connectionEpoch.equals(selectedEpoch) || findSelectedApp(chosen) == null) {
            Toast.makeText(this, R.string.fl_home_quick_changed, Toast.LENGTH_LONG).show();
            return;
        }
        final ComputerDetails target = ServerHelper.snapshotTarget(computer);
        appActionPending = true;
        if (catalogList != null) catalogList.setEnabled(false);
        new Thread(() -> {
            ServerHelper.AppCatalog fresh = null;
            int error = 0;
            try {
                fresh = ServerHelper.readAppCatalog(this, target, binder, selectedEpoch);
            } catch (IOException | XmlPullParserException | RuntimeException e) {
                error = R.string.fl_lookup_failed;
            }
            final ServerHelper.AppCatalog catalog = fresh;
            final int errorMessage = error;
            runOnUiThread(() -> {
                appActionPending = false;
                if (catalogList != null) catalogList.setEnabled(inForeground);
                if (!guardPage() || !inForeground || binder != managerBinder) return;
                NvApp liveApp = catalog == null ? null : catalog.resolve(chosen);
                if (errorMessage != 0 || liveApp == null || findSelectedApp(chosen) == null) {
                    Toast.makeText(this, errorMessage != 0 ? errorMessage : R.string.fl_home_quick_changed, Toast.LENGTH_LONG).show();
                    if (poller != null) poller.pollNow();
                    return;
                }
                action.run(catalog, liveApp);
            });
        }, "FarLoom - validate selected application").start();
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        if (!guardPage()) return;
        if (catalogList != null) restoredPosition = catalogList.getFirstVisiblePosition();
        getTheme().applyStyle(R.style.FarLoomTheme, true);
        installCatalogPage();

        // If appGridAdapter is initialized, let it know about the configuration change.
        // If not, it will pick it up when it initializes.
        if (appGridAdapter != null) {
            // Update the app grid adapter to create grid items with the correct layout
            appGridAdapter.updateLayoutWithPreferences(this, PreferenceConfiguration.readPreferences(this));

            try {
                // Reinflate the app grid itself to pick up the layout change
                getFragmentManager().beginTransaction()
                        .replace(R.id.appFragmentContainer, new AdapterFragment())
                        .commitAllowingStateLoss();
            } catch (IllegalStateException e) {
                e.printStackTrace();
            }
        }
    }

    private void startComputerUpdates() {
        if (!guardPage()) return;
        // Don't start polling if we're not bound or in the foreground
        if (managerBinder == null || !inForeground) {
            return;
        }

        managerBinder.startPolling(new ComputerManagerListener() {
            @Override
            public void notifyComputerUpdated(final ComputerDetails details) {
                if (!guardPage()) return;
                // Do nothing if updates are suspended
                if (suspendGridUpdates) {
                    return;
                }

                // Don't care about other computers
                if (!details.uuid.equalsIgnoreCase(uuidString)) {
                    return;
                }

                if (details.state == ComputerDetails.State.OFFLINE) {
                    // The PC is unreachable now
                    AppView.this.runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            if (!guardPage()) return;
                            // Display a toast to the user and quit the activity
                            Toast.makeText(AppView.this, getResources().getText(R.string.lost_connection), Toast.LENGTH_SHORT).show();
                            finish();
                        }
                    });

                    return;
                }

                // Close immediately if the PC is no longer paired
                if (details.state == ComputerDetails.State.ONLINE && details.pairState != PairingManager.PairState.PAIRED) {
                    AppView.this.runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            if (!guardPage()) return;
                            // Disable shortcuts referencing this PC for now
                            shortcutHelper.disableComputerShortcut(details,
                                    getResources().getString(R.string.scut_not_paired));

                            // Display a toast to the user and quit the activity
                            Toast.makeText(AppView.this, getResources().getText(R.string.scut_not_paired), Toast.LENGTH_SHORT).show();
                            finish();
                        }
                    });

                    return;
                }

                // App list is the same or empty
                if (details.rawAppList == null || details.rawAppList.equals(lastRawApplist)) {

                    // Let's check if the running app ID changed
                    if (details.runningGameId != lastRunningAppId) {
                        // Update the currently running game using the app ID
                        lastRunningAppId = details.runningGameId;
                        updateUiWithServerinfo(details);
                    }
                    if (details.rawAppList != null) runOnUiThread(() -> {
                        if (!guardPage()) return;
                        catalogLoading = false;
                        catalogFailed = false;
                        updateCatalogState();
                    });

                    return;
                }

                try {
                    List<NvApp> appList = NvHTTP.getAppListByReader(new StringReader(details.rawAppList));
                    if (!guardPage()) return;
                    lastRunningAppId = details.runningGameId;
                    lastRawApplist = details.rawAppList;
                    updateUiWithAppList(appList);
                    updateUiWithServerinfo(details);

                } catch (XmlPullParserException | IOException e) {
                    e.printStackTrace();
                    showCatalogError();
                }
            }
        });

        if (poller == null) {
            poller = managerBinder.createAppListPoller(computer);
        }
        poller.start();
        runOnUiThread(this::updateCatalogState);
    }

    private void stopComputerUpdates() {
        if (poller != null) {
            poller.stop();
        }

        if (managerBinder != null) {
            managerBinder.stopPolling();
        }

        if (appGridAdapter != null) {
            appGridAdapter.cancelQueuedOperations();
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        // Assume we're in the foreground when created to avoid a race
        // between binding to CMS and onResume()
        inForeground = true;

        shortcutHelper = new ShortcutHelper(this);

        UiHelper.setLocale(this);

        // Allow floating expanded PiP overlays while browsing apps
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            setShouldDockBigOverlays(false);
        }

        showHiddenApps = getIntent().getBooleanExtra(SHOW_HIDDEN_APPS_EXTRA, false);
        uuidString = getIntent().getStringExtra(UUID_EXTRA);
        connectionEpoch = savedInstanceState != null && savedInstanceState.containsKey(CONNECTION_EPOCH_EXTRA)
                ? savedInstanceState.getString(CONNECTION_EPOCH_EXTRA) : getIntent().getStringExtra(CONNECTION_EPOCH_EXTRA);
        if (!guardPage()) return;

        SharedPreferences hiddenAppsPrefs = getSharedPreferences(HIDDEN_APPS_PREF_FILENAME, MODE_PRIVATE);
        for (String hiddenAppIdStr : hiddenAppsPrefs.getStringSet(uuidString, new HashSet<String>())) {
            hiddenAppIds.add(Integer.parseInt(hiddenAppIdStr));
        }

        installCatalogPage();

        // Bind to the computer manager service
        serviceBound = bindService(new Intent(this, ComputerManagerService.class), serviceConnection,
                Service.BIND_AUTO_CREATE);
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        outState.putString(CONNECTION_EPOCH_EXTRA, connectionEpoch);
        super.onSaveInstanceState(outState);
    }

    private void installCatalogPage() {
        setContentView(R.layout.activity_app_view);
        UiHelper.notifyNewRootView(this);
        FarLoomUi.installPage(this, false);
        String computerName = computer == null ? getIntent().getStringExtra(NAME_EXTRA) : computer.name;
        ((TextView) findViewById(R.id.appListText)).setText(computerName);
        int title = showHiddenApps ? R.string.fl_manage_apps : R.string.fl_apps;
        ((TextView) findViewById(R.id.flCatalogTitle)).setText(title);
        setTitle(title);
        findViewById(R.id.flCatalogBack).setOnClickListener(v -> finish());
        findViewById(R.id.flCatalogRefresh).setOnClickListener(v -> {
            if (!guardPage()) return;
            if (poller == null) return;
            catalogLoading = true;
            catalogFailed = false;
            updateCatalogState();
            poller.pollNow();
        });
        updateCatalogState();
    }

    private void updateCatalogState() {
        if (isFinishing() || isDestroyed()) return;
        int count = appGridAdapter == null ? 0 : appGridAdapter.getCount();
        findViewById(R.id.flCatalogProgress).setVisibility(catalogLoading ? View.VISIBLE : View.GONE);
        findViewById(R.id.flCatalogEmpty).setVisibility(!catalogLoading && !catalogFailed && count == 0 ? View.VISIBLE : View.GONE);
        TextView status = findViewById(R.id.flCatalogStatus);
        status.setText(catalogFailed ? getString(R.string.fl_catalog_failed) : catalogLoading
                ? getString(R.string.fl_catalog_loading) : getString(R.string.fl_catalog_count, count));
        status.setTextColor(getResources().getColor(catalogFailed ? R.color.fl_danger : R.color.fl_muted));
        findViewById(R.id.flCatalogRefresh).setEnabled(poller != null && !catalogLoading);
    }

    private void showCatalogError() {
        runOnUiThread(() -> {
            if (!guardPage()) return;
            if (isFinishing() || isDestroyed() || catalogFailed) return;
            catalogLoading = false;
            catalogFailed = true;
            updateCatalogState();
        });
    }

    private void updateHiddenApps(boolean hideImmediately) {
        if (!guardPage()) return;
        HashSet<String> hiddenAppIdStringSet = new HashSet<>();

        for (Integer hiddenAppId : hiddenAppIds) {
            hiddenAppIdStringSet.add(hiddenAppId.toString());
        }

        getSharedPreferences(HIDDEN_APPS_PREF_FILENAME, MODE_PRIVATE)
                .edit()
                .putStringSet(uuidString, hiddenAppIdStringSet)
                .apply();

        appGridAdapter.updateHiddenApps(hiddenAppIds, hideImmediately);
        updateCatalogState();
    }

    private void populateAppGridWithCache() {
        if (!guardPage()) return;
        String cachedRawApplist = null;
        try {
            // Try to load from cache
            cachedRawApplist = CacheHelper.readInputStreamToString(CacheHelper.openCacheFileForInput(getCacheDir(), "applist", uuidString));
            List<NvApp> applist = NvHTTP.getAppListByReader(new StringReader(cachedRawApplist));
            lastRawApplist = cachedRawApplist;
            updateUiWithAppList(applist);
            LimeLog.info("Loaded applist from cache");
        } catch (IOException | XmlPullParserException e) {
            if (cachedRawApplist != null) {
                LimeLog.warning("Saved applist corrupted: "+cachedRawApplist);
                e.printStackTrace();
            }
            LimeLog.info("Loading applist from the network");
            // We'll need to load from the network
            loadAppsBlocking();
        }
    }

    private void loadAppsBlocking() {
        // The page's Back action retains the former cancellable load dialog's return behavior.
        runOnUiThread(() -> {
            catalogLoading = true;
            catalogFailed = false;
            updateCatalogState();
        });
    }

    @Override
    protected void onDestroy() {
        stopComputerUpdates();
        super.onDestroy();

        SpinnerDialog.closeDialogs(this);
        Dialog.closeDialogs();

        if (serviceBound) {
            unbindService(serviceConnection);
            serviceBound = false;
        }
        managerBinder = null;
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (!guardPage()) return;

        // Display a decoder crash notification if we've returned after a crash
        UiHelper.showDecoderCrashDialog(this);

        inForeground = true;
        if (catalogList != null) catalogList.setEnabled(!appActionPending);
        startComputerUpdates();
    }

    @Override
    protected void onPause() {
        super.onPause();

        inForeground = false;
        stopComputerUpdates();
    }

    @Override
    public void onCreateContextMenu(ContextMenu menu, View v, ContextMenuInfo menuInfo) {
        super.onCreateContextMenu(menu, v, menuInfo);

        if (!guardPage() || appActionPending || appGridAdapter == null || !(menuInfo instanceof AdapterContextMenuInfo)) return;

        AdapterContextMenuInfo info = (AdapterContextMenuInfo) menuInfo;
        if (info.position < 0 || info.position >= appGridAdapter.getCount()) return;
        AppObject selectedApp = (AppObject) appGridAdapter.getItem(info.position);
        menuApp = ServerHelper.snapshotApp(selectedApp.app);
        menuEpoch = connectionEpoch;
        menuAppBits = null;

        menu.setHeaderTitle(selectedApp.app.getAppName());

        menuRunningAppId = lastRunningAppId;

        if (lastRunningAppId != 0) {
            if (lastRunningAppId == selectedApp.app.getAppId()) {
                menu.add(Menu.NONE, START_OR_RESUME_ID, 1, getResources().getString(R.string.applist_menu_resume));
                menu.add(Menu.NONE, QUIT_ID, 2, getResources().getString(R.string.applist_menu_quit));
            }
            else {
                menu.add(Menu.NONE, START_WITH_QUIT, 1, getResources().getString(R.string.applist_menu_quit_and_start));
            }
        }

        // Only show the hide checkbox if this is not the currently running app or it's already hidden
        if (lastRunningAppId != selectedApp.app.getAppId() || selectedApp.isHidden) {
            MenuItem hideAppItem = menu.add(Menu.NONE, HIDE_APP_ID, 3, getResources().getString(R.string.applist_menu_hide_app));
            hideAppItem.setCheckable(true);
            hideAppItem.setChecked(selectedApp.isHidden);
        }

        menu.add(Menu.NONE, VIEW_DETAILS_ID, 4, getResources().getString(R.string.applist_menu_details));

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            // Only add an option to create shortcut if box art is loaded
            // and when we're in grid-mode (not list-mode).
            ImageView appImageView = info.targetView.findViewById(R.id.grid_image);
            if (appImageView != null) {
                // We have a grid ImageView, so we must be in grid-mode
                BitmapDrawable drawable = appImageView.getDrawable() instanceof BitmapDrawable
                        ? (BitmapDrawable) appImageView.getDrawable() : null;
                if (drawable != null && drawable.getBitmap() != null) {
                    menuAppBits = drawable.getBitmap();
                    // We have a bitmap loaded too
                    menu.add(Menu.NONE, CREATE_SHORTCUT_ID, 5, getResources().getString(R.string.applist_menu_scut));
                }
            }
        }
    }

    @Override
    public void onContextMenuClosed(Menu menu) {
        menuApp = null;
        menuEpoch = null;
        menuAppBits = null;
    }

    @Override
    public boolean onContextItemSelected(MenuItem item) {
        if (!guardPage() || appActionPending) return true;
        final NvApp selected = ServerHelper.snapshotApp(menuApp);
        final String selectedEpoch = menuEpoch;
        if (!connectionEpoch.equals(selectedEpoch) || findSelectedApp(selected) == null) {
            Toast.makeText(this, R.string.fl_home_quick_changed, Toast.LENGTH_LONG).show();
            return true;
        }
        switch (item.getItemId()) {
            case START_WITH_QUIT:
                // Display a confirmation dialog first
                final int confirmedQuitId = menuRunningAppId;
                UiHelper.displayQuitConfirmationDialog(this, new Runnable() {
                    @Override
                    public void run() {
                        withCurrentApp(selected, selectedEpoch, (catalog, app) ->
                                ServerHelper.doStart(AppView.this, app, catalog.computer, managerBinder, false, confirmedQuitId, selectedEpoch));
                    }
                }, null);
                return true;

            case START_OR_RESUME_ID:
                withCurrentApp(selected, selectedEpoch, (catalog, app) ->
                        ServerHelper.doStart(AppView.this, app, catalog.computer, managerBinder, true, 0, selectedEpoch));
                return true;

            case QUIT_ID:
                // Display a confirmation dialog first
                UiHelper.displayQuitConfirmationDialog(this, new Runnable() {
                    @Override
                    public void run() {
                        withCurrentApp(selected, selectedEpoch, (catalog, app) -> {
                            if (catalog.computer.runningGameId != app.getAppId()) {
                                Toast.makeText(AppView.this, R.string.fl_session_changed, Toast.LENGTH_LONG).show();
                                return;
                            }
                            suspendGridUpdates = true;
                            ServerHelper.doQuit(AppView.this, catalog.computer,
                                    app, managerBinder, () -> {
                                        suspendGridUpdates = false;
                                        if (isPageCurrent() && poller != null) poller.pollNow();
                                    }, selectedEpoch);
                        });
                    }
                }, null);
                return true;

            case VIEW_DETAILS_ID:
                Dialog.displayDialog(AppView.this, getResources().getString(R.string.title_details), selected.toString(), false);
                return true;

            case HIDE_APP_ID:
                final boolean makeHidden = !item.isChecked();
                withCurrentApp(selected, selectedEpoch, (catalog, app) -> {
                    if (makeHidden) hiddenAppIds.add(app.getAppId());
                    else hiddenAppIds.remove(app.getAppId());
                    updateHiddenApps(false);
                });
                return true;

            case CREATE_SHORTCUT_ID:
                final Bitmap appBits = menuAppBits;
                if (appBits != null) withCurrentApp(selected, selectedEpoch, (catalog, app) -> {
                    if (!shortcutHelper.createPinnedGameShortcut(catalog.computer, app, appBits)) {
                        Toast.makeText(AppView.this, R.string.unable_to_pin_shortcut, Toast.LENGTH_LONG).show();
                    }
                });
                return true;

            default:
                return super.onContextItemSelected(item);
        }
    }

    private void updateUiWithServerinfo(final ComputerDetails details) {
        AppView.this.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (!guardPage() || appGridAdapter == null) return;
                boolean updated = false;

                    // Look through our current app list to tag the running app
                for (int i = 0; i < appGridAdapter.getCount(); i++) {
                    AppObject existingApp = (AppObject) appGridAdapter.getItem(i);

                    // There can only be one or zero apps running.
                    if (existingApp.isRunning &&
                            existingApp.app.getAppId() == details.runningGameId) {
                        // This app was running and still is, so we're done now
                        return;
                    }
                    else if (existingApp.app.getAppId() == details.runningGameId) {
                        // This app wasn't running but now is
                        existingApp.isRunning = true;
                        updated = true;
                    }
                    else if (existingApp.isRunning) {
                        // This app was running but now isn't
                        existingApp.isRunning = false;
                        updated = true;
                    }
                    else {
                        // This app wasn't running and still isn't
                    }
                }

                if (updated) {
                    appGridAdapter.notifyDataSetChanged();
                }
            }
        });
    }

    private void updateUiWithAppList(final List<NvApp> appList) {
        AppView.this.runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (!guardPage() || appGridAdapter == null) return;
                boolean updated = false;

                // First handle app updates and additions
                for (NvApp app : appList) {
                    boolean foundExistingApp = false;

                    // Try to update an existing app in the list first
                    for (int i = 0; i < appGridAdapter.getCount(); i++) {
                        AppObject existingApp = (AppObject) appGridAdapter.getItem(i);
                        if (existingApp.app.getAppId() == app.getAppId()) {
                            // Found the app; update its properties
                            if (!existingApp.app.getAppName().equals(app.getAppName())) {
                                existingApp.app.setAppName(app.getAppName());
                                updated = true;
                            }

                            foundExistingApp = true;
                            break;
                        }
                    }

                    if (!foundExistingApp) {
                        // This app must be new
                        appGridAdapter.addApp(new AppObject(app));

                        // We could have a leftover shortcut from last time this PC was paired
                        // or if this app was removed then added again. Enable those shortcuts
                        // again if present.
                        shortcutHelper.enableAppShortcut(computer, app);

                        updated = true;
                    }
                }

                // Next handle app removals
                int i = 0;
                while (i < appGridAdapter.getCount()) {
                    boolean foundExistingApp = false;
                    AppObject existingApp = (AppObject) appGridAdapter.getItem(i);

                    // Check if this app is in the latest list
                    for (NvApp app : appList) {
                        if (existingApp.app.getAppId() == app.getAppId()) {
                            foundExistingApp = true;
                            break;
                        }
                    }

                    // This app was removed in the latest app list
                    if (!foundExistingApp) {
                        shortcutHelper.disableAppShortcut(computer, existingApp.app, "App removed from PC");
                        appGridAdapter.removeApp(existingApp);
                        updated = true;

                        // Check this same index again because the item at i+1 is now at i after
                        // the removal
                        continue;
                    }

                    // Move on to the next item
                    i++;
                }

                if (updated) {
                    appGridAdapter.notifyDataSetChanged();
                }
                catalogLoading = false;
                catalogFailed = false;
                updateCatalogState();
            }
        });
    }

    @Override
    public int getAdapterFragmentLayoutId() {
        return PreferenceConfiguration.readPreferences(AppView.this).smallIconMode ?
                    R.layout.app_grid_view_small : R.layout.app_grid_view;
    }

    @Override
    public void receiveAbsListView(AbsListView listView) {
        if (!guardPage()) return;
        catalogList = listView;
        listView.setAdapter(appGridAdapter);
        listView.setEnabled(!appActionPending);
        listView.setOnItemClickListener(new OnItemClickListener() {
            @Override
            public void onItemClick(AdapterView<?> arg0, View arg1, int pos,
                                    long id) {
                if (!guardPage() || appActionPending || pos < 0 || pos >= appGridAdapter.getCount()) return;
                AppObject app = (AppObject) appGridAdapter.getItem(pos);
                final NvApp selected = ServerHelper.snapshotApp(app.app);
                final String selectedEpoch = connectionEpoch;

                // Only open the context menu if something is running, otherwise start it
                if (lastRunningAppId != 0) {
                    openContextMenu(arg1);
                } else {
                    withCurrentApp(selected, selectedEpoch, (catalog, liveApp) ->
                            ServerHelper.doStart(AppView.this, liveApp, catalog.computer, managerBinder, false, 0, selectedEpoch));
                }
            }
        });
        registerForContextMenu(listView);
        if (restoredPosition > 0) listView.setSelection(restoredPosition);
        listView.requestFocus();
    }

    public static class AppObject {
        public final NvApp app;
        public boolean isRunning;
        public boolean isHidden;

        public AppObject(NvApp app) {
            if (app == null) {
                throw new IllegalArgumentException("app must not be null");
            }
            this.app = app;
        }

        @Override
        public String toString() {
            return app.getAppName();
        }
    }
}
