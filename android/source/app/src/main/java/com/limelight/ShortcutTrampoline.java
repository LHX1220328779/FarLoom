package com.limelight;

import android.app.Activity;
import android.app.Service;
import android.content.ComponentName;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.Bundle;
import android.os.IBinder;

import com.limelight.computers.ComputerDatabaseManager;
import com.limelight.computers.ComputerManagerListener;
import com.limelight.computers.ComputerManagerService;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvApp;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.http.PairingManager;
import com.limelight.nvstream.FarLoomLaunch;
import com.limelight.nvstream.wol.WakeOnLanSender;
import com.limelight.ui.FarLoomQuickApps;
import com.limelight.ui.FarLoomRecent;
import com.limelight.utils.CacheHelper;
import com.limelight.utils.Dialog;
import com.limelight.utils.ServerHelper;
import com.limelight.utils.SpinnerDialog;
import com.limelight.utils.UiHelper;

import org.xmlpull.v1.XmlPullParserException;

import java.io.IOException;
import java.io.StringReader;
import java.util.ArrayList;
import java.util.List;
import java.util.Objects;
import java.util.UUID;

public class ShortcutTrampoline extends Activity {
    private String uuidString;
    private String connectionEpoch;
    private NvApp app;
    private ArrayList<Intent> intentStack = new ArrayList<>();

    private int wakeHostTries = 10;
    private ComputerDetails computer;
    private ComputerDetails computerRecord;
    private boolean serviceBound;
    private volatile boolean launchPending;
    private SpinnerDialog blockingLoadSpinner;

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
                    if (!guardShortcut()) return;

                    // Now make the binder visible
                    managerBinder = localBinder;

                    // Get the computer object
                    computerRecord = managerBinder.getComputer(uuidString);
                    computer = computerRecord == null ? null : ServerHelper.snapshotTarget(computerRecord);

                    if (computer == null) {
                        showShortcutError(R.string.scut_pc_not_found);
                        return;
                    }

                    if (!guardShortcut()) return;

                    // Force CMS to repoll this machine
                    managerBinder.invalidateStateForComputer(computer.uuid);

                    // Start polling
                    managerBinder.startPolling(new ComputerManagerListener() {
                        @Override
                        public void notifyComputerUpdated(final ComputerDetails details) {
                            if (launchPending || !guardShortcut()) return;
                            // Don't care about other computers
                            if (!details.uuid.equalsIgnoreCase(uuidString)) {
                                return;
                            }

                            if (details.state == ComputerDetails.State.ONLINE && details.pairState == PairingManager.PairState.PAIRED) {
                                if (!Objects.equals(computer.serverCert, details.serverCert)) {
                                    showShortcutError(R.string.fl_identity_changed);
                                    return;
                                }
                                prepareLaunch(ServerHelper.snapshotTarget(details), localBinder, 0);
                                return;
                            }

                            // Try to wake the target PC if it's offline (up to some retry limit)
                            if (details.state == ComputerDetails.State.OFFLINE && details.macAddress != null && --wakeHostTries >= 0) {
                                try {
                                    // Make a best effort attempt to wake the target PC
                                    if (!guardShortcut()) return;
                                    WakeOnLanSender.sendWolPacket(computer);

                                    // If we sent at least one WoL packet, reset the computer state
                                    // to force ComputerManager to poll it again.
                                    if (guardShortcut() && managerBinder != null) managerBinder.invalidateStateForComputer(computer.uuid);
                                    return;
                                } catch (IOException e) {
                                    // If we got an exception, we couldn't send a single WoL packet,
                                    // so fallthrough into the offline error path.
                                    e.printStackTrace();
                                }
                            }

                            if (details.state != ComputerDetails.State.UNKNOWN) {
                                runOnUiThread(new Runnable() {
                                    @Override
                                    public void run() {
                                        if (launchPending || !guardShortcut()) return;
                                        // Stop showing the spinner
                                        if (blockingLoadSpinner != null) {
                                            blockingLoadSpinner.dismiss();
                                            blockingLoadSpinner = null;
                                        }

                                        // If the managerBinder was destroyed before this callback,
                                        // just finish the activity.
                                        if (managerBinder == null) {
                                            finish();
                                            return;
                                        }

                                        if (details.state == ComputerDetails.State.OFFLINE) {
                                            // Computer offline - display an error dialog
                                            Dialog.displayDialog(ShortcutTrampoline.this,
                                                    getResources().getString(R.string.conn_error_title),
                                                    getResources().getString(R.string.error_pc_offline),
                                                    true);
                                        } else if (details.pairState != PairingManager.PairState.PAIRED) {
                                            // Computer not paired - display an error dialog
                                            Dialog.displayDialog(ShortcutTrampoline.this,
                                                    getResources().getString(R.string.conn_error_title),
                                                    getResources().getString(R.string.scut_not_paired),
                                                    true);
                                        }

                                        // We don't want any more callbacks from now on, so go ahead
                                        // and unbind from the service
                                        stopBinding();
                                    }
                                });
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

    private boolean isShortcutCurrent() {
        if (isFinishing() || isDestroyed() || !FarLoomRecent.isCurrentConnection(this, uuidString, connectionEpoch)) return false;
        return managerBinder == null || computerRecord == null || managerBinder.getComputer(uuidString) == computerRecord;
    }

    private boolean guardShortcut() {
        if (isShortcutCurrent()) return true;
        showShortcutError(R.string.fl_device_unavailable);
        return false;
    }

    private void dismissLoadSpinner() {
        if (blockingLoadSpinner != null) {
            blockingLoadSpinner.dismiss();
            blockingLoadSpinner = null;
        }
    }

    private void stopBinding() {
        if (managerBinder != null) managerBinder.stopPolling();
        if (serviceBound) {
            unbindService(serviceConnection);
            serviceBound = false;
        }
        managerBinder = null;
    }

    private void showShortcutError(int message) {
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed()) return;
            launchPending = true;
            dismissLoadSpinner();
            stopBinding();
            Dialog.displayDialog(this, getString(R.string.conn_error_title), getString(message), true);
        });
    }

    private void prepareLaunch(ComputerDetails target, ComputerManagerService.ComputerManagerBinder binder,
                               int confirmedQuitId) {
        synchronized (this) {
            if (launchPending || !guardShortcut()) return;
            launchPending = true;
        }
        final NvApp selected = ServerHelper.snapshotApp(app);
        final String selectedEpoch = connectionEpoch;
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
                if (!guardShortcut() || binder != managerBinder) return;
                if (errorMessage != 0 || catalog == null) {
                    showShortcutError(errorMessage != 0 ? errorMessage : R.string.fl_device_unavailable);
                    return;
                }
                NvApp liveApp = selected == null ? catalog.runningApp() : catalog.resolve(selected);
                if (selected != null && liveApp == null) {
                    showShortcutError(R.string.fl_home_quick_changed);
                    return;
                }
                dismissLoadSpinner();
                binder.stopPolling();
                if (selected != null && catalog.computer.runningGameId != 0 &&
                        catalog.computer.runningGameId != liveApp.getAppId() && confirmedQuitId == 0) {
                    final int confirmedId = catalog.computer.runningGameId;
                    UiHelper.displayQuitConfirmationDialog(this, () -> {
                        launchPending = false;
                        prepareLaunch(catalog.computer, binder, confirmedId);
                    }, this::finish);
                    return;
                }
                if (selected != null && FarLoomLaunch.decide(catalog.computer.runningGameId,
                        liveApp.getAppId(), false, confirmedQuitId) == FarLoomLaunch.Action.STATE_CHANGED) {
                    showShortcutError(R.string.fl_session_changed);
                    return;
                }
                if (!ServerHelper.isCurrentTarget(this, catalog.computer, binder, selectedEpoch)) {
                    showShortcutError(R.string.fl_device_unavailable);
                    return;
                }
                intentStack.clear();
                if (selected == null) {
                    Intent pcIntent = new Intent(this, PcView.class);
                    pcIntent.setAction(Intent.ACTION_MAIN);
                    pcIntent.setFlags(Intent.FLAG_ACTIVITY_CLEAR_TASK | Intent.FLAG_ACTIVITY_NEW_TASK);
                    intentStack.add(pcIntent);
                    Intent catalogIntent = new Intent(this, AppView.class);
                    catalogIntent.putExtra(AppView.NAME_EXTRA, catalog.computer.name);
                    catalogIntent.putExtra(AppView.UUID_EXTRA, uuidString);
                    catalogIntent.putExtra(AppView.CONNECTION_EPOCH_EXTRA, selectedEpoch);
                    intentStack.add(catalogIntent);
                }
                if (liveApp != null) {
                    Intent startIntent = ServerHelper.createStartIntent(this, liveApp, catalog.computer, binder, selectedEpoch);
                    startIntent.putExtra(Game.EXTRA_RESUME_ONLY, selected == null || catalog.computer.runningGameId == liveApp.getAppId());
                    startIntent.putExtra(Game.EXTRA_CONFIRMED_QUIT_ID, confirmedQuitId);
                    intentStack.add(startIntent);
                }
                finish();
                startActivities(intentStack.toArray(new Intent[0]));
            });
        }, "FarLoom - validate shortcut target").start();
    }

    protected boolean validateInput(String uuidString, String appIdString, String nameString) {
        // Validate PC UUID/Name
        if (uuidString == null && nameString == null) {
            Dialog.displayDialog(ShortcutTrampoline.this,
                    getResources().getString(R.string.conn_error_title),
                    getResources().getString(R.string.scut_invalid_uuid),
                    true);
            return false;
        }

        if (uuidString != null && !uuidString.isEmpty()) {
            try {
                UUID.fromString(uuidString);
            } catch (IllegalArgumentException ex) {
                Dialog.displayDialog(ShortcutTrampoline.this,
                        getResources().getString(R.string.conn_error_title),
                        getResources().getString(R.string.scut_invalid_uuid),
                        true);
                return false;
            }
        } else {
            // UUID is null, so fallback to Name
            if (nameString == null || nameString.isEmpty()) {
                Dialog.displayDialog(ShortcutTrampoline.this,
                        getResources().getString(R.string.conn_error_title),
                        getResources().getString(R.string.scut_invalid_uuid),
                        true);
                return false;
            }
        }

        // Validate App ID (if provided)
        if (appIdString != null && !appIdString.isEmpty()) {
            try {
                Integer.parseInt(appIdString);
            } catch (NumberFormatException ex) {
                Dialog.displayDialog(ShortcutTrampoline.this,
                        getResources().getString(R.string.conn_error_title),
                        getResources().getString(R.string.scut_invalid_app_id),
                        true);
                return false;
            }
        }

        return true;
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        UiHelper.notifyNewRootView(this);
        ComputerDatabaseManager dbManager = new ComputerDatabaseManager(this);
        ComputerDetails _computer = null;

        // PC arguments, both are optional, but at least one must be provided
        uuidString = getIntent().getStringExtra(AppView.UUID_EXTRA);
        String nameString = getIntent().getStringExtra(AppView.NAME_EXTRA);

        // App arguments, both are optional, but one must be provided in order to start an app
        String appIdString = getIntent().getStringExtra(Game.EXTRA_APP_ID);
        String appNameString = getIntent().getStringExtra(Game.EXTRA_APP_NAME);

        if (!validateInput(uuidString, appIdString, nameString)) {
            // Invalid input, so just return
            return;
        }

        if (uuidString == null || uuidString.isEmpty()) {
            // Use nameString to find the corresponding UUID
            _computer = dbManager.getComputerByName(nameString);

            if (_computer == null) {
                Dialog.displayDialog(ShortcutTrampoline.this,
                        getResources().getString(R.string.conn_error_title),
                        getResources().getString(R.string.scut_pc_not_found),
                        true);
                return;
            }

            uuidString = _computer.uuid;

            // Set the AppView UUID intent, since it wasn't provided
            setIntent(new Intent(getIntent()).putExtra(AppView.UUID_EXTRA, uuidString));
        }

        connectionEpoch = savedInstanceState != null && savedInstanceState.containsKey(AppView.CONNECTION_EPOCH_EXTRA)
                ? savedInstanceState.getString(AppView.CONNECTION_EPOCH_EXTRA)
                : getIntent().hasExtra(AppView.CONNECTION_EPOCH_EXTRA)
                        ? getIntent().getStringExtra(AppView.CONNECTION_EPOCH_EXTRA)
                        : FarLoomRecent.beginConnection(this, uuidString);
        if (!guardShortcut()) return;
        setIntent(new Intent(getIntent()).putExtra(AppView.CONNECTION_EPOCH_EXTRA, connectionEpoch));

        if (appIdString != null && !appIdString.isEmpty()) {
            if (appNameString == null || appNameString.isEmpty()) {
                showShortcutError(R.string.scut_invalid_app_id);
                return;
            }
            app = new NvApp(appNameString,
                    Integer.parseInt(appIdString),
                    getIntent().getBooleanExtra(Game.EXTRA_APP_HDR, false));
        }
        else if (appNameString != null && !appNameString.isEmpty()) {
            // Use appNameString to find the corresponding AppId
            try {
                NvApp selectedApp = null;
                String rawAppList = CacheHelper.readInputStreamToString(CacheHelper.openCacheFileForInput(getCacheDir(), "applist", uuidString));

                if (rawAppList.isEmpty()) {
                    Dialog.displayDialog(ShortcutTrampoline.this,
                            getResources().getString(R.string.conn_error_title),
                            getResources().getString(R.string.scut_invalid_app_id),
                            true);
                    return;
                }
                List<NvApp> applist = FarLoomQuickApps.catalog(NvHTTP.getAppListByReader(new StringReader(rawAppList)), java.util.Collections.emptySet());

                for (NvApp _app : applist) {
                    if (_app.getAppName().equals(appNameString)) {
                        if (selectedApp != null) {
                            showShortcutError(R.string.scut_invalid_app_id);
                            return;
                        }
                        selectedApp = _app;
                    }
                }
                if (selectedApp == null) {
                    Dialog.displayDialog(ShortcutTrampoline.this,
                            getResources().getString(R.string.conn_error_title),
                            getResources().getString(R.string.scut_invalid_app_id),
                            true);
                    return;
                }
                setIntent(new Intent(getIntent()).putExtra(Game.EXTRA_APP_ID, Integer.toString(selectedApp.getAppId())));
                app = new NvApp(
                        appNameString,
                        selectedApp.getAppId(),
                        getIntent().getBooleanExtra(Game.EXTRA_APP_HDR, false));
            } catch (IOException | XmlPullParserException e) {
                Dialog.displayDialog(ShortcutTrampoline.this,
                        getResources().getString(R.string.conn_error_title),
                        getResources().getString(R.string.scut_invalid_app_id),
                        true);
                return;
            }
        }

        // Bind to the computer manager service
        serviceBound = bindService(new Intent(this, ComputerManagerService.class), serviceConnection,
                Service.BIND_AUTO_CREATE);

        blockingLoadSpinner = SpinnerDialog.displayDialog(this, getResources().getString(R.string.conn_establishing_title),
                getResources().getString(R.string.applist_connect_msg), true);
    }

    @Override
    protected void onSaveInstanceState(Bundle outState) {
        outState.putString(AppView.CONNECTION_EPOCH_EXTRA, connectionEpoch);
        super.onSaveInstanceState(outState);
    }

    @Override
    protected void onStop() {
        super.onStop();

        dismissLoadSpinner();

        Dialog.closeDialogs();

        stopBinding();

        finish();
    }
}
