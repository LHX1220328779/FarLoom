package com.limelight;

import java.io.IOException;
import java.io.InputStream;
import java.io.StringReader;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.HashSet;
import java.util.List;
import java.util.Objects;
import java.util.Set;
import java.util.concurrent.Future;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;

import com.limelight.binding.PlatformBinding;
import com.limelight.binding.crypto.AndroidCryptoProvider;
import com.limelight.computers.ComputerManagerListener;
import com.limelight.computers.ComputerManagerService;
import com.limelight.grid.PcGridAdapter;
import com.limelight.grid.assets.CachedAppAssetLoader;
import com.limelight.grid.assets.DiskAssetLoader;
import com.limelight.grid.assets.NetworkAssetLoader;
import com.limelight.grid.assets.ScaledBitmap;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvApp;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.http.PairingManager;
import com.limelight.nvstream.http.PairingManager.PairState;
import com.limelight.nvstream.wol.WakeOnLanSender;
import com.limelight.preferences.AddComputerManually;
import com.limelight.preferences.GlPreferences;
import com.limelight.preferences.FarLoomWorkbenchVideo;
import com.limelight.preferences.StreamSettings;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.ui.AdapterFragment;
import com.limelight.ui.AdapterFragmentCallbacks;
import com.limelight.utils.Dialog;
import com.limelight.utils.HelpLauncher;
import com.limelight.utils.ServerHelper;
import com.limelight.utils.ShortcutHelper;
import com.limelight.utils.UiHelper;

import android.app.ActivityManager;
import android.app.Service;
import android.content.ComponentName;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.res.Configuration;
import android.opengl.GLSurfaceView;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.IBinder;
import android.preference.PreferenceManager;
import android.text.InputFilter;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.AbsListView;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.limelight.nvstream.FarLoomLaunch;
import com.limelight.ui.FarLoomDeviceAction;
import com.limelight.ui.FarLoomHistory;
import com.limelight.ui.FarLoomMotion;
import com.limelight.ui.FarLoomQuickApps;
import com.limelight.ui.FarLoomRecent;
import com.limelight.ui.FarLoomSheet;
import com.limelight.ui.FarLoomWorkbench;
import com.limelight.ui.FarLoomUi;
import android.widget.Toast;

import org.xmlpull.v1.XmlPullParserException;
import org.json.JSONArray;
import org.json.JSONObject;

import static com.limelight.ui.FarLoomWorkbench.integer;
import static com.limelight.ui.FarLoomWorkbench.json;
import static com.limelight.ui.FarLoomWorkbench.put;


import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

public class PcView extends PcViewBase implements AdapterFragmentCallbacks {
    private View noPcFoundLayout;
    private View libraryAddButton;
    private PcGridAdapter pcGridAdapter;
    private ShortcutHelper shortcutHelper;
    private ComputerManagerService.ComputerManagerBinder managerBinder;
    private boolean managerBound;
    private boolean freezeUpdates, runningPolling, inForeground, completeOnCreateCalled;
    private int quickGeneration;
    private boolean quickPending;
    private static final String HOME_UUID = "FarLoomDeviceHome";
    private String homeUuid;
    private boolean adding;
    private String addressError = "";
    private Thread addressLookup;
    private ComputerDetails homeComputer;
    private ComputerDetails homeRecord, homeIdentity;
    private ComputerManagerService.ApplistPoller homeAppsPoller;
    private ThreadPoolExecutor homeAssetExecutor, homeParseExecutor;
    private final ArrayList<Future<?>> homeAssetTasks = new ArrayList<>();
    private final Set<InputStream> homeAssetStreams = Collections.synchronizedSet(new HashSet<>());
    private volatile int homeGeneration, homeGridVersion;
    private int homeGridColumns = 2, homeCatalogRequest;
    private final Handler homeHandler = new Handler(Looper.getMainLooper());
    private String homeRawApps, homeRenderedGrid;
    private List<NvApp> homeApps = Collections.emptyList();
    private Set<Integer> homeHiddenIds = Collections.emptySet();
    private boolean homeAppsReady, homeAppsFailed;
    private FarLoomSheet pcSheet;
    private PairingAttempt pairing;
    private FarLoomWorkbench workbench;
    private FarLoomWorkbenchVideo workbenchVideo;
    private android.window.OnBackInvokedCallback workbenchBack;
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

                    runOnUiThread(() -> {
                        if (!managerBound || isFinishing() || isDestroyed()) return;
                        managerBinder = localBinder;
                        startComputerUpdates();
                    });

                    // Force a keypair to be generated early to avoid discovery delays
                    new AndroidCryptoProvider(PcView.this).getClientCertificate();
                }
            }.start();
        }

        public void onServiceDisconnected(ComponentName className) {
            stopHomeApps();
            managerBinder = null;
            runningPolling = false;
            if (workbench != null) workbench.publish();
        }
    };

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        if (workbench != null) {
            workbench.applyBars();
            workbench.publish();
            return;
        }

        // Only reinitialize views if completeOnCreate() was called
        // before this callback. If it was not, completeOnCreate() will
        // handle initializing views with the config change accounted for.
        // This is not prone to races because both callbacks are invoked
        // in the main thread.
        if (completeOnCreateCalled) {
            // Reinitialize views just in case orientation changed
            initializeViews();
        }
    }

    private void initializeViews() {
        stopHomeApps();
        UiHelper.notifyStreamEnded(this);

        // Allow floating expanded PiP overlays while browsing PCs
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            setShouldDockBigOverlays(false);
        }

        // Set default preferences if we've never been run
        PreferenceManager.setDefaultValues(this, R.xml.preferences, false);

        workbenchVideo = new FarLoomWorkbenchVideo(this);
        workbench = FarLoomWorkbench.mount(this, false, this::workbenchState, this::workbenchAction);
        if (workbench != null) {
            if (Build.VERSION.SDK_INT >= 33) {
                workbenchBack = this::onBackPressed;
                getOnBackInvokedDispatcher().registerOnBackInvokedCallback(0, workbenchBack);
            }
            if (homeUuid != null) renderDeviceHome();
            return;
        }
        workbenchVideo = null;
        setContentView(homeUuid == null ? R.layout.fl_lobby : R.layout.fl_device_home);
        FarLoomUi.installPage(this, false);

        if (homeUuid != null) {
            findViewById(R.id.flHomeBack).setOnClickListener(v -> finish());
            findViewById(R.id.helpButton).setOnClickListener(v -> FarLoomHelpActivity.open(this, false));
            findViewById(R.id.flHomePrimary).setOnClickListener(v -> {
                if (FarLoomRecent.isRemoved(this, homeUuid)) openAddressForm();
                else performPrimary(homeComputer);
            });
            findViewById(R.id.flHomeQuickApps).setOnClickListener(v -> chooseQuickApps());
            findViewById(R.id.flHomeApps).setOnClickListener(v -> openHomeApps(true));
            findViewById(R.id.flHomeQuickRefresh).setOnClickListener(v -> {
                if (homeAppsPoller != null) {
                    homeAppsFailed = false;
                    homeAppsPoller.pollNow();
                    scheduleHomeAppTimeout();
                    renderDeviceHome();
                }
            });
            findViewById(R.id.flHomeQuickGrid).addOnLayoutChangeListener((view, l, t, r, b, oldL, oldT, oldR, oldB) -> {
                float density = getResources().getDisplayMetrics().density;
                float scale = Math.max(1, getResources().getConfiguration().fontScale);
                int columns = Math.max(1, Math.min(4, (int)((r - l) / (96 * density * scale))));
                if (columns != homeGridColumns) {
                    homeGridColumns = columns;
                    homeRenderedGrid = null;
                    renderHomeQuickGrid();
                }
            });
            findViewById(R.id.flHomeDetails).setOnClickListener(v -> {
                if (homeComputer != null) showDeviceDetails(homeComputer);
            });
            findViewById(R.id.settingsButton).setOnClickListener(v -> openSettings());
            renderDeviceHome();
            return;
        }

        // Set the correct layout for the PC grid
        pcGridAdapter.updateLayoutWithPreferences(this, PreferenceConfiguration.readPreferences(this));

        // Setup the list view
        View settingsButton = findViewById(R.id.settingsButton);
        libraryAddButton = findViewById(R.id.manuallyAddPc);

        settingsButton.setOnClickListener(v -> openSettings());
        libraryAddButton.setOnClickListener(v -> openAddressForm());
        findViewById(R.id.flEmptyAdd).setOnClickListener(v -> openAddressForm());
        findViewById(R.id.flHomeHistoryEntry).setOnClickListener(v -> showConnectionHistory());
        updateHistoryEntry();

        getFragmentManager().beginTransaction()
            .replace(R.id.pcFragmentContainer, new AdapterFragment())
            .commitAllowingStateLoss();

        noPcFoundLayout = findViewById(R.id.no_pc_found_layout);
        updateLibraryActions();
        pcGridAdapter.notifyDataSetChanged();
        showLookupStatus();
    }

    @Override
    public void onBackPressed() {
        if (workbench == null || !workbench.back()) super.onBackPressed();
    }

    private JSONObject workbenchDevice(String id, String name, FarLoomDeviceAction action) {
        String tone = action == FarLoomDeviceAction.START ? "ready"
                : action == FarLoomDeviceAction.RESUME || action == FarLoomDeviceAction.PAIR ? "attention" : "";
        return json("id", id, "name", name, "status", getString(PcGridAdapter.status(action)), "tone", tone);
    }

    private String deviceName(ComputerDetails host) {
        return FarLoomHistory.displayName(this, host.uuid, host.name);
    }

    private String homeDeviceName() {
        return homeComputer == null
                ? FarLoomHistory.displayName(this, homeUuid, getIntent().getStringExtra(AppView.NAME_EXTRA))
                : deviceName(homeComputer);
    }

    private List<NvApp> workbenchApps() {
        return homeAppsReady && homeIdentity != null && inForeground
                ? FarLoomQuickApps.visible(this, homeUuid, homeApps) : Collections.emptyList();
    }

    private JSONObject workbenchState() {
        if (adding) return json("platform", "android", "screen", "add", "devices", new JSONArray(),
                "add", json("busy", addressLookup != null, "disabled", !inForeground || managerBinder == null, "error", addressError));
        JSONArray devices = new JSONArray();
        JSONObject state = json("platform", "android", "screen", homeUuid == null ? "devices" : "device", "devices", devices);
        workbenchVideo.state(state);
        if (homeUuid == null) {
            String recent = FarLoomRecent.read(this);
            for (int i = 0; i < pcGridAdapter.getCount(); i++) {
                Object row = pcGridAdapter.getItem(i);
                if (!(row instanceof ComputerObject)) continue;
                ComputerDetails host = ((ComputerObject) row).details;
                FarLoomDeviceAction action = PcGridAdapter.action(host);
                JSONObject device = workbenchDevice(Long.toString(pcGridAdapter.getItemId(i)), deviceName(host), action);
                int group = action.group() == FarLoomDeviceAction.Group.ONLINE ? R.string.fl_group_online
                        : action.group() == FarLoomDeviceAction.Group.OFFLINE ? R.string.fl_group_offline : R.string.fl_group_checking;
                put(device, "group", getString(group));
                put(device, "recent", FarLoomRecent.isCurrent(recent, host.uuid));
                devices.put(device);
            }
            return state;
        }
        boolean removed = FarLoomRecent.isRemoved(this, homeUuid);
        FarLoomDeviceAction action = PcGridAdapter.action(homeComputer);
        boolean apps = !removed && (action == FarLoomDeviceAction.START || action == FarLoomDeviceAction.RESUME);
        JSONObject home = workbenchDevice("device", homeDeviceName(), action);
        if (removed) put(home, "status", getString(R.string.fl_home_history_removed_device));
        if (removed || action == FarLoomDeviceAction.OFFLINE || action == FarLoomDeviceAction.WAKE) {
            put(home, "hint", getString(removed ? R.string.fl_home_removed_hint : R.string.fl_home_offline));
        }
        put(home, "primary", getString(removed ? R.string.fl_home_readd : quickPending ? R.string.fl_looking_up : PcGridAdapter.primaryLabel(action)));
        put(home, "disabled", quickPending || (!removed && (action == FarLoomDeviceAction.CHECKING || action == FarLoomDeviceAction.OFFLINE)));
        put(home, "hasDetails", homeComputer != null);
        put(home, "canOpenApps", apps);
        if (apps) {
            JSONArray pinned = new JSONArray();
            for (NvApp app : workbenchApps()) pinned.put(json("id", app.getAppId(), "name", app.getAppName()));
            put(home, "apps", pinned);
            put(home, "canChooseApps", homeAppsReady && !quickPending);
            put(home, "canRefreshApps", homeAppsPoller != null && !quickPending);
            boolean review = homeAppsReady && FarLoomQuickApps.requiresReview(this, homeUuid, homeApps);
            if (!homeAppsReady || homeApps.isEmpty() || review) {
                put(home, "appsStatus", getString(homeAppsFailed ? R.string.fl_home_quick_failed : !homeAppsReady
                        ? R.string.fl_home_quick_loading : review ? R.string.fl_home_quick_review : R.string.fl_home_quick_empty));
            }
        }
        put(state, "home", home);
        return state;
    }

    private boolean workbenchAction(JSONObject frame) {
        if (!inForeground || pcSheet != null) return false;
        String action = frame.optString("action");
        switch (action) {
            case "back.root":
                if (this instanceof FarLoomWorkbench.Container && (adding || homeUuid != null)) {
                    cancelAddress(); adding = false; homeUuid = null; homeComputer = null; stopHomeApps(); workbench.publish();
                } else finish();
                return true;
            case "add.open": openAddressForm(); return true;
            case "device.add": return adding && addAddress(frame.optString("address"));
            case "help": FarLoomHelpActivity.open(this, false); return true;
            case "history": showConnectionHistory(); return true;
            case "advanced.open": startActivity(new Intent(this, StreamSettings.class)); return true;
            case "update.open": FarLoomUpdateActivity.open(this); return true;
            case "device.select": case "device.menu":
                if (homeUuid != null || quickPending) return false;
                String id = frame.optString("device");
                for (int i = 0; i < pcGridAdapter.getCount(); i++) {
                    Object row = pcGridAdapter.getItem(i);
                    if (!(row instanceof ComputerObject) || !id.equals(Long.toString(pcGridAdapter.getItemId(i)))) continue;
                    ComputerDetails host = ((ComputerObject) row).details;
                    if (pairingInProgress(host) || registeredHost(managerBinder, host.uuid) == null) return false;
                    if ("device.select".equals(action)) openDeviceHome(host);
                    else showDeviceActions(host);
                    return true;
                }
                return false;
            case "device.primary":
                if (homeUuid == null || quickPending) return false;
                if (FarLoomRecent.isRemoved(this, homeUuid)) openAddressForm();
                else performPrimary(registeredHost(managerBinder, homeUuid));
                return true;
            case "device.details":
                if (homeComputer == null) return false;
                showDeviceDetails(homeComputer);
                return true;
            case "device.apps": openHomeApps(true); return true;
            case "apps.pinned": chooseQuickApps(); return true;
            case "apps.refresh":
                if (homeAppsPoller == null || quickPending) return false;
                homeAppsFailed = false;
                homeAppsPoller.pollNow();
                scheduleHomeAppTimeout();
                renderDeviceHome();
                return true;
            case "apps.launch": case "apps.menu":
                for (NvApp app : workbenchApps()) {
                    if (app.getAppId() != integer(frame, "index") || !app.getAppName().equals(frame.optString("name"))) continue;
                    if ("apps.launch".equals(action)) launchHomeApp(app); else showQuickAppActions(app);
                    return true;
                }
                return false;
            default: return workbenchVideo.handle(frame);
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (this instanceof FarLoomDeviceHome) {
            homeUuid = getIntent().getStringExtra(HOME_UUID);
            if (homeUuid == null || homeUuid.isEmpty()) { finish(); return; }
        }

        // Assume we're in the foreground when created to avoid a race
        // between binding to CMS and onResume()
        inForeground = true;
        if (this instanceof FarLoomWorkbench.Container) {
            ((FarLoomWorkbench.Container)this).whenSurfaceReady(this::completeOnCreate);
            return;
        }

        // Create a GLSurfaceView to fetch GLRenderer unless we have
        // a cached result already.
        final GlPreferences glPrefs = GlPreferences.readPreferences(this);
        if (!glPrefs.savedFingerprint.equals(Build.FINGERPRINT) || glPrefs.glRenderer.isEmpty()) {
            GLSurfaceView surfaceView = new GLSurfaceView(this);
            surfaceView.setRenderer(new GLSurfaceView.Renderer() {
                @Override
                public void onSurfaceCreated(GL10 gl10, EGLConfig eglConfig) {
                    // Save the GLRenderer string so we don't need to do this next time
                    glPrefs.glRenderer = gl10.glGetString(GL10.GL_RENDERER);
                    glPrefs.savedFingerprint = Build.FINGERPRINT;
                    glPrefs.writePreferences();

                    LimeLog.info("Fetched GL Renderer: " + glPrefs.glRenderer);

                    runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            completeOnCreate();
                        }
                    });
                }

                @Override
                public void onSurfaceChanged(GL10 gl10, int i, int i1) {
                }

                @Override
                public void onDrawFrame(GL10 gl10) {
                }
            });
            surfaceView.setRenderMode(GLSurfaceView.RENDERMODE_WHEN_DIRTY);
            setContentView(surfaceView);
        }
        else {
            LimeLog.info("Cached GL Renderer: " + glPrefs.glRenderer);
            completeOnCreate();
        }
    }

    private void completeOnCreate() {
        if (completeOnCreateCalled || isFinishing() || isDestroyed()) return;
        completeOnCreateCalled = true;

        shortcutHelper = new ShortcutHelper(this);

        UiHelper.setLocale(this);

        // Bind to the computer manager service
        managerBound = bindService(new Intent(PcView.this, ComputerManagerService.class), serviceConnection,
                Service.BIND_AUTO_CREATE);

        pcGridAdapter = new PcGridAdapter(this, PreferenceConfiguration.readPreferences(this), this::performPrimary);
        pcGridAdapter.setRecentUuid(FarLoomRecent.read(this));

        initializeViews();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        // The first launch attaches a GL probe before it attaches the lobby content.
        if (hasFocus) {
            if (workbench != null) workbench.applyBars();
            else FarLoomUi.applySystemBars(this);
        }
    }

    private void startComputerUpdates() {
        // Only allow polling to start if we're bound to CMS, polling is not already running,
        // and our activity is in the foreground.
        if (managerBinder != null && !runningPolling && inForeground && pairing == null) {
            freezeUpdates = false;
            managerBinder.startPolling(new ComputerManagerListener() {
                @Override
                public void notifyComputerUpdated(final ComputerDetails details) {
                    if (!freezeUpdates) {
                        PcView.this.runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                updateComputer(details);
                            }
                        });

                        // Add a launcher shortcut for this PC (off the main thread to prevent ANRs)
                        if (details.pairState == PairState.PAIRED && !FarLoomRecent.isRemoved(PcView.this, details.uuid)) {
                            shortcutHelper.createAppViewShortcutForOnlineHost(details);
                        }
                    }
                }
            });
            runningPolling = true;
        }
    }

    private void stopComputerUpdates() {
        stopHomeApps();
        if (managerBinder != null) {
            if (!runningPolling) {
                return;
            }

            freezeUpdates = true;

            managerBinder.stopPolling();

            runningPolling = false;
        }
    }

    @Override
    public void onDestroy() {
        cancelAddress();
        stopHomeApps();
        super.onDestroy();

        if (managerBound) {
            unbindService(serviceConnection);
            managerBound = false;
        }
        if (workbench != null) {
            if (Build.VERSION.SDK_INT >= 33) getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(workbenchBack);
            workbench.close();
            workbench = null;
        }
    }

    @Override
    protected void onResume() {
        super.onResume();

        // Display a decoder crash notification if we've returned after a crash
        UiHelper.showDecoderCrashDialog(this);

        if (pcGridAdapter != null && homeUuid == null) pcGridAdapter.setRecentUuid(FarLoomRecent.read(this));

        inForeground = true;
        startComputerUpdates();
        updateHistoryEntry();
        if (pairing != null) showPairingSheet(pairing);
        if (workbench != null) {
            workbench.resume();
            if (homeUuid != null) renderDeviceHome();
        }
    }

    @Override
    protected void onPause() {
        super.onPause();

        inForeground = false;
        stopComputerUpdates();
        invalidateQuickRequest();
        if (workbench != null) workbench.pause();
    }

    @Override
    protected void onStop() {
        super.onStop();

        if (pcSheet != null) closePcSheet(pcSheet);
        Dialog.closeDialogs();
    }

    private static final class PairingAttempt {
        final ComputerManagerService.ComputerManagerBinder binder;
        final String uuid;
        final String deviceName;
        final boolean nvidiaServer;
        String pin;
        FarLoomSheet sheet;

        PairingAttempt(ComputerManagerService.ComputerManagerBinder binder, ComputerDetails host, String name) {
            this.binder = binder;
            uuid = host.uuid;
            deviceName = name;
            nvidiaServer = host.nvidiaServer;
        }
    }

    private void doPair(ComputerDetails selected) {
        if (pairingInProgress(selected)) return;
        ComputerDetails record = registeredHost(managerBinder, selected.uuid);
        if (record == null) return;
        ComputerDetails host = new ComputerDetails(record);
        if (host.state != ComputerDetails.State.ONLINE || host.activeAddress == null) {
            Toast.makeText(this, R.string.fl_home_offline, Toast.LENGTH_SHORT).show();
            return;
        }

        PairingAttempt attempt = new PairingAttempt(managerBinder, host, deviceName(host));
        pairing = attempt;
        FarLoomEventLog.record("pairing", "request", "pending");
        stopComputerUpdates();
        Toast.makeText(this, R.string.fl_pair_working, Toast.LENGTH_SHORT).show();
        new Thread(() -> {
            int message = R.string.fl_pair_failed;
            try {
                attempt.binder.waitForPollingStopped();
                NvHTTP http = new NvHTTP(ServerHelper.getCurrentAddressFromComputer(host), host.httpsPort,
                        attempt.binder.getUniqueId(), host.serverCert, PlatformBinding.getCryptoProvider(this));
                if (attempt.binder.getComputer(host.uuid) != record) {
                    message = R.string.fl_device_unavailable;
                } else if (http.getPairState() == PairState.PAIRED) {
                    message = R.string.fl_home_pair_done;
                } else {
                    final String pin = PairingManager.generatePinString();
                    runOnUiThread(() -> {
                        if (pairing != attempt || isFinishing() || isDestroyed()) return;
                        attempt.pin = pin;
                        showPairingSheet(attempt);
                    });
                    PairingManager manager = http.getPairingManager();
                    PairState result = manager.pair(http.getServerInfo(true), pin);
                    if (result == PairState.PAIRED) {
                        if (attempt.binder.getComputer(host.uuid) == record) {
                            // Keep the upstream certificate pin and reachability refresh.
                            record.serverCert = manager.getPairedCert();
                            attempt.binder.invalidateStateForComputer(host.uuid);
                            message = R.string.fl_home_pair_done;
                        } else {
                            message = R.string.fl_device_unavailable;
                        }
                    } else if (result == PairState.PIN_WRONG) {
                        message = R.string.fl_pair_wrong_pin;
                    } else if (result == PairState.ALREADY_IN_PROGRESS) {
                        message = R.string.fl_pair_host_busy;
                    } else if (result == PairState.FAILED && host.runningGameId != 0) {
                        message = R.string.fl_pair_active_session;
                    }
                }
            } catch (IOException | XmlPullParserException | RuntimeException e) {
                // Do not expose protocol exceptions or the temporary PIN.
            }

            final int result = message;
            FarLoomEventLog.record("pairing", "request",
                    result == R.string.fl_home_pair_done ? "approved" :
                    result == R.string.fl_pair_wrong_pin ? "rejected" :
                    result == R.string.fl_pair_host_busy ? "busy" :
                    result == R.string.fl_pair_active_session ? "remote_busy" : "failed");
            runOnUiThread(() -> {
                if (pairing != attempt) return;
                if (result == R.string.fl_home_pair_done && attempt.binder.getComputer(host.uuid) == record) {
                    FarLoomRecent.hostAdded(this, host.uuid);
                }
                pairing = null;
                attempt.pin = null;
                if (attempt.sheet != null && pcSheet == attempt.sheet) closePcSheet(attempt.sheet);
                attempt.sheet = null;
                if (inForeground && !isFinishing() && !isDestroyed()) Toast.makeText(this, result, Toast.LENGTH_LONG).show();
                startComputerUpdates();
            });
        }, "FarLoom - PIN pairing").start();
    }

    private void showPairingSheet(PairingAttempt attempt) {
        if (pcSheet != null || attempt.pin == null || !inForeground) return;
        FarLoomSheet sheet = new FarLoomSheet(this, false);
        sheet.push(R.string.fl_pair, R.string.fl_pair_hide, column -> {
            FarLoomSheet.body(column, attempt.nvidiaServer ? R.string.fl_pair_instruction_gamestream : R.string.fl_pair_instruction);
            LinearLayout group = FarLoomSheet.group(column);
            FarLoomSheet.field(group, R.string.fl_detail_device, attempt.deviceName, false);
            TextView pin = FarLoomSheet.field(group, R.string.fl_pair_code, attempt.pin, false);
            pin.setId(R.id.flPairPin);
            pin.setTextDirection(View.TEXT_DIRECTION_LTR);
            pin.setTextSize(30);
        });
        if (showPcSheet(sheet)) attempt.sheet = sheet;
    }

    private void doWakeOnLan(final ComputerDetails computer) {
        if (computer.state == ComputerDetails.State.ONLINE) {
            Toast.makeText(PcView.this, getResources().getString(R.string.wol_pc_online), Toast.LENGTH_SHORT).show();
            return;
        }

        if (computer.macAddress == null) {
            Toast.makeText(PcView.this, getResources().getString(R.string.wol_no_mac), Toast.LENGTH_SHORT).show();
            return;
        }

        new Thread(new Runnable() {
            @Override
            public void run() {
                String message;
                try {
                    WakeOnLanSender.sendWolPacket(computer);
                    message = getResources().getString(R.string.fl_wake_requested);
                } catch (IOException e) {
                    message = getResources().getString(R.string.wol_fail);
                }

                final String toastMessage = message;
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        Toast.makeText(PcView.this, toastMessage, Toast.LENGTH_LONG).show();
                    }
                });
            }
        }).start();
    }

    private void showLookupStatus() {
        if (workbench != null) {
            if (homeUuid != null) renderDeviceHome();
            else workbench.publish();
            return;
        }
        TextView status = findViewById(R.id.flQuickStatus);
        if (status != null) status.setVisibility(quickPending ? View.VISIBLE : View.GONE);
        if (homeUuid != null && findViewById(R.id.flHomePrimary) != null) renderDeviceHome();
    }

    private void renderDeviceHome() {
        FarLoomDeviceAction action = PcGridAdapter.action(homeComputer);
        boolean removed = FarLoomRecent.isRemoved(this, homeUuid);
        if (workbench != null) {
            if (removed && homeAppsPoller != null) stopHomeApps();
            else if (!removed && inForeground) syncHomeApps();
            workbench.publish();
            return;
        }
        TextView name = findViewById(R.id.flHomeName);
        name.setText(homeDeviceName());
        TextView status = findViewById(R.id.flHomeStatus);
        status.setText(removed ? R.string.fl_home_history_removed_device : PcGridAdapter.status(action));
        status.setTextColor(getResources().getColor(removed ? R.color.fl_muted : PcGridAdapter.stateColor(action)));
        TextView hint = findViewById(R.id.flHomeHint);
        boolean unavailable = removed || action == FarLoomDeviceAction.OFFLINE || action == FarLoomDeviceAction.WAKE;
        hint.setVisibility(unavailable ? View.VISIBLE : View.GONE);
        hint.setText(removed ? R.string.fl_home_removed_hint : R.string.fl_home_offline);
        TextView primary = findViewById(R.id.flHomePrimary);
        primary.setText(removed ? R.string.fl_home_readd : quickPending ? R.string.fl_looking_up : PcGridAdapter.primaryLabel(action));
        primary.setEnabled(!quickPending && (removed || (action != FarLoomDeviceAction.CHECKING && action != FarLoomDeviceAction.OFFLINE)));
        findViewById(R.id.flHomeAppSection).setVisibility(!removed && (action == FarLoomDeviceAction.START || action == FarLoomDeviceAction.RESUME)
                ? View.VISIBLE : View.GONE);
        findViewById(R.id.flHomeDetails).setEnabled(homeComputer != null);
        if (removed) { stopHomeApps(); return; }
        syncHomeApps();
    }

    private static ComputerDetails identitySnapshot(ComputerDetails host) {
        ComputerDetails snapshot = new ComputerDetails(host);
        if (host.activeAddress != null) snapshot.activeAddress =
                new ComputerDetails.AddressTuple(host.activeAddress.address, host.activeAddress.port);
        return snapshot;
    }

    private static boolean sameIdentity(ComputerDetails live, ComputerDetails expected) {
        return live != null && expected != null && live.uuid != null && live.uuid.equalsIgnoreCase(expected.uuid) &&
                live.state == ComputerDetails.State.ONLINE && live.pairState == PairState.PAIRED &&
                live.serverCert != null && Objects.equals(live.serverCert, expected.serverCert) &&
                live.activeAddress != null && Objects.equals(live.activeAddress, expected.activeAddress) &&
                live.httpsPort == expected.httpsPort;
    }

    private ThreadPoolExecutor homeWorker(int workers, int queueSize, String name) {
        ThreadPoolExecutor executor = new ThreadPoolExecutor(workers, workers, 10, TimeUnit.SECONDS,
                new LinkedBlockingQueue<>(queueSize), task -> new Thread(() -> {
                    android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_BACKGROUND);
                    task.run();
                }, name), new ThreadPoolExecutor.DiscardOldestPolicy());
        executor.allowCoreThreadTimeOut(true);
        return executor;
    }

    private void cancelHomeArt() {
        ++homeGridVersion;
        for (Future<?> task : homeAssetTasks) task.cancel(true);
        homeAssetTasks.clear();
        if (homeAssetExecutor != null) homeAssetExecutor.purge();
        synchronized (homeAssetStreams) {
            for (InputStream stream : homeAssetStreams) {
                try { stream.close(); } catch (IOException ignored) {}
            }
            homeAssetStreams.clear();
        }
    }

    private void stopHomeApps() {
        ++homeGeneration;
        homeHandler.removeCallbacksAndMessages(null);
        if (homeAppsPoller != null) homeAppsPoller.stop();
        homeAppsPoller = null;
        cancelHomeArt();
        if (homeAssetExecutor != null) homeAssetExecutor.shutdownNow();
        if (homeParseExecutor != null) homeParseExecutor.shutdownNow();
        homeAssetExecutor = homeParseExecutor = null;
        homeRecord = homeIdentity = null;
        homeRawApps = homeRenderedGrid = null;
        homeApps = Collections.emptyList();
        homeAppsReady = homeAppsFailed = false;
    }

    private Set<Integer> hiddenHomeApps() {
        HashSet<Integer> hidden = new HashSet<>();
        for (String id : getSharedPreferences(AppView.HIDDEN_APPS_PREF_FILENAME, MODE_PRIVATE)
                .getStringSet(homeUuid, Collections.emptySet())) {
            try { hidden.add(Integer.parseInt(id)); } catch (NumberFormatException ignored) {}
        }
        return hidden;
    }

    private void syncHomeApps() {
        ComputerDetails current = managerBinder == null || homeUuid == null ? null : managerBinder.getComputer(homeUuid);
        if (!inForeground || pairing != null || current == null || FarLoomRecent.isRemoved(this, homeUuid) || current.state != ComputerDetails.State.ONLINE ||
                current.pairState != PairState.PAIRED || current.activeAddress == null || current.serverCert == null) {
            if (homeAppsPoller != null || homeAssetExecutor != null) stopHomeApps();
            return;
        }
        if (homeRecord != current || !sameIdentity(current, homeIdentity)) {
            stopHomeApps();
            homeRecord = current;
            homeIdentity = identitySnapshot(current);
            homeAssetExecutor = homeWorker(2, 16, "FarLoom - homepage artwork");
            homeParseExecutor = homeWorker(1, 2, "FarLoom - homepage app catalogue");
            homeAppsPoller = managerBinder.createAppListPoller(current);
            homeAppsPoller.start();
            scheduleHomeAppTimeout();
        }
        Set<Integer> hidden = hiddenHomeApps();
        String raw = current.rawAppList;
        if (raw != null && (!Objects.equals(raw, homeRawApps) || !hidden.equals(homeHiddenIds))) {
            homeRawApps = raw;
            homeHiddenIds = hidden;
            final int generation = homeGeneration;
            final int request = ++homeCatalogRequest;
            final ComputerDetails identity = homeIdentity;
            homeParseExecutor.execute(() -> {
                List<NvApp> apps = Collections.emptyList();
                boolean failed = false;
                try { apps = FarLoomQuickApps.catalog(NvHTTP.getAppListByReader(new StringReader(raw)), hidden); }
                catch (IOException | XmlPullParserException | RuntimeException e) { failed = true; }
                final List<NvApp> parsed = apps;
                final boolean invalid = failed;
                runOnUiThread(() -> {
                    if (generation != homeGeneration || request != homeCatalogRequest || !inForeground || !Objects.equals(raw, homeRawApps) ||
                            !sameIdentity(homeComputer, identity)) return;
                    homeApps = parsed;
                    homeAppsReady = !invalid;
                    homeAppsFailed = invalid;
                    homeRenderedGrid = null;
                    renderHomeQuickGrid();
                });
            });
        }
        renderHomeQuickGrid();
    }

    private void scheduleHomeAppTimeout() {
        final int generation = homeGeneration;
        homeHandler.postDelayed(() -> {
            if (generation != homeGeneration || !inForeground || homeAppsReady) return;
            homeAppsFailed = true;
            renderHomeQuickGrid();
        }, NvHTTP.LONG_CONNECTION_TIMEOUT + NvHTTP.READ_TIMEOUT + 3000L);
    }

    private void renderHomeQuickGrid() {
        if (workbench != null) { workbench.publish(); return; }
        LinearLayout grid = findViewById(R.id.flHomeQuickGrid);
        if (grid == null || homeIdentity == null || !inForeground) return;
        TextView status = findViewById(R.id.flHomeQuickStatus);
        boolean review = homeAppsReady && FarLoomQuickApps.requiresReview(this, homeUuid, homeApps);
        status.setVisibility(!homeAppsReady || homeApps.isEmpty() || review ? View.VISIBLE : View.GONE);
        status.setText(homeAppsFailed ? R.string.fl_home_quick_failed : homeAppsReady
                ? review ? R.string.fl_home_quick_review : R.string.fl_home_quick_empty : R.string.fl_home_quick_loading);
        findViewById(R.id.flHomeQuickApps).setEnabled(homeAppsReady && !quickPending);
        findViewById(R.id.flHomeQuickRefresh).setEnabled(!quickPending);
        List<NvApp> visible = FarLoomQuickApps.visible(this, homeUuid, homeApps);
        StringBuilder key = new StringBuilder().append(homeGridColumns).append(':').append(homeAppsReady);
        for (NvApp app : visible) key.append(':').append(app.getAppId()).append('/').append(app.getAppName());
        if (key.toString().equals(homeRenderedGrid)) {
            setHomeCardsEnabled(grid, homeAppsReady && !quickPending);
            return;
        }
        homeRenderedGrid = key.toString();
        cancelHomeArt();
        grid.removeAllViews();
        ArrayList<View> cards = new ArrayList<>();
        for (NvApp app : visible) {
            LinearLayout card = (LinearLayout) LayoutInflater.from(this).inflate(R.layout.fl_home_quick_app, grid, false);
            card.setTag(app);
            card.setEnabled(!quickPending && homeAppsReady);
            card.setContentDescription(getString(R.string.fl_home_quick_launch, app.getAppName()));
            TextView caption = card.findViewById(R.id.flHomeQuickCaption);
            caption.setText(app.getAppName());
            card.setOnClickListener(v -> launchHomeApp(app));
            card.setOnLongClickListener(v -> { showQuickAppActions(app); return true; });
            loadHomeArt(app, card.findViewById(R.id.flHomeQuickIcon));
            cards.add(card);
        }
        LinearLayout add = (LinearLayout) LayoutInflater.from(this).inflate(R.layout.fl_home_quick_app, grid, false);
        add.setId(R.id.flHomeQuickAdd);
        ((ImageView)add.findViewById(R.id.flHomeQuickIcon)).setImageResource(R.drawable.fl_ic_add);
        ((TextView)add.findViewById(R.id.flHomeQuickCaption)).setText(R.string.fl_home_quick_add);
        add.setContentDescription(getString(R.string.fl_home_quick_add));
        add.setEnabled(homeAppsReady && !quickPending);
        add.setOnClickListener(v -> chooseQuickApps());
        cards.add(add);
        for (int i = 0; i < cards.size(); i += homeGridColumns) {
            LinearLayout row = new LinearLayout(this);
            row.setGravity(android.view.Gravity.TOP);
            for (int c = 0; c < homeGridColumns; c++) {
                View card = i + c < cards.size() ? cards.get(i + c) : new View(this);
                row.addView(card, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
            }
            grid.addView(row, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        }
        FarLoomMotion.controls(grid);
    }

    private static void setHomeCardsEnabled(ViewGroup grid, boolean enabled) {
        for (int i = 0; i < grid.getChildCount(); i++) {
            View child = grid.getChildAt(i);
            if (child.getId() == R.id.flHomeQuickItem || child.getId() == R.id.flHomeQuickAdd) child.setEnabled(enabled);
            else if (child instanceof ViewGroup) setHomeCardsEnabled((ViewGroup)child, enabled);
        }
    }

    private void loadHomeArt(NvApp app, ImageView icon) {
        if (homeAssetExecutor == null || homeIdentity == null) return;
        final int generation = homeGeneration, gridVersion = homeGridVersion;
        final ComputerDetails host = homeIdentity, record = homeRecord;
        final ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        icon.setColorFilter(getResources().getColor(R.color.fl_muted));
        homeAssetTasks.add(homeAssetExecutor.submit(() -> {
            if (generation != homeGeneration || gridVersion != homeGridVersion || Thread.currentThread().isInterrupted()) return;
            CachedAppAssetLoader.LoaderTuple tuple = new CachedAppAssetLoader.LoaderTuple(host, app);
            DiskAssetLoader disk = new DiskAssetLoader(getApplicationContext());
            float density = getResources().getDisplayMetrics().density;
            int sample = Math.max(1, (int)(300 / (60 * density)));
            ScaledBitmap bitmap = disk.loadBitmapFromCache(tuple, sample);
            if (bitmap == null && binder != null && binder.getComputer(host.uuid) == record && sameIdentity(record, host) &&
                    generation == homeGeneration && gridVersion == homeGridVersion && !Thread.currentThread().isInterrupted()) {
                InputStream stream = new NetworkAssetLoader(getApplicationContext(), binder.getUniqueId()).getBitmapStream(tuple);
                if (stream != null) {
                    try {
                        synchronized (homeAssetStreams) {
                            if (generation == homeGeneration && gridVersion == homeGridVersion && !Thread.currentThread().isInterrupted()) {
                                homeAssetStreams.add(stream);
                            } else {
                                try { stream.close(); } catch (IOException ignored) {}
                                return;
                            }
                        }
                        disk.populateCacheWithStream(tuple, stream);
                    } finally {
                        homeAssetStreams.remove(stream);
                        try { stream.close(); } catch (IOException ignored) {}
                    }
                    if (!Thread.currentThread().isInterrupted()) bitmap = disk.loadBitmapFromCache(tuple, sample);
                }
            }
            final ScaledBitmap art = bitmap;
            runOnUiThread(() -> {
                if (art == null || generation != homeGeneration || gridVersion != homeGridVersion || !inForeground ||
                        binder != managerBinder || binder.getComputer(host.uuid) != record || !sameIdentity(record, host)) return;
                icon.clearColorFilter();
                icon.setImageBitmap(art.bitmap);
            });
        }));
    }

    private void chooseQuickApps() {
        if (!homeAppsReady || homeIdentity == null || quickPending || pcSheet != null) return;
        final ComputerDetails identity = homeIdentity;
        final ComputerDetails record = homeRecord;
        final int generation = homeGeneration;
        final List<NvApp> selectionCatalog = homeApps;
        final ArrayList<Integer> draft = new ArrayList<>();
        for (NvApp app : FarLoomQuickApps.visible(this, homeUuid, homeApps)) draft.add(app.getAppId());
        FarLoomSheet sheet = new FarLoomSheet(this, false);
        sheet.push(R.string.fl_home_quick_choose, column -> {
            FarLoomSheet.body(column, FarLoomQuickApps.requiresReview(this, homeUuid, homeApps)
                    ? R.string.fl_home_quick_review_hint : R.string.fl_home_quick_choose_hint);
            LinearLayout group = FarLoomSheet.group(column);
            for (NvApp app : selectionCatalog) {
                Button button = FarLoomSheet.action(group, R.id.flHomeQuickPinRow, R.string.fl_home_quick_choose, false, false, v -> {});
                button.setTag(app.getAppId());
                renderPinChoice(button, app, draft.contains(app.getAppId()));
                button.setOnClickListener(v -> {
                    if (draft.contains(app.getAppId())) draft.remove(Integer.valueOf(app.getAppId()));
                    else if (draft.size() < FarLoomQuickApps.MAX_PINNED) draft.add(app.getAppId());
                    else { Toast.makeText(this, R.string.fl_home_quick_max, Toast.LENGTH_SHORT).show(); return; }
                    renderPinChoice(button, app, draft.contains(app.getAppId()));
                });
            }
            FarLoomSheet.action(FarLoomSheet.group(column), R.id.flHomeQuickPinApply, R.string.fl_home_quick_save, false, false, v -> {
                ComputerDetails current = registeredHost(managerBinder, identity.uuid);
                if (generation != homeGeneration || current != record || !sameIdentity(current, identity) || !homeAppsReady) {
                    Toast.makeText(this, R.string.fl_home_quick_changed, Toast.LENGTH_LONG).show();
                    return;
                }
                for (NvApp app : selectionCatalog) {
                    if (draft.contains(app.getAppId()) && FarLoomQuickApps.resolve(app, homeApps) == null) {
                        Toast.makeText(this, R.string.fl_home_quick_changed, Toast.LENGTH_LONG).show();
                        return;
                    }
                }
                FarLoomQuickApps.save(this, homeUuid, draft, homeApps);
                closePcSheet(sheet);
                homeRenderedGrid = null;
                renderHomeQuickGrid();
            });
        });
        showPcSheet(sheet);
    }

    private void renderPinChoice(Button button, NvApp app, boolean selected) {
        button.setText(app.getAppName());
        button.setSelected(selected);
        button.setCompoundDrawablesRelativeWithIntrinsicBounds(0, 0, selected ? R.drawable.flp_check : 0, 0);
        button.setContentDescription(getString(selected ? R.string.fl_home_quick_selected : R.string.fl_home_quick_unselected,
                app.getAppName()));
    }

    private void showQuickAppActions(NvApp selected) {
        if (pcSheet != null || quickPending || homeIdentity == null) return;
        final ComputerDetails identity = homeIdentity, record = homeRecord;
        final int generation = homeGeneration;
        FarLoomSheet sheet = new FarLoomSheet(this, false);
        sheet.push(R.string.fl_quick_apps, column -> {
            FarLoomSheet.field(FarLoomSheet.group(column), R.string.fl_apps, selected.getAppName(), false);
            FarLoomSheet.action(FarLoomSheet.group(column), R.id.flHomeQuickUnpin, R.string.fl_home_quick_remove, false, false, v -> {
                ComputerDetails current = registeredHost(managerBinder, homeUuid);
                if (generation != homeGeneration || current != record || !sameIdentity(current, identity)) {
                    Toast.makeText(this, R.string.fl_home_quick_changed, Toast.LENGTH_SHORT).show();
                    return;
                }
                ArrayList<Integer> ids = new ArrayList<>(FarLoomQuickApps.pinnedIds(this, homeUuid, homeApps));
                ids.remove(Integer.valueOf(selected.getAppId()));
                FarLoomQuickApps.save(this, homeUuid, ids, homeApps);
                closePcSheet(sheet);
                homeRenderedGrid = null;
                renderHomeQuickGrid();
            });
        });
        showPcSheet(sheet);
    }

    private void updateHistoryEntry() {
        View entry = findViewById(R.id.flHomeHistoryEntry);
        if (entry != null) {
            String description = getString(R.string.fl_home_history_entry, FarLoomHistory.read(this).size());
            entry.setContentDescription(description);
            if (Build.VERSION.SDK_INT >= 26) entry.setTooltipText(description);
        }
        if (pcGridAdapter != null && homeUuid == null) pcGridAdapter.setRecentUuid(FarLoomRecent.read(this));
    }

    private ComputerDetails historyHost(String uuid) {
        if (managerBinder == null || FarLoomRecent.isRemoved(this, uuid)) return null;
        ComputerDetails host = managerBinder.getComputer(uuid);
        if (host != null || pcGridAdapter == null) return host;
        for (int i = 0; i < pcGridAdapter.getCount(); i++) {
            Object item = pcGridAdapter.getItem(i);
            if (item instanceof ComputerObject && ((ComputerObject)item).details.uuid.equalsIgnoreCase(uuid)) {
                return managerBinder.getComputer(((ComputerObject)item).details.uuid);
            }
        }
        return null;
    }

    private String historyTime(FarLoomHistory.Entry entry) {
        if (entry.connectedAtMillis == 0) return getString(R.string.fl_home_history_time_unknown);
        Date when = new Date(entry.connectedAtMillis);
        return android.text.format.DateFormat.getDateFormat(this).format(when) + " · " +
                android.text.format.DateFormat.getTimeFormat(this).format(when);
    }

    private void showConnectionHistory() {
        if (pcSheet != null || quickPending || pairing != null) return;
        FarLoomSheet sheet = new FarLoomSheet(this, false);
        sheet.push(R.string.fl_home_history_title, column -> {
            List<FarLoomHistory.Entry> entries = FarLoomHistory.read(this);
            if (entries.isEmpty()) {
                FarLoomSheet.body(column, R.string.fl_home_history_empty);
                return;
            }
            LinearLayout group = FarLoomSheet.group(column);
            for (FarLoomHistory.Entry entry : entries) {
                ComputerDetails host = historyHost(entry.uuid);
                String name = host == null ? entry.uuid : deviceName(host);
                int state = host == null ? managerBinder == null ? R.string.fl_checking
                        : R.string.fl_home_history_removed_device : PcGridAdapter.status(PcGridAdapter.action(host));
                View row = LayoutInflater.from(sheet.getContext()).inflate(R.layout.fl_home_history_row, group, false);
                ((TextView)row.findViewById(R.id.flHomeHistoryName)).setText(name);
                ((TextView)row.findViewById(R.id.flHomeHistoryTime)).setText(historyTime(entry));
                ((TextView)row.findViewById(R.id.flHomeHistoryState)).setText(state);
                row.setContentDescription(name + "，" + historyTime(entry) + "，" + getString(state));
                row.setTag(entry);
                row.setOnClickListener(v -> showHistoryRecord(sheet, entry));
                group.addView(row);
            }
            FarLoomSheet.action(FarLoomSheet.group(column), R.id.flHomeHistoryClear, R.string.fl_home_history_clear,
                    true, true, v -> showHistoryClear(sheet));
        });
        showPcSheet(sheet);
    }

    private void showHistoryRecord(FarLoomSheet sheet, FarLoomHistory.Entry entry) {
        sheet.push(R.string.fl_home_history_record, column -> {
            ComputerDetails host = historyHost(entry.uuid);
            LinearLayout details = FarLoomSheet.group(column);
            FarLoomSheet.field(details, R.string.fl_detail_device, host == null ? entry.uuid : deviceName(host), false);
            FarLoomSheet.field(details, R.string.fl_home_history_time, historyTime(entry), false);
            FarLoomSheet.field(details, R.string.fl_detail_state,
                    getString(host == null ? R.string.fl_home_history_removed_device : PcGridAdapter.status(PcGridAdapter.action(host))), false);
            LinearLayout group = FarLoomSheet.group(column);
            FarLoomSheet.action(group, R.id.flHomeHistoryOpen, R.string.fl_home_history_open, true, false, v -> {
                ComputerDetails current = historyHost(entry.uuid);
                if (current == null || !inForeground) {
                    Toast.makeText(this, R.string.fl_device_unavailable, Toast.LENGTH_SHORT).show();
                    return;
                }
                closePcSheet(sheet);
                openDeviceHome(current);
            }).setEnabled(host != null);
            FarLoomSheet.action(group, R.id.flHomeHistoryRemove, R.string.fl_home_history_remove, false, true, v -> {
                FarLoomHistory.remove(this, entry);
                updateHistoryEntry();
                sheet.goBack();
            });
        });
    }

    private void showHistoryClear(FarLoomSheet sheet) {
        sheet.push(R.string.fl_home_history_clear_title, column -> {
            FarLoomSheet.body(column, R.string.fl_home_history_clear_detail);
            LinearLayout group = FarLoomSheet.group(column);
            FarLoomSheet.action(group, R.id.flPanelCancel, R.string.fl_panel_cancel, false, false, v -> sheet.goBack());
            FarLoomSheet.action(group, R.id.flPanelConfirm, R.string.fl_home_history_clear, false, true, v -> {
                FarLoomHistory.clear(this);
                updateHistoryEntry();
                sheet.goBack();
            });
        });
    }

    private void openSettings() {
        startActivity(new Intent(this, FarLoomPreferences.class));
    }

    private void openHomeApps(boolean manage) {
        ComputerDetails host = registeredHost(managerBinder, homeUuid);
        if (host == null) return;
        if (host.state != ComputerDetails.State.ONLINE || host.pairState != PairState.PAIRED) {
            Toast.makeText(this, R.string.fl_device_unavailable, Toast.LENGTH_SHORT).show();
            return;
        }
        doAppList(host, false, manage);
    }

    private void showDeviceDetails(ComputerDetails host) {
        FarLoomSheet sheet = new FarLoomSheet(this, false);
        pushDeviceDetails(sheet, host);
        showPcSheet(sheet);
    }

    private int deviceState(ComputerDetails host) {
        return host.state == ComputerDetails.State.ONLINE ? R.string.fl_detail_online
                : host.state == ComputerDetails.State.OFFLINE ? R.string.fl_offline : R.string.fl_checking;
    }

    private void pushDeviceDetails(FarLoomSheet sheet, ComputerDetails host) {
        ComputerDetails snapshot = new ComputerDetails(host);
        sheet.push(R.string.fl_details, column -> {
            LinearLayout group = showDeviceIdentity(column, snapshot);
            if (snapshot.activeAddress != null) {
                FarLoomSheet.field(group, snapshot.state == ComputerDetails.State.ONLINE
                                ? R.string.fl_detail_address : R.string.fl_detail_last_address,
                        snapshot.activeAddress.toString(), true);
            } else if (snapshot.manualAddress != null) {
                FarLoomSheet.field(group, R.string.fl_detail_saved_address, snapshot.manualAddress.toString(), true);
            }
            int pairing = snapshot.pairState == PairState.PAIRED ? R.string.fl_detail_paired
                    : snapshot.pairState == PairState.NOT_PAIRED ? R.string.fl_detail_unpaired : R.string.fl_detail_pair_unknown;
            FarLoomSheet.field(group, R.string.fl_detail_pairing, getString(pairing), false);
        });
    }

    private LinearLayout showDeviceIdentity(LinearLayout column, ComputerDetails host) {
        LinearLayout group = FarLoomSheet.group(column);
        FarLoomSheet.field(group, R.string.fl_detail_device, deviceName(host), false);
        FarLoomSheet.field(group, R.string.fl_detail_state, getString(deviceState(host)), false);
        return group;
    }

    private void pushConfirmation(FarLoomSheet sheet, String deviceName, int title, int message,
                                  int confirm, boolean destructive, Runnable action) {
        sheet.push(title, column -> {
            FarLoomSheet.body(column, message);
            LinearLayout group = FarLoomSheet.group(column);
            FarLoomSheet.field(group, R.string.fl_detail_device, deviceName, false);
            FarLoomSheet.action(group, R.id.flPanelCancel, R.string.fl_panel_cancel, false, false, v -> sheet.goBack());
            FarLoomSheet.action(group, R.id.flPanelConfirm, confirm, false, destructive, v -> {
                closePcSheet(sheet);
                action.run();
            });
        });
    }

    private boolean showPcSheet(FarLoomSheet sheet) {
        if (pcSheet != null || !inForeground || isFinishing() || isDestroyed()) return false;
        pcSheet = sheet;
        sheet.setOnDismissListener(dialog -> {
            if (pcSheet == sheet) pcSheet = null;
            if (pairing != null && pairing.sheet == sheet) {
                FarLoomEventLog.record("pairing", "sheet", "hidden");
                pairing.sheet = null;
            }
        });
        sheet.show();
        return true;
    }

    private void closePcSheet(FarLoomSheet sheet) {
        if (pcSheet == sheet) pcSheet = null;
        sheet.dismiss();
    }

    private ComputerDetails registeredHost(ComputerManagerService.ComputerManagerBinder binder, String uuid) {
        if (!inForeground || isFinishing() || isDestroyed()) return null;
        if (FarLoomRecent.isRemoved(this, uuid)) {
            Toast.makeText(this, R.string.fl_home_removed_hint, Toast.LENGTH_SHORT).show();
            return null;
        }
        ComputerDetails host = binder == null || binder != managerBinder || uuid == null ? null : binder.getComputer(uuid);
        if (host == null) Toast.makeText(this, R.string.fl_device_unavailable, Toast.LENGTH_SHORT).show();
        return host;
    }

    private boolean pairingInProgress(ComputerDetails selected) {
        if (pairing == null) return false;
        if (pairing.uuid.equals(selected.uuid) && pairing.pin != null) showPairingSheet(pairing);
        else Toast.makeText(this, R.string.fl_pair_working, Toast.LENGTH_SHORT).show();
        return true;
    }

    private void pushDeviceRename(FarLoomSheet sheet, ComputerManagerService.ComputerManagerBinder binder,
                                  ComputerDetails record, String epoch) {
        final String uuid = record.uuid;
        final String previous = FarLoomHistory.nameOverride(this, uuid);
        sheet.push(R.string.fl_device_rename, column -> {
            EditText input = new EditText(column.getContext());
            input.setId(R.id.flDeviceNameInput);
            input.setSingleLine();
            input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
            input.setImeOptions(EditorInfo.IME_ACTION_DONE);
            input.setFilters(new InputFilter[] { new InputFilter.LengthFilter(FarLoomHistory.MAX_DEVICE_NAME_LENGTH) });
            input.setHint(R.string.fl_detail_device);
            input.setText(previous == null ? record.name : previous);
            input.setSelectAllOnFocus(true);
            column.addView(input, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

            Runnable save = () -> {
                String name = input.getText().toString().trim();
                if (!FarLoomHistory.validDeviceName(name)) {
                    input.setError(getString(R.string.fl_device_name_invalid));
                    input.requestFocus();
                    return;
                }
                if (registeredHost(binder, uuid) != record || !FarLoomHistory.renameHost(this, uuid, epoch, previous, name)) {
                    closePcSheet(sheet);
                    Toast.makeText(this, R.string.fl_device_unavailable, Toast.LENGTH_SHORT).show();
                    return;
                }
                closePcSheet(sheet);
                pcGridAdapter.rebuildRows();
                if (homeUuid == null) updateLibraryActions();
                else renderDeviceHome();
            };
            LinearLayout group = FarLoomSheet.group(column);
            FarLoomSheet.action(group, R.id.flPanelCancel, R.string.fl_panel_cancel, false, false, v -> sheet.goBack());
            FarLoomSheet.action(group, R.id.flPanelConfirm, R.string.fl_device_name_save, false, false, v -> save.run());
            input.setOnEditorActionListener((view, action, event) -> {
                if (action != EditorInfo.IME_ACTION_DONE) return false;
                save.run();
                return true;
            });
        });
    }

    private void showDeviceActions(ComputerDetails selected) {
        if (pcSheet != null || pairingInProgress(selected)) return;
        invalidateQuickRequest();
        final ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        final ComputerDetails record = registeredHost(binder, selected.uuid);
        if (record == null) return;
        final ComputerDetails host = new ComputerDetails(record);
        final String connectionEpoch = FarLoomRecent.beginConnection(this, host.uuid);
        if (connectionEpoch == null) return;
        final boolean online = host.state == ComputerDetails.State.ONLINE;
        final boolean paired = host.pairState == PairState.PAIRED;
        FarLoomSheet sheet = new FarLoomSheet(this, false);
        sheet.push(R.string.fl_device_actions, column -> {
            showDeviceIdentity(column, host);
            LinearLayout group = FarLoomSheet.group(column);
            FarLoomSheet.action(group, R.id.flDeviceMenuDetails, R.string.fl_details, true, false,
                    v -> pushDeviceDetails(sheet, host));
            FarLoomSheet.action(group, R.id.flDeviceMenuRename, R.string.fl_device_rename, true, false,
                    v -> pushDeviceRename(sheet, binder, record, connectionEpoch));
            if (online && paired) {
                FarLoomSheet.action(group, R.id.flDeviceMenuApps, R.string.fl_apps, true, false, v -> {
                    ComputerDetails current = registeredHost(binder, host.uuid);
                    if (current != record || current.state != ComputerDetails.State.ONLINE || current.pairState != PairState.PAIRED) {
                        if (current != null) Toast.makeText(this, R.string.fl_device_unavailable, Toast.LENGTH_SHORT).show();
                        return;
                    }
                    closePcSheet(sheet);
                    doAppList(current, false, true);
                });
                if (host.runningGameId != 0) {
                    FarLoomSheet.action(group, R.id.flDeviceMenuResume, R.string.fl_resume, true, false,
                            v -> pushConfirmation(sheet, deviceName(host), R.string.fl_busy_title, R.string.fl_busy_detail,
                                    R.string.fl_resume, false, () -> runSelectedSession(binder, record, host, false, connectionEpoch)));
                }
            } else if (online && host.activeAddress != null) {
                FarLoomSheet.action(group, R.id.flDeviceMenuPair, R.string.fl_pair, false, false, v -> {
                    if (registeredHost(binder, host.uuid) != record) return;
                    closePcSheet(sheet);
                    doPair(host);
                });
            } else if (!online && host.macAddress != null) {
                FarLoomSheet.action(group, R.id.flDeviceMenuWake, R.string.fl_wake, false, false, v -> {
                    ComputerDetails current = registeredHost(binder, host.uuid);
                    if (current != record) return;
                    closePcSheet(sheet);
                    doWakeOnLan(new ComputerDetails(current));
                });
            }

            LinearLayout utilities = FarLoomSheet.group(column);
            FarLoomSheet.action(utilities, R.id.flDeviceMenuNetwork, R.string.fl_device_network_test, false, false, v -> {
                closePcSheet(sheet);
                ServerHelper.doNetworkTest(this);
            });
            if (!online || host.nvidiaServer) {
                FarLoomSheet.action(utilities, R.id.flDeviceMenuLegacy, R.string.fl_device_legacy_help, true, false, v -> {
                    closePcSheet(sheet);
                    HelpLauncher.launchGameStreamEolFaq(this);
                });
            }

            LinearLayout management = FarLoomSheet.group(column);
            if (online && paired && host.runningGameId != 0) {
                FarLoomSheet.action(management, R.id.flDeviceMenuQuit, R.string.fl_quit, true, true,
                        v -> pushConfirmation(sheet, deviceName(host), R.string.fl_quit_title, R.string.fl_quit_message,
                                R.string.fl_quit, true, () -> runSelectedSession(binder, record, host, true, connectionEpoch)));
            }
            FarLoomSheet.action(management, R.id.flDeviceMenuRemove, R.string.fl_remove, true, true,
                    v -> pushConfirmation(sheet, deviceName(host), R.string.fl_remove_title, R.string.fl_remove_message,
                            R.string.fl_remove, true, () -> {
                                if (!ActivityManager.isUserAMonkey() && registeredHost(binder, host.uuid) == record) {
                                    removeComputer(record);
                                }
                            }));
        });
        showPcSheet(sheet);
    }

    private void runSelectedSession(ComputerManagerService.ComputerManagerBinder binder, ComputerDetails record,
                                    ComputerDetails selected, boolean quit, String connectionEpoch) {
        if (!FarLoomRecent.isCurrentConnection(this, selected.uuid, connectionEpoch)) {
            Toast.makeText(this, R.string.fl_device_unavailable, Toast.LENGTH_LONG).show();
            return;
        }
        ComputerDetails current = registeredHost(binder, selected.uuid);
        if (current == null) return;
        ComputerDetails snapshot = new ComputerDetails(current);
        if (current != record || snapshot.state != ComputerDetails.State.ONLINE || snapshot.pairState != PairState.PAIRED ||
                snapshot.activeAddress == null || snapshot.serverCert == null || !Objects.equals(snapshot.serverCert, selected.serverCert) ||
                !FarLoomLaunch.mayQuit(snapshot.runningGameId, selected.runningGameId)) {
            Toast.makeText(this, R.string.fl_session_changed, Toast.LENGTH_LONG).show();
            return;
        }
        NvApp target = new NvApp(getString(R.string.fl_current_session), selected.runningGameId, false);
        if (quit) ServerHelper.doQuit(this, snapshot, target, binder, null, connectionEpoch);
        else ServerHelper.doStart(this, target, snapshot, binder, true, 0, connectionEpoch);
    }

    private void openAddressForm() {
        if (this instanceof FarLoomWorkbench.Container) {
            adding = true; addressError = ""; workbench.publish(); return;
        }
        startActivity(new Intent(this, AddComputerManually.class));
    }

    private void cancelAddress() {
        if (addressLookup != null) addressLookup.interrupt();
        addressLookup = null;
    }

    private boolean addAddress(String value) {
        if (addressLookup != null || managerBinder == null) return false;
        java.net.URI address = com.limelight.preferences.FarLoomManualAddress.parse(value.trim());
        if (address == null) { addressError = getString(R.string.fl_address_invalid); workbench.publish(); return true; }
        ComputerDetails details = new ComputerDetails();
        details.manualAddress = new ComputerDetails.AddressTuple(address.getHost(),
                address.getPort() < 0 ? NvHTTP.DEFAULT_HTTP_PORT : address.getPort());
        ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        addressError = "";
        addressLookup = new Thread(() -> {
            Thread request = Thread.currentThread();
            boolean found;
            try { found = binder.addComputerBlocking(details); }
            catch (InterruptedException ignored) { return; }
            catch (IllegalArgumentException invalid) { found = false; }
            final boolean accepted = found;
            runOnUiThread(() -> {
                if (addressLookup != request || isDestroyed()) return;
                addressLookup = null;
                if (accepted && binder == managerBinder) {
                    FarLoomRecent.hostAdded(this, details.uuid); adding = false; homeUuid = null; homeComputer = null;
                } else addressError = getString(R.string.fl_address_unreachable);
                workbench.publish();
            });
        }, "FarLoom address");
        addressLookup.start(); workbench.publish(); return true;
    }

    private void performPrimary(ComputerDetails host) {
        if (quickPending || host == null || pairingInProgress(host)) return;
        if (FarLoomRecent.isRemoved(this, host.uuid)) { openAddressForm(); return; }
        switch (PcGridAdapter.action(host)) {
            case PAIR: doPair(host); break;
            case WAKE: doWakeOnLan(host); break;
            case START: case RESUME: quickConnect(host); break;
            default: break;
        }
    }

    private void invalidateQuickRequest() {
        ++quickGeneration;
        quickPending = false;
        showLookupStatus();
    }

    private void launchHomeApp(NvApp app) {
        if (homeIdentity == null || !homeAppsReady || pcSheet != null || quickPending) return;
        ComputerDetails current = registeredHost(managerBinder, homeUuid);
        if (!sameIdentity(current, homeIdentity) || FarLoomQuickApps.resolve(app, homeApps) == null) {
            Toast.makeText(this, R.string.fl_home_quick_changed, Toast.LENGTH_LONG).show();
            return;
        }
        quickConnect(current, app);
    }

    private void quickConnect(ComputerDetails selected) { quickConnect(selected, null); }

    private void quickConnect(ComputerDetails selected, NvApp selectedApp) {
        if (quickPending) return;
        final ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        if (binder == null) {
            Toast.makeText(this, R.string.error_manager_not_running, Toast.LENGTH_SHORT).show();
            return;
        }
        final ComputerDetails record = registeredHost(binder, selected.uuid);
        if (record == null) return;
        final ComputerDetails host = identitySnapshot(selected);
        final NvApp chosenApp = ServerHelper.snapshotApp(selectedApp);
        final String connectionEpoch = FarLoomRecent.beginConnection(this, host.uuid);
        if (connectionEpoch == null) return;
        if (!sameIdentity(record, host)) {
            Toast.makeText(this, R.string.fl_identity_changed, Toast.LENGTH_LONG).show();
            return;
        }
        final int generation = ++quickGeneration;
        quickPending = true;
        showLookupStatus();
        new Thread(() -> {
            NvApp target = null;
            boolean resume = false;
            boolean otherAppRunning = false;
            int error = 0;
            try {
                ServerHelper.AppCatalog catalog = ServerHelper.readAppCatalog(this, host, binder, connectionEpoch);
                if (catalog == null) {
                    error = R.string.fl_identity_changed;
                } else if (chosenApp != null) {
                    target = catalog.resolve(chosenApp);
                    if (target == null) error = R.string.fl_home_quick_changed;
                    else if (catalog.computer.runningGameId != 0 && catalog.computer.runningGameId != target.getAppId()) otherAppRunning = true;
                    else resume = catalog.computer.runningGameId == target.getAppId();
                } else if (catalog.computer.runningGameId != 0) {
                    resume = true;
                    target = catalog.runningApp();
                } else {
                    target = FarLoomLaunch.findDesktop(catalog.apps);
                }
            } catch (IOException | XmlPullParserException | RuntimeException e) {
                error = R.string.fl_lookup_failed;
            }
            final NvApp app = target;
            final boolean resumeOnly = resume;
            final boolean occupied = otherAppRunning;
            final int errorMessage = error;
            runOnUiThread(() -> {
                if (generation != quickGeneration || isFinishing() || !inForeground) return;
                quickPending = false;
                showLookupStatus();
                if (binder != managerBinder || !FarLoomRecent.isCurrentConnection(this, host.uuid, connectionEpoch) || binder.getComputer(host.uuid) != record || !sameIdentity(record, host)) {
                    Toast.makeText(this, R.string.fl_home_quick_changed, Toast.LENGTH_LONG).show();
                    return;
                }
                if (errorMessage != 0) {
                    Toast.makeText(this, errorMessage, Toast.LENGTH_LONG).show();
                } else if (app == null) {
                    Toast.makeText(this, R.string.fl_choose_app, Toast.LENGTH_LONG).show();
                    doAppList(host, false, true);
                } else if (occupied) {
                    FarLoomSheet sheet = new FarLoomSheet(this, false);
                    pushConfirmation(sheet, deviceName(host), R.string.fl_home_quick_app_busy_title,
                            R.string.fl_home_quick_app_busy_detail, R.string.fl_home_quick_open_apps, false, () -> {
                                ComputerDetails current = registeredHost(binder, host.uuid);
                                if (current == record && sameIdentity(current, host)) doAppList(current, false, true);
                            });
                    showPcSheet(sheet);
                } else if (resumeOnly) {
                    FarLoomSheet sheet = new FarLoomSheet(this, false);
                    pushConfirmation(sheet, deviceName(host), R.string.fl_busy_title, R.string.fl_busy_detail, R.string.fl_resume, false, () -> {
                        ComputerDetails current = registeredHost(binder, host.uuid);
                        if (current == record && sameIdentity(current, host) && FarLoomRecent.isCurrentConnection(this, host.uuid, connectionEpoch)) {
                            ServerHelper.doStart(this, app, identitySnapshot(current), binder, true, 0, connectionEpoch);
                        }
                    });
                    showPcSheet(sheet);
                } else {
                    ServerHelper.doStart(this, app, identitySnapshot(record), binder, false, 0, connectionEpoch);
                }
            });
        }, "FarLoom - resolve host session").start();
    }

    private void doAppList(ComputerDetails computer, boolean newlyPaired, boolean showHiddenGames) {
        if (FarLoomRecent.isRemoved(this, computer.uuid)) {
            Toast.makeText(this, R.string.fl_home_removed_hint, Toast.LENGTH_SHORT).show();
            return;
        }
        if (computer.state == ComputerDetails.State.OFFLINE) {
            Toast.makeText(PcView.this, getResources().getString(R.string.error_pc_offline), Toast.LENGTH_SHORT).show();
            return;
        }
        if (managerBinder == null) {
            Toast.makeText(PcView.this, getResources().getString(R.string.error_manager_not_running), Toast.LENGTH_LONG).show();
            return;
        }
        String connectionEpoch = FarLoomRecent.beginConnection(this, computer.uuid);
        if (connectionEpoch == null) {
            Toast.makeText(this, R.string.fl_device_unavailable, Toast.LENGTH_SHORT).show();
            return;
        }

        Intent i = new Intent(this, AppView.class);
        i.putExtra(AppView.NAME_EXTRA, deviceName(computer));
        i.putExtra(AppView.UUID_EXTRA, computer.uuid);
        i.putExtra(AppView.CONNECTION_EPOCH_EXTRA, connectionEpoch);
        i.putExtra(AppView.NEW_PAIR_EXTRA, newlyPaired);
        i.putExtra(AppView.SHOW_HIDDEN_APPS_EXTRA, showHiddenGames);
        startActivity(i);
    }

    private void removeComputer(ComputerDetails details) {
        FarLoomRecent.forget(this, details.uuid);
        managerBinder.removeComputer(details);
        FarLoomQuickApps.forgetHost(this, details.uuid);
        pcGridAdapter.setRecentUuid(FarLoomRecent.read(this));
        updateHistoryEntry();

        new DiskAssetLoader(this).deleteAssetsForComputer(details.uuid);

        // Delete hidden games preference value
        getSharedPreferences(AppView.HIDDEN_APPS_PREF_FILENAME, MODE_PRIVATE)
                .edit()
                .remove(details.uuid)
                .apply();

        shortcutHelper.disableComputerShortcut(details, getString(R.string.scut_deleted_pc));
        pcGridAdapter.removeComputer(details.uuid);
        updateLibraryActions();
    }

    private void updateLibraryActions() {
        if (workbench != null) { workbench.publish(); return; }
        if (homeUuid != null || noPcFoundLayout == null || libraryAddButton == null) return;
        boolean empty = pcGridAdapter.getCount() == 0;
        noPcFoundLayout.setVisibility(empty ? View.VISIBLE : View.GONE);
        libraryAddButton.setVisibility(empty ? View.GONE : View.VISIBLE);
    }

    private void updateComputer(ComputerDetails details) {
        if (homeUuid != null) {
            if (homeUuid.equalsIgnoreCase(details.uuid)) {
                homeComputer = new ComputerDetails(details);
                renderDeviceHome();
            }
            return;
        }
        if (FarLoomRecent.isRemoved(this, details.uuid)) {
            pcGridAdapter.removeComputer(details.uuid);
            updateLibraryActions();
            return;
        }
        pcGridAdapter.updateComputer(new ComputerDetails(details));
        updateLibraryActions();
    }

    @Override
    public int getAdapterFragmentLayoutId() {
        return R.layout.fl_device_list;
    }

    @Override
    public void receiveAbsListView(AbsListView listView) {
        listView.setAdapter(pcGridAdapter);
        listView.setOnItemClickListener((parent, row, position, id) -> {
            ComputerDetails selected = row == null ? null : (ComputerDetails) row.getTag(R.id.flDeviceRow);
            if (selected == null || quickPending || pcSheet != null || pairingInProgress(selected)) return;
            openDeviceHome(selected);
        });
        listView.setOnItemLongClickListener((parent, row, position, id) -> {
            openDeviceActionsForRow(row);
            return true; // AbsListView must not fall back to a context menu or dispatch a row tap on release.
        });
        listView.setOnKeyListener(new View.OnKeyListener() {
            private boolean menuDown;

            @Override
            public boolean onKey(View view, int keyCode, KeyEvent event) {
                if (event.getAction() == KeyEvent.ACTION_DOWN) {
                    if (event.getRepeatCount() == 0) {
                        menuDown = keyCode == KeyEvent.KEYCODE_MENU || (keyCode == KeyEvent.KEYCODE_F10 && event.isShiftPressed());
                    }
                    return menuDown && (keyCode == KeyEvent.KEYCODE_MENU || keyCode == KeyEvent.KEYCODE_F10);
                }
                if (event.getAction() != KeyEvent.ACTION_UP || !menuDown ||
                        (keyCode != KeyEvent.KEYCODE_MENU && keyCode != KeyEvent.KEYCODE_F10)) return false;
                menuDown = false;
                if (!event.isCanceled()) openDeviceActionsForRow(listView.getSelectedView());
                return true;
            }
        });
    }

    private void openDeviceActionsForRow(View row) {
        ComputerDetails selected = row == null ? null : (ComputerDetails) row.getTag(R.id.flDeviceRow);
        if (selected != null) showDeviceActions(selected);
    }

    private void openDeviceHome(ComputerDetails selected) {
        ComputerDetails current = registeredHost(managerBinder, selected.uuid);
        if (current == null) return;
        if (this instanceof FarLoomWorkbench.Container) {
            homeUuid = current.uuid; homeComputer = current; renderDeviceHome(); return;
        }
        Intent home = new Intent(this, FarLoomDeviceHome.class);
        home.putExtra(HOME_UUID, current.uuid);
        home.putExtra(AppView.NAME_EXTRA, deviceName(current));
        startActivity(home);
    }

    public static class ComputerObject {
        public ComputerDetails details;

        public ComputerObject(ComputerDetails details) {
            if (details == null) {
                throw new IllegalArgumentException("details must not be null");
            }
            this.details = details;
        }

        @Override
        public String toString() {
            return details.name;
        }
    }
}
