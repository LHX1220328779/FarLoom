package com.limelight;


import com.limelight.binding.PlatformBinding;
import com.limelight.binding.audio.AndroidAudioRenderer;
import com.limelight.binding.input.ControllerHandler;
import com.limelight.binding.input.KeyboardTranslator;
import com.limelight.binding.input.FarLoomRemoteKeys;
import com.limelight.binding.input.capture.InputCaptureManager;
import com.limelight.binding.input.capture.InputCaptureProvider;
import com.limelight.binding.input.touch.NativeTouchContext;
import com.limelight.binding.input.touch.RelativeTouchContext;
import com.limelight.binding.input.driver.UsbDriverService;
import com.limelight.binding.input.evdev.EvdevListener;
import com.limelight.binding.input.touch.TouchContext;
import com.limelight.binding.input.virtual_controller.VirtualController;
import com.limelight.binding.video.CrashListener;
import com.limelight.binding.video.MediaCodecDecoderRenderer;
import com.limelight.binding.video.MediaCodecHelper;
import com.limelight.binding.video.VideoOutputListener;
import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.NvConnectionListener;
import com.limelight.nvstream.StreamConfiguration;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.FarLoomDisplays;
import com.limelight.nvstream.http.NvApp;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.input.ControllerPacket;
import com.limelight.nvstream.input.KeyboardPacket;
import com.limelight.nvstream.input.MouseButtonPacket;
import com.limelight.nvstream.jni.MoonBridge;
import com.limelight.preferences.GlPreferences;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.preferences.FarLoomVideoOptions;
import com.limelight.ui.GameGestures;
import com.limelight.ui.StreamView;
import com.limelight.utils.Dialog;
import com.limelight.utils.ShortcutHelper;
import com.limelight.utils.SpinnerDialog;
import com.limelight.utils.UiHelper;

import android.annotation.SuppressLint;
import android.annotation.TargetApi;
import android.app.PictureInPictureParams;
import android.app.Service;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ClipboardManager;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.hardware.input.InputManager;
import android.media.AudioManager;
import android.net.ConnectivityManager;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Bundle;
import android.graphics.drawable.Drawable;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.os.IBinder;
import android.util.DisplayMetrics;
import android.util.Rational;
import android.view.Display;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.ViewConfiguration;
import android.view.LayoutInflater;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.View;
import android.view.View.OnGenericMotionListener;
import android.view.View.OnSystemUiVisibilityChangeListener;
import android.view.View.OnTouchListener;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.FrameLayout;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.Switch;
import android.widget.SeekBar;
import com.limelight.ui.FarLoomGestures;
import com.limelight.ui.FarLoomMotion;
import com.limelight.ui.FarLoomRecent;
import com.limelight.ui.FarLoomSheet;
import com.limelight.ui.FarLoomKeyBar;
import com.limelight.ui.FarLoomSessionLayout;
import com.limelight.ui.FarLoomSessionQuality;
import com.limelight.ui.FarLoomSessionRail;
import com.limelight.ui.FarLoomSessionDisplays;
import com.limelight.ui.FarLoomSessionAudio;
import com.limelight.ui.FarLoomOperationControls;
import com.limelight.ui.FarLoomMouseControls;
import com.limelight.ui.FarLoomInputViewport;
import android.view.inputmethod.InputMethodManager;
import android.widget.TextView;
import android.widget.Toast;

import java.io.ByteArrayInputStream;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.security.cert.CertificateException;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.Locale;


public class Game extends FarLoomActivity implements SurfaceHolder.Callback,
        OnGenericMotionListener, OnTouchListener, NvConnectionListener, EvdevListener,
        OnSystemUiVisibilityChangeListener, GameGestures, StreamView.InputCallbacks,
        VideoOutputListener, UsbDriverService.UsbDriverStateListener, View.OnKeyListener {
    private int lastButtonState = 0;

    // Only 2 touches are supported
    private final TouchContext[] touchContextMap = new TouchContext[2];
    private long threeFingerDownTime = 0;
    private boolean awaitFreshTouch;
    private View sessionTools;
    private FarLoomSheet sessionMenu;
    private int loggedConnectionStatus = Integer.MIN_VALUE;
    private boolean showKeyboardAfterSheet;
    private FarLoomKeyBar keyboardControls;
    private boolean imeVisible;
    private boolean inputAreaOpen, keyboardInputMode = true, inputEditorNeedsRestart = true;
    private boolean inputModeHidePending;
    private boolean inputViewportPosted;
    private final FarLoomInputViewport inputViewport = new FarLoomInputViewport();
    private android.view.ViewTreeObserver.OnGlobalLayoutListener keyboardLayoutListener;
    private FarLoomSessionLayout sessionLayout;
    private boolean showHoldOverlay;
    private boolean singleFingerScroll;
    private Button singleFingerScrollButton;
    private FarLoomSessionRail sessionBar;
    private FarLoomSessionDisplays sessionDisplays;
    private FarLoomSessionAudio sessionAudio;
    private com.limelight.ui.FarLoomSessionBitrate sessionBitrate;
    private Switch automaticBitrateSwitch;
    private TextView bitrateStatus;
    private Switch hostPlaybackSwitch;
    private TextView hostPlaybackStatus;
    private LinearLayout displayChoices;
    private boolean displayRequestFailed;
    private FarLoomMouseControls mouseControls;
    private boolean tabletTouch, nativeTouchSupported, virtualMouse, showPointerButtons;
    private volatile boolean sessionViewOnly;
    private int tabletFingers;
    private boolean tabletDragging, tabletSingleScroll, tabletScrollPositioned;
    private double tabletZoomSteps;
    private double pointerRemainderX, pointerRemainderY;
    private View rightModifier;
    private boolean rightHeld, rightArmed, rightUsed;
    private final FarLoomGestures.TwoFinger multiTouch = new FarLoomGestures.TwoFinger();
    private final FarLoomGestures.OneFingerDrag oneFingerDrag = new FarLoomGestures.OneFingerDrag();
    private final FarLoomGestures.FingerSet directFingers = new FarLoomGestures.FingerSet();
    private final FarLoomGestures.Viewport viewport = new FarLoomGestures.Viewport();
    private long zoomFingerDownTime;
    private float firstFingerX, firstFingerY;
    private long firstFingerDownTime;
    private boolean secondFingerClickAllowed, twoFingerClickHeld;
    private final Runnable releaseTwoFingerClick = () -> {
        twoFingerClickHeld = false;
        sendMouseButton(MouseButtonPacket.BUTTON_RIGHT, false);
    };
    private int zoomTapX, zoomTapY;
    private int scrollAnchorX, scrollAnchorY;
    private boolean contentScrollGesture, scrollTargeted, scrollAnchorVisible;

    private static final int REFERENCE_HORIZ_RES = 1280;
    private static final int REFERENCE_VERT_RES = 720;
    private static final int POINTER_SPEED_MIN = 50;
    private static final int POINTER_SPEED_MAX = 300;
    private static final int POINTER_SPEED_STEP = 25;
    private static final String POINTER_SPEED_PREF = "pointer_speed_percent";
    private static final String EXTRA_VIEW_ONLY = "FarLoomViewOnly";

    private static final int STYLUS_DOWN_DEAD_ZONE_DELAY = 100;
    private static final int STYLUS_DOWN_DEAD_ZONE_RADIUS = 20;

    private static final int STYLUS_UP_DEAD_ZONE_DELAY = 150;
    private static final int STYLUS_UP_DEAD_ZONE_RADIUS = 50;

    private static final int THREE_FINGER_TAP_THRESHOLD = 300;

    private ControllerHandler controllerHandler;
    private KeyboardTranslator keyboardTranslator;
    private VirtualController virtualController;

    private PreferenceConfiguration prefConfig;
    private SharedPreferences tombstonePrefs;
    private SharedPreferences sessionPrefs;
    private AndroidAudioRenderer audioRenderer;
    private boolean sessionMuted;
    private int sessionVolume = 100;
    private int pointerSpeedPercent;
    private String lastPerformanceText;
    private TextView statsDetailView;
    private boolean enterPipAfterSheet;

    private NvConnection conn;
    private FarLoomRemoteKeys remoteKeys;
    private int sentMouseButtons;
    private boolean hasStreamed;
    private boolean foreground;
    private volatile boolean stopRequested, stopComplete;
    private Intent pendingRestart;
    private String lastConnectionMessage;
    private SpinnerDialog spinner;
    private boolean displayedFailureDialog = false;
    private boolean connecting = false;
    private boolean connected = false;
    private boolean autoEnterPip = false;
    private boolean surfaceCreated = false;
    private boolean attemptedConnection = false;
    private static final long VIDEO_STALL_MS = 5000, FIRST_DECODED_FRAME_MS = 15000;
    private final Handler videoWatchHandler = new Handler(Looper.getMainLooper());
    private final Runnable videoWatch = this::checkVideoProgress;
    private long videoWatchStartedMs;
    private long videoRecoveryFrameMs = -1;
    private int suppressPipRefCount = 0;
    private String pcName;
    private String connectionUuid;
    private String connectionEpoch;
    private String appName;
    private NvApp app;
    private float desiredRefreshRate;

    private InputCaptureProvider inputCaptureProvider;
    private int modifierFlags = 0;
    private boolean grabbedInput = true;
    private boolean cursorVisible = false;
    private boolean waitingForAllModifiersUp = false;
    private int specialKeyCode = KeyEvent.KEYCODE_UNKNOWN;
    private StreamView streamView;
    private long lastAbsTouchUpTime = 0;
    private long lastAbsTouchDownTime = 0;
    private float lastAbsTouchUpX, lastAbsTouchUpY;
    private float lastAbsTouchDownX, lastAbsTouchDownY;

    private boolean isHidingOverlays;
    private TextView notificationOverlayView;
    private int requestedNotificationOverlayVisibility = View.GONE;
    private TextView performanceOverlayView;

    private MediaCodecDecoderRenderer decoderRenderer;
    private boolean reportedCrash;

    private WifiManager.WifiLock highPerfWifiLock;
    private WifiManager.WifiLock lowLatencyWifiLock;

    private boolean connectedToUsbDriverService = false;
    private ServiceConnection usbDriverServiceConnection = new ServiceConnection() {
        @Override
        public void onServiceConnected(ComponentName componentName, IBinder iBinder) {
            UsbDriverService.UsbDriverBinder binder = (UsbDriverService.UsbDriverBinder) iBinder;
            binder.setListener(controllerHandler);
            binder.setStateListener(Game.this);
            binder.start();
            connectedToUsbDriverService = true;
        }

        @Override
        public void onServiceDisconnected(ComponentName componentName) {
            connectedToUsbDriverService = false;
        }
    };

    public static final String EXTRA_HOST = "Host";
    public static final String EXTRA_PORT = "Port";
    public static final String EXTRA_HTTPS_PORT = "HttpsPort";
    public static final String EXTRA_APP_NAME = "AppName";
    public static final String EXTRA_APP_ID = "AppId";
    public static final String EXTRA_UNIQUEID = "UniqueId";
    public static final String EXTRA_PC_UUID = "UUID";
    public static final String EXTRA_CONNECTION_EPOCH = "FarLoomConnectionEpoch";
    public static final String EXTRA_PC_NAME = "PcName";
    public static final String EXTRA_APP_HDR = "HDR";
    public static final String EXTRA_SERVER_CERT = "ServerCert";
    public static final String EXTRA_RESUME_ONLY = "FarLoomResumeOnly";
    public static final String EXTRA_CONFIRMED_QUIT_ID = "FarLoomConfirmedQuitId";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        UiHelper.setLocale(this);

        // We don't want a title bar
        requestWindowFeature(Window.FEATURE_NO_TITLE);

        // Full-screen
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);

        // If we're going to use immersive mode, we want to have
        // the entire screen
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_LAYOUT_STABLE |
                        View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION |
                        View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN);

        // Listen for UI visibility events
        getWindow().getDecorView().setOnSystemUiVisibilityChangeListener(this);

        // Change volume button behavior
        setVolumeControlStream(AudioManager.STREAM_MUSIC);

        // Inflate the content
        setContentView(R.layout.activity_game);

        // Start the spinner
        spinner = SpinnerDialog.displayDialog(this, getResources().getString(R.string.conn_establishing_title),
                getResources().getString(R.string.conn_establishing_msg), true);

        // Read the stream preferences
        prefConfig = PreferenceConfiguration.readPreferences(this);
        sessionPrefs = getSharedPreferences("FarLoomSession", MODE_PRIVATE);
        showHoldOverlay = sessionPrefs.getBoolean("hold_button", false);
        singleFingerScroll = sessionPrefs.getBoolean("single_finger_scroll", false);
        sessionMuted = sessionPrefs.getBoolean("muted", false);
        sessionVolume = Math.max(0, Math.min(100, sessionPrefs.getInt("volume", 100)));
        pointerSpeedPercent = sessionPrefs.getInt(POINTER_SPEED_PREF, 100);
        tabletTouch = sessionPrefs.getBoolean("tablet_touch", false);
        virtualMouse = sessionPrefs.getBoolean("virtual_mouse", false);
        showPointerButtons = sessionPrefs.getBoolean("show_pointer_buttons", true);
        sessionViewOnly = getIntent().getBooleanExtra(EXTRA_VIEW_ONLY, false);
        tombstonePrefs = Game.this.getSharedPreferences("DecoderTombstone", 0);

        // Enter landscape unless we're on a square screen
        setPreferredOrientationForCurrentDisplay();

        // Listen for non-touch events on the game surface
        streamView = findViewById(R.id.surfaceView);
        sessionTools = railAction(R.id.flSessionTools, R.drawable.fl_ic_settings, () -> showSessionTools(false));
        singleFingerScrollButton = railAction(R.id.flsSingleFingerScroll, R.drawable.fl_ic_scroll,
                this::toggleSingleFingerScroll);
        singleFingerScrollButton.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host, AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.setClassName("android.widget.ToggleButton");
                info.setCheckable(true);
                info.setChecked(singleFingerScroll);
            }
            @Override public void onInitializeAccessibilityEvent(View host, AccessibilityEvent event) {
                super.onInitializeAccessibilityEvent(host, event);
                event.setClassName("android.widget.ToggleButton");
                event.setChecked(singleFingerScroll);
            }
        });
        updateSingleFingerScrollButton();
        railAction(R.id.flSessionKeyboard, R.drawable.fl_ic_keyboard, this::requestSessionKeyboard);
        railAction(R.id.flSessionDesktop, R.drawable.fl_monitor, () -> sendDesktopShortcut(true));
        railAction(R.id.flSessionWindows, R.drawable.fl_ic_windows, () -> sendDesktopShortcut(false));
        sessionBar = findViewById(R.id.flSessionBar);
        keyboardControls = findViewById(R.id.flSessionKeyBar);
        keyboardControls.setActions(new FarLoomKeyBar.Actions() {
            public void key(int code) { sendSessionKey(code); }
            public void shortcut(int code, int modifiers) {
                if (streamView.hasComposingText()) {
                    Toast.makeText(Game.this, R.string.fls_finish_composition, Toast.LENGTH_SHORT).show();
                    return;
                }
                if (!textInputAvailable()) return;
                sendSessionKey(code, modifiers);
            }
            public void modifier(int mask) {
                if (!streamView.toggleKeyModifier(mask)) Toast.makeText(Game.this, R.string.fls_finish_composition, Toast.LENGTH_SHORT).show();
                updateKeyboardControls();
            }
            public boolean inputMode(boolean keyboard) { return changeSessionInputMode(keyboard); }
            public void hide() { hideSessionKeyboard(); }
        });
        rightModifier = findViewById(R.id.flRightModifier);
        rightModifier.setOnClickListener(v -> {
            rightArmed = !rightArmed;
            FarLoomEventLog.record("stream", "right_button", rightArmed ? "armed" : "disarmed");
            updateRightModifier();
        });
        rightModifier.setOnTouchListener(this::onRightModifierTouch);
        sessionLayout = findViewById(R.id.flSessionLayout);
        sessionLayout.setControls(sessionBar, keyboardControls, rightModifier);
        mouseControls = new FarLoomMouseControls(this, new FarLoomMouseControls.Actions() {
            public void move(float dx, float dy) { moveFloatingPointer(dx, dy); }
            public void button(byte button, boolean down) {
                if (down && !textInputAvailable()) return;
                sendMouseButton(button, down);
                String key = button == MouseButtonPacket.BUTTON_LEFT ? "left" :
                        button == MouseButtonPacket.BUTTON_RIGHT ? "right" : "middle";
                FarLoomEventLog.record("stream", "mouse_button", key + (down ? "_down" : "_up"));
            }
            public void scroll(short delta) {
                if (textInputAvailable()) conn.sendMouseHighResScroll(delta);
            }
        });
        sessionLayout.addView(mouseControls, sessionLayout.indexOfChild(findViewById(R.id.flSessionNotices)),
                new android.widget.FrameLayout.LayoutParams(-1, -1));
        sessionLayout.setOnVisibleVideoChangedListener(() -> {
            mouseControls.setUsableArea(sessionLayout.getVisibleVideoRect());
            scheduleInputViewport();
        });
        installSessionInsets();
        streamView.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob) -> {
            if (l != ol || t != ot || r != or || b != ob) {
                cancelFingerInput();
                if (inputAreaOpen) scheduleInputViewport();
                else if (viewport.scale != 1) resetZoom();
            }
        });
        streamView.setOnGenericMotionListener(this);
        streamView.setOnKeyListener(this);
        streamView.setInputCallbacks(this);

        // Listen for touch events on the background touch view to enable trackpad mode
        // to work on areas outside of the StreamView itself. We use a separate View
        // for this rather than just handling it at the Activity level, because that
        // allows proper touch splitting, which the OSC relies upon.
        View backgroundTouchView = findViewById(R.id.backgroundTouchView);
        backgroundTouchView.setOnTouchListener(this);

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            // Request unbuffered input event dispatching for all input classes we handle here.
            // Without this, input events are buffered to be delivered in lock-step with VBlank,
            // artificially increasing input latency while streaming.
            streamView.requestUnbufferedDispatch(
                    InputDevice.SOURCE_CLASS_BUTTON | // Keyboards
                    InputDevice.SOURCE_CLASS_JOYSTICK | // Gamepads
                    InputDevice.SOURCE_CLASS_POINTER | // Touchscreens and mice (w/o pointer capture)
                    InputDevice.SOURCE_CLASS_POSITION | // Touchpads
                    InputDevice.SOURCE_CLASS_TRACKBALL // Mice (pointer capture)
            );
            backgroundTouchView.requestUnbufferedDispatch(
                    InputDevice.SOURCE_CLASS_BUTTON | // Keyboards
                    InputDevice.SOURCE_CLASS_JOYSTICK | // Gamepads
                    InputDevice.SOURCE_CLASS_POINTER | // Touchscreens and mice (w/o pointer capture)
                    InputDevice.SOURCE_CLASS_POSITION | // Touchpads
                    InputDevice.SOURCE_CLASS_TRACKBALL // Mice (pointer capture)
            );
        }

        notificationOverlayView = findViewById(R.id.notificationOverlay);

        performanceOverlayView = findViewById(R.id.performanceOverlay);

        inputCaptureProvider = InputCaptureManager.getInputCaptureProvider(this, this);

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            streamView.setOnCapturedPointerListener(new View.OnCapturedPointerListener() {
                @Override
                public boolean onCapturedPointer(View view, MotionEvent motionEvent) {
                    return handleMotionEvent(view, motionEvent);
                }
            });
        }

        // Keep historical selections visible, but never start their media session.
        if (com.limelight.preferences.FarLoomVideoMode.match(prefConfig.width, prefConfig.height) == null) {
            rejectStreamRequest(getString(R.string.fls_resolution_selection_required));
            return;
        }

        // Warn the user if they're on a metered connection
        ConnectivityManager connMgr = (ConnectivityManager) getSystemService(Context.CONNECTIVITY_SERVICE);
        if (connMgr.isActiveNetworkMetered()) {
            displayTransientMessage(getResources().getString(R.string.conn_metered));
        }

        // Make sure Wi-Fi is fully powered up
        WifiManager wifiMgr = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
        try {
            highPerfWifiLock = wifiMgr.createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "Moonlight High Perf Lock");
            highPerfWifiLock.setReferenceCounted(false);
            highPerfWifiLock.acquire();

            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                lowLatencyWifiLock = wifiMgr.createWifiLock(WifiManager.WIFI_MODE_FULL_LOW_LATENCY, "Moonlight Low Latency Lock");
                lowLatencyWifiLock.setReferenceCounted(false);
                lowLatencyWifiLock.acquire();
            }
        } catch (SecurityException e) {
            // Some Samsung Galaxy S10+/S10e devices throw a SecurityException from
            // WifiLock.acquire() even though we have android.permission.WAKE_LOCK in our manifest.
            e.printStackTrace();
        }

        appName = Game.this.getIntent().getStringExtra(EXTRA_APP_NAME);
        pcName = Game.this.getIntent().getStringExtra(EXTRA_PC_NAME);
        connectionUuid = getIntent().getStringExtra(EXTRA_PC_UUID);
        connectionEpoch = getIntent().getStringExtra(EXTRA_CONNECTION_EPOCH);
        if (!FarLoomRecent.isCurrentConnection(this, connectionUuid, connectionEpoch)) {
            rejectStreamRequest(getString(R.string.fls_host_removed));
            return;
        }

        String host = Game.this.getIntent().getStringExtra(EXTRA_HOST);
        int port = Game.this.getIntent().getIntExtra(EXTRA_PORT, NvHTTP.DEFAULT_HTTP_PORT);
        int httpsPort = Game.this.getIntent().getIntExtra(EXTRA_HTTPS_PORT, 0); // 0 is treated as unknown
        int appId = Game.this.getIntent().getIntExtra(EXTRA_APP_ID, StreamConfiguration.INVALID_APP_ID);
        String uniqueId = Game.this.getIntent().getStringExtra(EXTRA_UNIQUEID);
        boolean appSupportsHdr = Game.this.getIntent().getBooleanExtra(EXTRA_APP_HDR, false);
        byte[] derCertData = Game.this.getIntent().getByteArrayExtra(EXTRA_SERVER_CERT);

        app = new NvApp(appName != null ? appName : "app", appId, appSupportsHdr);

        X509Certificate serverCert = null;
        try {
            if (derCertData != null) {
                serverCert = (X509Certificate) CertificateFactory.getInstance("X.509")
                        .generateCertificate(new ByteArrayInputStream(derCertData));
            }
        } catch (CertificateException e) {
            e.printStackTrace();
        }

        if (appId == StreamConfiguration.INVALID_APP_ID) {
            finish();
            return;
        }

        // Initialize the MediaCodec helper before creating the decoder
        GlPreferences glPrefs = GlPreferences.readPreferences(this);
        MediaCodecHelper.initialize(this, glPrefs.glRenderer);

        // Check if the user has enabled HDR
        boolean willStreamHdr = false;
        if (prefConfig.enableHdr) {
            // Start our HDR checklist
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                Display display = getWindowManager().getDefaultDisplay();
                Display.HdrCapabilities hdrCaps = display.getHdrCapabilities();

                // We must now ensure our display is compatible with HDR10
                if (hdrCaps != null) {
                    // getHdrCapabilities() returns null on Lenovo Lenovo Mirage Solo (vega), Android 8.0
                    for (int hdrType : hdrCaps.getSupportedHdrTypes()) {
                        if (hdrType == Display.HdrCapabilities.HDR_TYPE_HDR10) {
                            willStreamHdr = true;
                            break;
                        }
                    }
                }

                if (!willStreamHdr) {
                    rejectStreamRequest(getString(R.string.fls_hdr_display));
                    return;
                }
            }
            else {
                rejectStreamRequest(getString(R.string.fls_hdr_display));
                return;
            }
        }

        // Check if the user has enabled performance stats overlay
        if (prefConfig.enablePerfOverlay) {
            performanceOverlayView.setVisibility(View.VISIBLE);
        }

        if (!MediaCodecDecoderRenderer.supportsRequestedResolution(prefConfig.videoFormat, willStreamHdr,
                prefConfig.width, prefConfig.height, prefConfig.fps)) {
            rejectStreamRequest(getString(R.string.fls_resolution_device));
            return;
        }

        decoderRenderer = new MediaCodecDecoderRenderer(
                this,
                prefConfig,
                new CrashListener() {
                    @Override
                    public void notifyCrash(Exception e) {
                        // The MediaCodec instance is going down due to a crash
                        // let's tell the user something when they open the app again

                        // We must use commit because the app will crash when we return from this function
                        tombstonePrefs.edit().putInt("CrashCount", tombstonePrefs.getInt("CrashCount", 0) + 1).commit();
                        reportedCrash = true;
                    }
                },
                tombstonePrefs.getInt("CrashCount", 0),
                connMgr.isActiveNetworkMetered(),
                willStreamHdr,
                glPrefs.glRenderer,
                this);

        // Don't stream HDR if the decoder can't support it
        if (willStreamHdr && !decoderRenderer.isHevcMain10Hdr10Supported() && !decoderRenderer.isAv1Main10Supported()) {
            rejectStreamRequest(getString(R.string.fls_hdr_decoder));
            return;
        }

        // Display a message to the user if HEVC was forced on but we still didn't find a decoder
        if (prefConfig.videoFormat == PreferenceConfiguration.FormatOption.FORCE_HEVC && !decoderRenderer.isHevcSupported()) {
            rejectStreamRequest(getString(R.string.fls_codec_decoder, "HEVC"));
            return;
        }

        // Display a message to the user if AV1 was forced on but we still didn't find a decoder
        if (prefConfig.videoFormat == PreferenceConfiguration.FormatOption.FORCE_AV1 && !decoderRenderer.isAv1Supported()) {
            rejectStreamRequest(getString(R.string.fls_codec_decoder, "AV1"));
            return;
        }

        // H.264 is always supported
        int supportedVideoFormats = MoonBridge.VIDEO_FORMAT_H264;
        if (decoderRenderer.isHevcSupported()) {
            supportedVideoFormats |= MoonBridge.VIDEO_FORMAT_H265;
            if (willStreamHdr && decoderRenderer.isHevcMain10Hdr10Supported()) {
                supportedVideoFormats |= MoonBridge.VIDEO_FORMAT_H265_MAIN10;
            }
        }
        if (decoderRenderer.isAv1Supported()) {
            supportedVideoFormats |= MoonBridge.VIDEO_FORMAT_AV1_MAIN8;
            if (willStreamHdr && decoderRenderer.isAv1Main10Supported()) {
                supportedVideoFormats |= MoonBridge.VIDEO_FORMAT_AV1_MAIN10;
            }
        }

        // An explicit codec/HDR request is a constraint, not permission to fall back.
        if (prefConfig.videoFormat == PreferenceConfiguration.FormatOption.FORCE_H264)
            supportedVideoFormats &= MoonBridge.VIDEO_FORMAT_MASK_H264;
        else if (prefConfig.videoFormat == PreferenceConfiguration.FormatOption.FORCE_HEVC)
            supportedVideoFormats &= MoonBridge.VIDEO_FORMAT_MASK_H265;
        else if (prefConfig.videoFormat == PreferenceConfiguration.FormatOption.FORCE_AV1)
            supportedVideoFormats &= MoonBridge.VIDEO_FORMAT_MASK_AV1;
        if (willStreamHdr) supportedVideoFormats &= MoonBridge.VIDEO_FORMAT_MASK_10BIT;
        if (supportedVideoFormats == 0) {
            rejectStreamRequest(getString(R.string.fls_hdr_decoder));
            return;
        }

        int gamepadMask = ControllerHandler.getAttachedControllerMask(this);
        if (!prefConfig.multiController) {
            // Always set gamepad 1 present for when multi-controller is
            // disabled for games that don't properly support detection
            // of gamepads removed and replugged at runtime.
            gamepadMask = 1;
        }
        if (prefConfig.onscreenController) {
            // If we're using OSC, always set at least gamepad 1.
            gamepadMask |= 1;
        }

        // Set to the optimal mode for streaming
        float displayRefreshRate = prepareDisplayForRendering();
        LimeLog.info("Display refresh rate: "+displayRefreshRate);

        // If the user requested frame pacing using a capped FPS, we will need to change our
        // desired FPS setting here in accordance with the active display refresh rate.
        int roundedRefreshRate = Math.round(displayRefreshRate);
        int chosenFrameRate = prefConfig.fps;
        if (prefConfig.framePacing == PreferenceConfiguration.FRAME_PACING_CAP_FPS) {
            if (prefConfig.fps >= roundedRefreshRate) {
                if (prefConfig.fps > roundedRefreshRate + 3) {
                    // Use frame drops when rendering above the screen frame rate
                    prefConfig.framePacing = PreferenceConfiguration.FRAME_PACING_BALANCED;
                    LimeLog.info("Using drop mode for FPS > Hz");
                } else if (roundedRefreshRate <= 49) {
                    // Let's avoid clearly bogus refresh rates and fall back to legacy rendering
                    prefConfig.framePacing = PreferenceConfiguration.FRAME_PACING_BALANCED;
                    LimeLog.info("Bogus refresh rate: " + roundedRefreshRate);
                }
                else {
                    chosenFrameRate = roundedRefreshRate - 1;
                    LimeLog.info("Adjusting FPS target for screen to " + chosenFrameRate);
                }
            }
        }

        StreamConfiguration config = new StreamConfiguration.Builder()
                .setResolution(prefConfig.width, prefConfig.height)
                .setLaunchRefreshRate(prefConfig.fps)
                .setRefreshRate(chosenFrameRate)
                .setApp(app)
                .setLaunchIntent(getIntent().getBooleanExtra(EXTRA_RESUME_ONLY, false),
                        getIntent().getIntExtra(EXTRA_CONFIRMED_QUIT_ID, 0))
                .setExpectedHostUuid(connectionUuid)
                .setTargetGuard(() -> FarLoomRecent.isCurrentConnection(getApplicationContext(), connectionUuid, connectionEpoch))
                .setBitrate(prefConfig.bitrate)
                .setAutomaticBitrate(prefConfig.automaticBitrate)
                .setEnableSops(prefConfig.enableSops)
                .enableLocalAudioPlayback(prefConfig.playHostAudio)
                .setMaxPacketSize(1392)
                .setRemoteConfiguration(StreamConfiguration.STREAM_CFG_AUTO) // NvConnection will perform LAN and VPN detection
                .setSupportedVideoFormats(supportedVideoFormats)
                .setAttachedGamepadMask(gamepadMask)
                .setClientRefreshRateX100((int)(displayRefreshRate * 100))
                .setAudioConfiguration(prefConfig.audioConfiguration)
                .setColorSpace(decoderRenderer.getPreferredColorSpace())
                .setColorRange(decoderRenderer.getPreferredColorRange())
                .setPersistGamepadsAfterDisconnect(!prefConfig.multiController)
                .build();

        if (FarLoomEventLog.enabled()) {
            FarLoomEventLog.record("stream", "configuration",
                    "width=" + prefConfig.width + " height=" + prefConfig.height
                            + " request_fps=" + prefConfig.fps + " client_fps=" + chosenFrameRate
                            + " bitrate_kbps=" + prefConfig.bitrate);
        }

        // Initialize the connection
        conn = new NvConnection(getApplicationContext(),
                new ComputerDetails.AddressTuple(host, port),
                httpsPort, uniqueId, config,
                PlatformBinding.getCryptoProvider(this), serverCert);
        conn.setInputEnabled(!sessionViewOnly);
        remoteKeys = new FarLoomRemoteKeys((key, down, modifiers, flags) ->
                conn.sendKeyboardInput(key, down ? KeyboardPacket.KEY_DOWN : KeyboardPacket.KEY_UP, modifiers, flags));
        controllerHandler = new ControllerHandler(this, conn, this, prefConfig);
        audioRenderer = new AndroidAudioRenderer(this, prefConfig.enableAudioFx);
        audioRenderer.setVolume(sessionMuted ? 0f : sessionVolume / 100f);
        keyboardTranslator = new KeyboardTranslator();
        final X509Certificate displayCertificate = serverCert;
        sessionBitrate = new com.limelight.ui.FarLoomSessionBitrate(prefConfig.bitrate,
                prefConfig.automaticBitrate, new com.limelight.ui.FarLoomSessionBitrate.Source() {
                    private NvHTTP http;
                    public int[] read() throws Exception {
                        if (http == null) http = new NvHTTP(new ComputerDetails.AddressTuple(host, port),
                                httpsPort, uniqueId, displayCertificate, PlatformBinding.getCryptoProvider(getApplicationContext()));
                        return http.getFarLoomBitrate(connectionUuid, appId);
                    }
                }, new com.limelight.ui.FarLoomSessionBitrate.Actions() {
                    public boolean valid() { return connected && !stopRequested && !isFinishing() &&
                            FarLoomRecent.isCurrentConnection(Game.this, connectionUuid, connectionEpoch); }
                    public void send(int percent) { conn.sendBitratePercent(percent); }
                    public void changed() { updateBitrateControl(); }
                    public long received() { return decoderRenderer.getNetworkFrames(); }
                    public long missing() { return decoderRenderer.getNetworkMissing(); }
                    public long lastDecoded() { return decoderRenderer.getLastDecodedFrameMs(); }
                    public int rtt() { return (int) (MoonBridge.getEstimatedRttInfo() >>> 32); }
                });
        sessionAudio = new FarLoomSessionAudio(new FarLoomSessionAudio.Source() {
                    private NvHTTP http;
                    public int read() throws Exception {
                        if (http == null) http = new NvHTTP(new ComputerDetails.AddressTuple(host, port),
                                httpsPort, uniqueId, displayCertificate, PlatformBinding.getCryptoProvider(getApplicationContext()));
                        return http.getFarLoomAudio(connectionUuid, appId);
                    }
                },
                new FarLoomSessionAudio.Actions() {
                    public boolean valid() { return connected && !stopRequested && !isFinishing() &&
                            FarLoomRecent.isCurrentConnection(Game.this, connectionUuid, connectionEpoch); }
                    public void send(boolean enabled) {
                        FarLoomEventLog.record("stream", "host_audio", enabled ? "enable_requested" : "disable_requested");
                        conn.sendHostPlayback(enabled);
                    }
                    public void changed(int actual, boolean busy, boolean failed) {
                        if (!busy && !failed && actual >= 0) {
                            prefConfig.playHostAudio = actual == 1;
                            PreferenceConfiguration.saveHostAudio(Game.this, prefConfig.playHostAudio);
                            FarLoomEventLog.record("stream", "host_audio", actual == 1 ? "enabled_confirmed_live" : "disabled_confirmed_live");
                        }
                        updateHostPlaybackControl(actual, busy, failed);
                    }
                });
        sessionDisplays = new FarLoomSessionDisplays(
                new FarLoomSessionDisplays.Source() {
                    private NvHTTP http;
                    public FarLoomDisplays read() throws Exception {
                        if (http == null) http = new NvHTTP(new ComputerDetails.AddressTuple(host, port),
                                httpsPort, uniqueId, displayCertificate, PlatformBinding.getCryptoProvider(getApplicationContext()));
                        return http.getFarLoomDisplays(connectionUuid, appId);
                    }
                },
                new FarLoomSessionDisplays.Actions() {
                    public boolean valid() {
                        return connected && foreground && !stopRequested && !isFinishing() && !isHidingOverlays &&
                                FarLoomRecent.isCurrentConnection(Game.this, connectionUuid, connectionEpoch);
                    }
                    public boolean switchTo(int index) { return switchHostDisplay(index); }
                    public void changed(FarLoomDisplays inventory, boolean busy, boolean failed) {
                        displayRequestFailed = failed;
                        updateDisplayControls();
                        if (failed) Toast.makeText(Game.this, R.string.fls_displays_failed, Toast.LENGTH_LONG).show();
                    }
                });

        InputManager inputManager = (InputManager) getSystemService(Context.INPUT_SERVICE);
        inputManager.registerInputDeviceListener(keyboardTranslator, null);

        installTouchMode(prefConfig.touchscreenTrackpad);

        if (prefConfig.onscreenController) {
            // create virtual onscreen controller
            virtualController = new VirtualController(controllerHandler,
                    (FrameLayout)streamView.getParent(),
                    this);
            virtualController.refreshLayout();
            virtualController.show();
        }

        if (prefConfig.usbDriver) {
            // Start the USB driver
            bindService(new Intent(this, UsbDriverService.class),
                    usbDriverServiceConnection, Service.BIND_AUTO_CREATE);
        }

        if (!decoderRenderer.isAvcSupported()) {
            if (spinner != null) {
                spinner.dismiss();
                spinner = null;
            }

            // If we can't find an AVC decoder, we can't proceed
            Dialog.displayDialog(this, getResources().getString(R.string.conn_error_title),
                    "This device or ROM doesn't support hardware accelerated H.264 playback.", true);
            return;
        }

        // The connection will be started when the surface gets created
        streamView.getHolder().addCallback(this);
    }

    private void setPreferredOrientationForCurrentDisplay() {
        int orientation = sessionPrefs == null ? -1 : sessionPrefs.getInt("orientation", -1);
        if (orientation == ActivityInfo.SCREEN_ORIENTATION_FULL_USER || orientation == ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE
                || orientation == ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT) {
            setRequestedOrientation(orientation);
            return;
        }
        Display display = getWindowManager().getDefaultDisplay();

        // For semi-square displays, we use more complex logic to determine which orientation to use (if any)
        if (PreferenceConfiguration.isSquarishScreen(display)) {
            int desiredOrientation = Configuration.ORIENTATION_UNDEFINED;

            // OSC doesn't properly support portrait displays, so don't use it in portrait mode by default
            if (prefConfig.onscreenController) {
                desiredOrientation = Configuration.ORIENTATION_LANDSCAPE;
            }

            // For native resolution, we will lock the orientation to the one that matches the specified resolution
            if (PreferenceConfiguration.isNativeResolution(prefConfig.width, prefConfig.height)) {
                if (prefConfig.width > prefConfig.height) {
                    desiredOrientation = Configuration.ORIENTATION_LANDSCAPE;
                }
                else {
                    desiredOrientation = Configuration.ORIENTATION_PORTRAIT;
                }
            }

            if (desiredOrientation == Configuration.ORIENTATION_LANDSCAPE) {
                setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE);
            }
            else if (desiredOrientation == Configuration.ORIENTATION_PORTRAIT) {
                setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT);
            }
            else {
                // If we don't have a reason to lock to portrait or landscape, allow any orientation
                setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_FULL_USER);
            }
        }
        else {
            // For regular displays, we always request landscape
            setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE);
        }
    }

    private void cancelFingerInput() {
        if (tabletFingers != 0) {
            conn.sendTouchEvent(MoonBridge.LI_TOUCH_EVENT_CANCEL_ALL, 0, 0, 0, 0, 0, 0, MoonBridge.LI_ROT_UNKNOWN);
            tabletFingers = 0;
        }
        directFingers.reset();
        cancelFingerGesture();
    }

    private void cancelFingerGesture() {
        inputViewport.cancelTap();
        multiTouch.end();
        cancelTwoFingerClick();
        oneFingerDrag.cancel();
        if (tabletDragging) {
            sendMouseButton(MouseButtonPacket.BUTTON_LEFT, false);
            tabletDragging = false;
        }
        tabletSingleScroll = false;
        for (TouchContext context : touchContextMap) {
            if (context != null) {
                context.cancelTouch();
                context.setPointerCount(0);
            }
        }
        threeFingerDownTime = 0;
        awaitFreshTouch = true;
    }

    private void installTouchMode(boolean trackpad) {
        cancelFingerInput();
        prefConfig.touchscreenTrackpad = trackpad;
        for (int i = 0; i < touchContextMap.length; i++) {
            if (trackpad) {
                RelativeTouchContext relative = new RelativeTouchContext(conn, i,
                        REFERENCE_HORIZ_RES, REFERENCE_VERT_RES, streamView, prefConfig);
                relative.setPointerSpeed(pointerSpeedPercent / 100f);
                if (showPointerButtons) relative.setMoveOnly();
                touchContextMap[i] = relative;
            } else {
                touchContextMap[i] = new NativeTouchContext(conn, i, streamView);
            }
        }
    }

    private void moveFloatingPointer(float dx, float dy) {
        if (!textInputAvailable()) return;
        int width = streamView.getWidth(), height = streamView.getHeight();
        if (width == 0 || height == 0) return;
        double speed = pointerSpeedPercent / 100.0;
        double x = dx * REFERENCE_HORIZ_RES / width * speed + pointerRemainderX;
        double y = dy * REFERENCE_VERT_RES / height * speed + pointerRemainderY;
        short wholeX = (short) x, wholeY = (short) y;
        pointerRemainderX = x - wholeX;
        pointerRemainderY = y - wholeY;
        if (wholeX == 0 && wholeY == 0) return;
        if (prefConfig.absoluteMouseMode) conn.sendMouseMoveAsMousePosition(wholeX, wholeY, (short) width, (short) height);
        else conn.sendMouseMove(wholeX, wholeY);
    }

    private Button railAction(int id, int iconId, Runnable action) {
        Button button = findViewById(id);
        Drawable icon = getDrawable(iconId).mutate();
        int size = Math.round(20 * getResources().getDisplayMetrics().density);
        icon.setBounds(0, 0, size, size);
        icon.setTintList(button.getTextColors());
        button.setCompoundDrawables(null, icon, null, null);
        button.setContentDescription(button.getText());
        button.setHorizontallyScrolling(false);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) button.setTooltipText(button.getText());
        button.setOnClickListener(v -> action.run());
        return button;
    }

    private void toggleSingleFingerScroll() {
        if (!textInputAvailable() || tabletTouchActive()) return;
        cancelFingerInput();
        singleFingerScroll = !singleFingerScroll;
        FarLoomEventLog.record("stream", "single_finger_scroll", singleFingerScroll ? "enabled" : "disabled");
        sessionPrefs.edit().putBoolean("single_finger_scroll", singleFingerScroll).apply();
        updateSingleFingerScrollButton();
    }

    private void updateSingleFingerScrollButton() {
        if (singleFingerScrollButton == null) return;
        singleFingerScrollButton.setSelected(singleFingerScroll);
        String description = getString(singleFingerScroll
                ? R.string.fls_single_finger_scroll_on : R.string.fls_single_finger_scroll_off);
        singleFingerScrollButton.setContentDescription(description);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) singleFingerScrollButton.setTooltipText(description);
    }

    private void sendDesktopShortcut(boolean showDesktop) {
        FarLoomEventLog.record("stream", showDesktop ? "show_desktop" : "show_windows", "requested");
        if (!textInputAvailable()) return;
        if (modifierFlags != 0 || waitingForAllModifiersUp || specialKeyCode != KeyEvent.KEYCODE_UNKNOWN) {
            Toast.makeText(this, R.string.fl_release_modifiers, Toast.LENGTH_SHORT).show();
            return;
        }
        // Ubuntu 22.04 GNOME defaults: Super+D shows the desktop; Super alone opens the overview.
        cancelFingerInput();
        keyboardEvent(true, (short)KeyEvent.KEYCODE_META_LEFT);
        try {
            if (showDesktop) {
                keyboardEvent(true, (short)KeyEvent.KEYCODE_D);
                keyboardEvent(false, (short)KeyEvent.KEYCODE_D);
            }
        } finally {
            keyboardEvent(false, (short)KeyEvent.KEYCODE_META_LEFT);
        }
    }

    private void showSessionTools(boolean confirmExit) {
        if (!connected || isFinishing() || isHidingOverlays || sessionMenu != null) return;
        FarLoomEventLog.record("stream", "menu", confirmExit ? "disconnect_confirmation" : "opened");
        releaseRemoteInputs();
        rightHeld = false;
        rightModifier.setPressed(false);
        updateRightModifier();
        FarLoomSheet sheet = new FarLoomSheet(this, true);
        sessionMenu = sheet;
        FarLoomSessionQuality quality = new FarLoomSessionQuality(this, sheet,
                MediaCodecHelper.findProbableSafeDecoder("video/hevc", -1) != null,
                MediaCodecHelper.findProbableSafeDecoder("video/av01", -1) != null, draft -> {
                    if (!connected || stopRequested || isFinishing() ||
                            !FarLoomRecent.isCurrentConnection(this, connectionUuid, connectionEpoch)) return;
                    new FarLoomVideoOptions(this).applyStream(draft);
                    FarLoomEventLog.record("stream", "quality", "applied_reconnect");
                    restartSession(true);
                });
        sheet.push(R.string.fl_tools, column -> {
            FarLoomOperationControls.addQuickActions(column,
                    new String[]{getString(R.string.fl_op_exit), getString(R.string.fl_op_rotate),
                            getString(R.string.fl_op_sound), getString(R.string.fl_op_view_only), getString(R.string.fl_op_pip)},
                    new int[]{R.drawable.fl_session_disconnect, R.drawable.fl_session_rotate,
                            R.drawable.fl_session_volume, R.drawable.fl_session_eye, R.drawable.fl_session_pip},
                    new boolean[]{false, false, sessionMuted, sessionViewOnly, false},
                    new Runnable[]{() -> showDisconnectPage(sheet), () -> rotateSession(sheet),
                            () -> sheet.push(R.string.fls_audio, audio -> renderSessionAudio(sheet, audio)),
                            () -> toggleViewOnly(sheet), () -> openSessionPip(sheet)});
            FarLoomOperationControls.addInputModes(column, prefConfig.touchscreenTrackpad,
                    () -> setSessionTouchMode(sheet, false), () -> setSessionTouchMode(sheet, true),
                    tabletTouchActive(), virtualMouse, () -> toggleTabletTouch(sheet), () -> toggleVirtualMouse(sheet),
                    showPointerButtons, this::togglePointerButtons);
            if (prefConfig.touchscreenTrackpad) renderPointerSpeed(column);
            quality.renderInline(column);
            renderBitrateControl(column);
            FarLoomSheet.section(column, R.string.fls_session_tools_section);
            LinearLayout group = FarLoomSheet.group(column);
            FarLoomSheet.action(group, R.id.flPanelInput, R.string.fls_keyboard_section,
                    R.drawable.fl_ic_keyboard, R.drawable.fl_ic_chevron, false,
                    v -> sheet.push(R.string.fls_keyboard_section, input -> renderSessionInput(sheet, input)));
            FarLoomSheet.action(group, R.id.flPanelDisplay, R.string.fl_panel_display,
                    R.drawable.fl_session_monitor, R.drawable.fl_ic_chevron, false,
                    v -> sheet.push(R.string.fl_panel_display, display -> renderSessionDisplay(sheet, display)));
            FarLoomSheet.action(group, R.id.flsStats, R.string.fls_stats,
                    R.drawable.fl_session_gauge, R.drawable.fl_ic_chevron, false,
                    v -> sheet.push(R.string.fls_stats, this::renderSessionStats));
        });
        if (confirmExit) showDisconnectPage(sheet);
        sheet.setOnDismissListener(d -> {
            FarLoomEventLog.record("stream", "menu", "dismissed");
            sessionMenu = null;
            if (decoderRenderer != null) decoderRenderer.setPerformanceStatsRequested(false);
            statsDetailView = null;
            if (!isFinishing()) streamView.requestFocus();
            showKeyboardWhenFocused();
            showPipWhenFocused();
            updateSessionTools();
        });
        updateMouseControls();
        sheet.show();
    }

    private void setSessionTouchMode(FarLoomSheet sheet, boolean pointer) {
        if (prefConfig.touchscreenTrackpad == pointer) return;
        releaseRemoteInputs();
        rightHeld = rightArmed = false;
        installTouchMode(pointer);
        PreferenceConfiguration.saveTouchscreenTrackpad(this, pointer);
        FarLoomEventLog.record("stream", "touch_mode", pointer ? "pointer" : "direct");
        updateSessionTools();
        sheet.refresh();
    }

    private boolean tabletTouchActive() {
        return tabletTouch && !prefConfig.touchscreenTrackpad;
    }

    private void toggleTabletTouch(FarLoomSheet sheet) {
        releaseRemoteInputs();
        rightHeld = rightArmed = false;
        tabletTouch = !tabletTouch;
        sessionPrefs.edit().putBoolean("tablet_touch", tabletTouch).apply();
        FarLoomEventLog.record("stream", "tablet_touch",
                tabletTouch ? nativeTouchSupported ? "native" : "desktop_gestures" : "disabled");
        updateSessionTools();
        sheet.refresh();
    }

    private void toggleVirtualMouse(FarLoomSheet sheet) {
        releaseRemoteInputs();
        virtualMouse = !virtualMouse;
        sessionPrefs.edit().putBoolean("virtual_mouse", virtualMouse).apply();
        FarLoomEventLog.record("stream", "virtual_mouse", virtualMouse ? "enabled" : "disabled");
        updateMouseControls();
        sheet.refresh();
    }

    private void togglePointerButtons() {
        releaseRemoteInputs();
        showPointerButtons = !showPointerButtons;
        sessionPrefs.edit().putBoolean("show_pointer_buttons", showPointerButtons).apply();
        installTouchMode(true);
        updateMouseControls();
    }

    private void toggleViewOnly(FarLoomSheet sheet) {
        releaseRemoteInputs();
        hideSessionKeyboard();
        rightHeld = rightArmed = false;
        sessionViewOnly = !sessionViewOnly;
        conn.setInputEnabled(!sessionViewOnly);
        getIntent().putExtra(EXTRA_VIEW_ONLY, sessionViewOnly);
        if (sessionViewOnly) inputCaptureProvider.disableCapture();
        else if (grabbedInput) inputCaptureProvider.enableCapture();
        FarLoomEventLog.record("stream", "view_only", sessionViewOnly ? "enabled" : "disabled");
        updateSessionTools();
        updateDisplayControls();
        sheet.refresh();
    }

    private void rotateSession(FarLoomSheet sheet) {
        int orientation = getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE
                ? ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT : ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE;
        releaseRemoteInputs();
        hideSessionKeyboard();
        resetZoom();
        sessionPrefs.edit().putInt("orientation", orientation).apply();
        FarLoomEventLog.record("stream", "orientation", "mode_" + orientation);
        sheet.dismiss();
        setPreferredOrientationForCurrentDisplay();
    }

    private void openSessionPip(FarLoomSheet sheet) {
        if (Build.VERSION.SDK_INT < 26 || !getPackageManager().hasSystemFeature(PackageManager.FEATURE_PICTURE_IN_PICTURE)) {
            Toast.makeText(this, R.string.fls_pip_unavailable, Toast.LENGTH_SHORT).show();
            return;
        }
        enterPipAfterSheet = true;
        sheet.dismiss();
    }

    private void renderPointerSpeed(LinearLayout column) {
        LinearLayout speedGroup = FarLoomSheet.group(column);
        LinearLayout heading = new LinearLayout(column.getContext());
        heading.setGravity(Gravity.CENTER_VERTICAL);
        int inset = Math.round(14 * getResources().getDisplayMetrics().density);
        heading.setPaddingRelative(inset, inset / 2, inset, 0);
        TextView speedLabel = new TextView(column.getContext());
        speedLabel.setText(R.string.fls_pointer_speed);
        speedLabel.setTextSize(14);
        speedLabel.setTextColor(column.getResources().getColor(R.color.fl_muted));
        heading.addView(speedLabel, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        TextView speedValue = new TextView(column.getContext());
        speedValue.setText(pointerSpeedPercent + "%");
        speedValue.setTextSize(14);
        speedValue.setTextColor(column.getResources().getColor(R.color.fl_text));
        heading.addView(speedValue);
        speedGroup.addView(heading);
        SeekBar speed = new SeekBar(column.getContext());
        speed.setId(R.id.flsPointerSpeed);
        speed.setMax((POINTER_SPEED_MAX - POINTER_SPEED_MIN) / POINTER_SPEED_STEP);
        speed.setProgress((pointerSpeedPercent - POINTER_SPEED_MIN) / POINTER_SPEED_STEP);
        speed.setContentDescription(getString(R.string.fls_pointer_speed));
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) speed.setStateDescription(speedValue.getText());
        speedGroup.addView(speed, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
                Math.round(48 * getResources().getDisplayMetrics().density)));
        speed.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar bar, int level, boolean fromUser) {
                if (!fromUser) return;
                pointerSpeedPercent = POINTER_SPEED_MIN + level * POINTER_SPEED_STEP;
                speedValue.setText(pointerSpeedPercent + "%");
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) bar.setStateDescription(speedValue.getText());
                for (TouchContext context : touchContextMap) {
                    if (context instanceof RelativeTouchContext)
                        ((RelativeTouchContext) context).setPointerSpeed(pointerSpeedPercent / 100f);
                }
            }
            public void onStartTrackingTouch(SeekBar bar) {}
            public void onStopTrackingTouch(SeekBar bar) {
                sessionPrefs.edit().putInt(POINTER_SPEED_PREF, pointerSpeedPercent).apply();
                FarLoomEventLog.record("stream", "pointer_speed", "percent=" + pointerSpeedPercent);
            }
        });
    }

    private void renderSessionInput(FarLoomSheet sheet, LinearLayout column) {
        FarLoomEventLog.record("stream", "input_settings", "opened");
        LinearLayout actions = FarLoomSheet.group(column);
        FarLoomSheet.action(actions, R.id.flPanelKeyboard, R.string.fl_keyboard, false, false,
                v -> { showKeyboardAfterSheet = true; sheet.dismiss(); }).setEnabled(!sessionViewOnly);
        FarLoomSheet.action(actions, R.id.flsPasteClipboard, R.string.fls_paste_clipboard, false, false,
                v -> sendClipboardText(sheet)).setEnabled(!sessionViewOnly);
        if (!prefConfig.touchscreenTrackpad && !tabletTouchActive()) {
            Switch overlay = sessionSwitch(column, R.string.fl_right_hold, showHoldOverlay);
            overlay.setOnCheckedChangeListener((v, checked) -> {
                showHoldOverlay = checked;
                sessionPrefs.edit().putBoolean("hold_button", checked).apply();
                FarLoomEventLog.record("stream", "right_hold_overlay", checked ? "enabled" : "disabled");
                updateRightModifier();
            });
        }
    }

    private boolean clipboardInputAvailable(FarLoomSheet sheet) {
        return connected && conn != null && !sessionViewOnly && !stopRequested && foreground && !isFinishing() &&
                !isHidingOverlays && sessionMenu == sheet && sheet.getWindow().getDecorView().hasWindowFocus() &&
                FarLoomRecent.isCurrentConnection(this, connectionUuid, connectionEpoch);
    }

    private void sendClipboardText(FarLoomSheet sheet) {
        FarLoomEventLog.record("stream", "clipboard_paste", "requested");
        if (!clipboardInputAvailable(sheet)) {
            FarLoomEventLog.record("stream", "clipboard_paste", "session_unavailable");
            return;
        }
        if (streamView.hasComposingText() || textModifiersArmed()) {
            FarLoomEventLog.record("stream", "clipboard_paste", "input_busy");
            Toast.makeText(this, R.string.fls_clipboard_input_busy, Toast.LENGTH_SHORT).show();
            return;
        }
        ClipboardManager clipboard = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        ClipData clip;
        try {
            clip = clipboard == null ? null : clipboard.getPrimaryClip();
        } catch (SecurityException unavailable) {
            clip = null;
        }
        CharSequence raw = clip != null && clip.getItemCount() == 1 &&
                clip.getDescription().hasMimeType(ClipDescription.MIMETYPE_TEXT_PLAIN) ?
                clip.getItemAt(0).getText() : null;
        if (raw == null || raw.length() == 0) {
            FarLoomEventLog.record("stream", "clipboard_paste", "plain_text_unavailable");
            Toast.makeText(this, R.string.fls_clipboard_empty, Toast.LENGTH_SHORT).show();
            return;
        }
        if (raw.length() > 4096) {
            FarLoomEventLog.record("stream", "clipboard_paste", "limit");
            Toast.makeText(this, R.string.fls_clipboard_limit, Toast.LENGTH_SHORT).show();
            return;
        }
        String text = raw.toString().replace("\r\n", "\n").replace('\r', '\n');
        for (int i = 0; i < text.length(); i++) {
            char ch = text.charAt(i);
            if (Character.isISOControl(ch) && ch != '\n' && ch != '\t') {
                FarLoomEventLog.record("stream", "clipboard_paste", "unsupported_format");
                Toast.makeText(this, R.string.fls_clipboard_format, Toast.LENGTH_SHORT).show();
                return;
            }
        }
        if (text.getBytes(StandardCharsets.UTF_8).length > 4096) {
            FarLoomEventLog.record("stream", "clipboard_paste", "limit");
            Toast.makeText(this, R.string.fls_clipboard_limit, Toast.LENGTH_SHORT).show();
            return;
        }
        // The session sheet owns focus; the IME's editor callback is intentionally unavailable here.
        synchronized (this) {
            if (!clipboardInputAvailable(sheet) || textModifiersArmed()) return;
            boolean queued = conn.sendUtf8Text(text);
            FarLoomEventLog.record("stream", "clipboard_paste", queued ? "queued" : "queue_rejected");
            Toast.makeText(this, queued ? R.string.fls_clipboard_queued : R.string.fls_clipboard_failed,
                    Toast.LENGTH_SHORT).show();
        }
    }

    private void renderSessionDisplay(FarLoomSheet sheet, LinearLayout column) {
        FarLoomEventLog.record("stream", "display_settings", "opened");
        LinearLayout group = FarLoomSheet.group(column);
        FarLoomSheet.action(group, R.id.flsDisplays, R.string.fls_displays, true, false, v -> {
            sheet.push(R.string.fls_displays, this::renderDisplayChoices);
            if (sessionDisplays != null) sessionDisplays.refresh();
        });
        FarLoomSheet.action(group, R.id.flsOrientation, R.string.fls_orientation, true, false,
                v -> sheet.push(R.string.fls_orientation, directions -> renderSessionOrientation(sheet, directions)));
        FarLoomSheet.action(group, R.id.flPanelZoom, R.string.fl_reset_zoom, false, false,
                v -> { resetZoom(); v.setEnabled(false); }).setEnabled(viewport.scale > 1);
    }

    private boolean switchHostDisplay(int index) {
        short key = FarLoomDisplays.selectSlotKey(index);
        if (!connected || conn == null || sessionViewOnly || stopRequested || key == 0 ||
                !FarLoomRecent.isCurrentConnection(this, connectionUuid, connectionEpoch)) return false;
        releaseRemoteInputs();
        hideSessionKeyboard();
        inputViewport.forgetTarget();
        rightHeld = rightArmed = false; updateRightModifier(); resetZoom();
        conn.sendKeyboardInput(key, KeyboardPacket.KEY_DOWN, (byte) 0, FarLoomDisplays.SELECT_SLOT_FLAG);
        FarLoomEventLog.record("stream", "display_switch", "slot_" + index);
        return true;
    }

    private void renderDisplayChoices(LinearLayout column) {
        displayChoices = new LinearLayout(column.getContext());
        displayChoices.setOrientation(LinearLayout.VERTICAL);
        column.addView(displayChoices);
        updateDisplayControls();
    }

    private void updateDisplayControls() {
        if (sessionDisplays == null || sessionBar == null) return;
        FarLoomDisplays inventory = sessionDisplays.inventory();
        boolean busy = sessionDisplays.isBusy();
        FarLoomDisplays.Display current = inventory == null ? null : inventory.current();
        TextView indicator = findViewById(R.id.flSessionDisplayStatus);
        indicator.setVisibility(current == null ? View.GONE : View.VISIBLE);
        if (current != null) {
            String title = getString(R.string.fls_display_position, current.name,
                    inventory.displays.indexOf(current) + 1, inventory.displays.size());
            indicator.setText(busy ? title + "\n" + getString(R.string.fls_displays_checking) : title);
        }
        sessionBar.setDisplaySwipe(!sessionViewOnly && !busy && current != null && inventory.supported && inventory.displays.size() > 1,
                direction -> sessionDisplays.adjacent(direction));
        if (displayChoices != null && displayChoices.getParent() != null) {
            displayChoices.removeAllViews();
            if (busy) FarLoomSheet.body(displayChoices, R.string.fls_displays_checking);
            else if (displayRequestFailed) FarLoomSheet.body(displayChoices, R.string.fls_displays_failed);
            else if (inventory == null || inventory.displays.isEmpty()) FarLoomSheet.body(displayChoices, R.string.fls_displays_unavailable);
            else if (!inventory.supported) FarLoomSheet.body(displayChoices, R.string.fls_displays_read_only);
            else if (current == null) FarLoomSheet.body(displayChoices, R.string.fls_displays_unconfirmed);
            if (inventory != null && !inventory.displays.isEmpty()) {
                LinearLayout group = FarLoomSheet.group(displayChoices);
                for (FarLoomDisplays.Display display : inventory.displays) {
                    Button choice = FarLoomSheet.action(group, View.NO_ID, R.string.fls_displays, false, false,
                            v -> sessionDisplays.select(display.id));
                    FarLoomSheet.summary(choice, display.name, display.width + " × " + display.height);
                    FarLoomSheet.markChoice(choice, display.current);
                    choice.setEnabled(!sessionViewOnly && !busy && inventory.supported && current != null && !display.current);
                }
            }
            FarLoomSheet.action(FarLoomSheet.group(displayChoices), R.id.flsRefreshDisplays,
                    R.string.fls_displays_refresh, false, false, v -> sessionDisplays.refresh()).setEnabled(!busy);
        }
    }

    private Switch sessionSwitch(LinearLayout column, int label, boolean checked) {
        Switch toggle = new Switch(column.getContext(), null, 0, R.style.FlPointerSwitch);
        toggle.setText(label); toggle.setChecked(checked);
        FarLoomSheet.group(column).addView(toggle);
        return toggle;
    }

    private void renderBitrateControl(LinearLayout column) {
        automaticBitrateSwitch = sessionSwitch(column, R.string.fls_automatic_bitrate, sessionBitrate.enabled());
        automaticBitrateSwitch.setId(R.id.flsAutomaticBitrate);
        automaticBitrateSwitch.setOnClickListener(v -> {
            boolean enabled = automaticBitrateSwitch.isChecked();
            sessionBitrate.set(enabled);
            prefConfig.automaticBitrate = sessionBitrate.enabled();
            PreferenceConfiguration.saveAutomaticBitrate(this, prefConfig.automaticBitrate);
            FarLoomEventLog.record("stream", "automatic_bitrate", prefConfig.automaticBitrate ? "enabled" : "disabled");
            updateBitrateControl();
        });
        bitrateStatus = FarLoomSheet.field(FarLoomSheet.group(column), R.string.fls_bitrate_status,
                getString(R.string.fls_bitrate_checking), false);
        updateBitrateControl();
    }

    private void updateBitrateControl() {
        if (automaticBitrateSwitch == null || bitrateStatus == null || sessionBitrate == null) return;
        automaticBitrateSwitch.setChecked(sessionBitrate.enabled());
        automaticBitrateSwitch.setEnabled(sessionBitrate.actual() > 0 && !sessionBitrate.busy());
        String text;
        if (sessionBitrate.recovering()) text = getString(R.string.fls_bitrate_recovering);
        else if (sessionBitrate.failed()) text = getString(R.string.fls_bitrate_failed);
        else if (sessionBitrate.actual() == -2) text = getString(R.string.fls_bitrate_unavailable);
        else if (sessionBitrate.busy()) text = getString(R.string.fls_bitrate_busy);
        else if (sessionBitrate.actual() < 1) text = getString(R.string.fls_bitrate_checking);
        else if (sessionBitrate.enabled()) text = getString(R.string.fls_bitrate_auto_summary,
                FarLoomVideoOptions.mbps(prefConfig.bitrate)) + "\n" + getString(R.string.fls_bitrate_live,
                FarLoomVideoOptions.mbps(sessionBitrate.targetKbps()));
        else text = getString(R.string.fls_bitrate_fixed, FarLoomVideoOptions.mbps(prefConfig.bitrate));
        bitrateStatus.setText(text);
    }

    private void renderSessionAudio(FarLoomSheet sheet, LinearLayout column) {
        FarLoomEventLog.record("stream", "audio_settings", "opened");
        FarLoomSheet.section(column, R.string.fls_host_audio_section);
        hostPlaybackSwitch = sessionSwitch(column, R.string.fls_host_audio, prefConfig.playHostAudio);
        hostPlaybackSwitch.setId(R.id.flsHostAudio);
        hostPlaybackStatus = FarLoomSheet.field(FarLoomSheet.group(column), R.string.fls_audio_route,
                getString(R.string.fls_audio_checking), false);
        hostPlaybackSwitch.setOnClickListener(v -> {
            boolean enabled = hostPlaybackSwitch.isChecked();
            hostPlaybackSwitch.setChecked(prefConfig.playHostAudio);
            if (sessionAudio.actual() == -2) showHostAudioConfirmation(sheet, enabled);
            else sessionAudio.set(enabled);
        });
        updateHostPlaybackControl(sessionAudio.actual(), sessionAudio.busy(), false);
        sessionAudio.refresh();
        FarLoomSheet.section(column, R.string.fls_phone_audio_section);
        Switch phoneAudio = sessionSwitch(column, R.string.fls_phone_audio, !sessionMuted);
        phoneAudio.setId(R.id.flsPhoneAudio);
        phoneAudio.setOnCheckedChangeListener((v, checked) -> {
            FarLoomEventLog.record("stream", "phone_audio", checked ? "enabled" : "disabled");
            sessionMuted = !checked; sessionPrefs.edit().putBoolean("muted", !checked).apply();
            if (audioRenderer != null) audioRenderer.setVolume(checked ? sessionVolume / 100f : 0f);
        });
        LinearLayout group = FarLoomSheet.group(column);
        TextView value = FarLoomSheet.field(group, R.string.fls_volume, sessionVolume + "%", false);
        SeekBar volume = new SeekBar(column.getContext());
        volume.setId(R.id.flsVolume); volume.setMax(100); volume.setProgress(sessionVolume);
        volume.setContentDescription(getString(R.string.fls_volume));
        group.addView(volume, new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, Math.round(52 * getResources().getDisplayMetrics().density)));
        volume.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            public void onProgressChanged(SeekBar bar, int level, boolean user) {
                sessionVolume = level; value.setText(level + "%");
                if (audioRenderer != null) audioRenderer.setVolume(sessionMuted ? 0f : level / 100f);
            }
            public void onStartTrackingTouch(SeekBar bar) {}
            public void onStopTrackingTouch(SeekBar bar) {
                FarLoomEventLog.record("stream", "volume", "percent_" + sessionVolume);
                sessionPrefs.edit().putInt("volume", sessionVolume).apply();
            }
        });
    }

    private void updateHostPlaybackControl(int actual, boolean busy, boolean failed) {
        if (hostPlaybackSwitch == null || hostPlaybackStatus == null) return;
        hostPlaybackSwitch.setChecked(actual >= 0 ? actual == 1 : prefConfig.playHostAudio);
        hostPlaybackSwitch.setEnabled(!busy && actual != -1);
        hostPlaybackStatus.setText(getString(busy ? R.string.fls_audio_checking : failed ? R.string.fls_audio_failed :
                actual == -2 ? R.string.fls_audio_legacy : actual == -1 ? R.string.fls_audio_unavailable : R.string.fls_audio_live));
    }

    private void showHostAudioConfirmation(FarLoomSheet sheet, boolean enabled) {
        sheet.push(R.string.fls_host_audio, R.string.fl_panel_cancel, column -> {
            FarLoomSheet.body(column, enabled ? R.string.fls_host_audio_enable : R.string.fls_host_audio_disable);
            FarLoomSheet.body(column, R.string.fls_host_audio_resume);
            FarLoomSheet.primary(column, R.id.flsConfirmHostAudio, R.string.fls_apply_resume, false, button -> {
                if (!connected || stopRequested || pendingRestart != null || isFinishing()) return;
                if (!FarLoomRecent.isCurrentConnection(this, connectionUuid, connectionEpoch)) {
                    stopConnection();
                    rejectStreamRequest(getString(R.string.fls_host_removed));
                    return;
                }
                button.setEnabled(false);
                PreferenceConfiguration.saveHostAudio(this, enabled);
                FarLoomEventLog.record("stream", "host_audio", enabled ? "enable_confirmed" : "disable_confirmed");
                restartSession(true);
            });
            FarLoomSheet.action(FarLoomSheet.group(column), R.id.flsCancelHostAudio, R.string.fl_panel_cancel, false, false,
                    button -> {
                        FarLoomEventLog.record("stream", "host_audio", "cancelled");
                        sheet.goBack();
                    });
        });
    }

    private void renderSessionStats(LinearLayout column) {
        FarLoomEventLog.record("stream", "statistics", "opened");
        decoderRenderer.setPerformanceStatsRequested(true);
        statsDetailView = FarLoomSheet.field(FarLoomSheet.group(column), R.string.fls_live_stats,
                lastPerformanceText == null ? getString(R.string.fls_waiting_stats) : lastPerformanceText, false);
        Switch overlay = sessionSwitch(column, R.string.flp_stats, prefConfig.enablePerfOverlay);
        overlay.setOnCheckedChangeListener((v, checked) -> {
            FarLoomEventLog.record("stream", "statistics_overlay", checked ? "enabled" : "disabled");
            prefConfig.enablePerfOverlay = checked;
            new FarLoomVideoOptions(this).setStats(checked);
            decoderRenderer.setPerformanceOverlayEnabled(checked);
            performanceOverlayView.setVisibility(checked && !isHidingOverlays ? View.VISIBLE : View.GONE);
        });
    }

    private void renderSessionOrientation(FarLoomSheet sheet, LinearLayout column) {
        FarLoomEventLog.record("stream", "orientation", "opened");
        int current = sessionPrefs.getInt("orientation", -1);
        int[] orientations = {-1, ActivityInfo.SCREEN_ORIENTATION_FULL_USER, ActivityInfo.SCREEN_ORIENTATION_USER_LANDSCAPE, ActivityInfo.SCREEN_ORIENTATION_USER_PORTRAIT};
        int[] labels = {R.string.fls_orientation_native, R.string.fls_orientation_auto, R.string.fls_orientation_landscape, R.string.fls_orientation_portrait};
        LinearLayout group = FarLoomSheet.group(column);
        for (int i = 0; i < orientations.length; i++) {
            int orientation = orientations[i], label = labels[i];
            Button action = FarLoomSheet.action(group, View.NO_ID, label, false, false, v -> {
                FarLoomEventLog.record("stream", "orientation", "mode_" + orientation);
                releaseRemoteInputs(); resetZoom();
                sessionPrefs.edit().putInt("orientation", orientation).apply();
                setPreferredOrientationForCurrentDisplay(); sheet.goBack();
            });
            FarLoomSheet.markChoice(action, current == orientation);
        }
    }

    private void showPipWhenFocused() {
        if (!enterPipAfterSheet || sessionMenu != null || !hasWindowFocus()) return;
        streamView.post(() -> {
            if (!enterPipAfterSheet || sessionMenu != null || !hasWindowFocus()) return;
            enterPipAfterSheet = false;
            if (Build.VERSION.SDK_INT >= 26 && connected && !isFinishing()) {
                releaseRemoteInputs(); hideSessionKeyboard();
                tryEnterPictureInPicture(true);
            }
        });
    }

    private boolean tryEnterPictureInPicture(boolean explicit) {
        if (Build.VERSION.SDK_INT < 26 || !connected || isFinishing()) return false;
        try {
            if (enterPictureInPictureMode(getPictureInPictureParams(false))) return true;
        } catch (RuntimeException error) {
            LimeLog.warning("Picture-in-picture was rejected: " + error.getClass().getSimpleName());
        }
        if (explicit) {
            FarLoomEventLog.record("stream", "small_window", "unavailable");
            Toast.makeText(this, R.string.fls_pip_unavailable, Toast.LENGTH_LONG).show();
        }
        return false;
    }

    @Override public void onPictureInPictureModeChanged(boolean inPip, Configuration configuration) {
        super.onPictureInPictureModeChanged(inPip, configuration);
        FarLoomEventLog.record("stream", "small_window", inPip ? "entered" : "exited");
    }

    private void rejectStreamRequest(String message) {
        if (spinner != null) { spinner.dismiss(); spinner = null; }
        displayedFailureDialog = true;
        FarLoomSheet sheet = new FarLoomSheet(this, true);
        sessionMenu = sheet;
        sheet.push(R.string.fls_connect_failed, R.string.fls_return_device, column -> {
            FarLoomSheet.field(FarLoomSheet.group(column), R.string.fls_failure_reason, message, false);
            FarLoomSheet.action(FarLoomSheet.group(column), R.id.flsReturn, R.string.fls_return_device, false, false, v -> sheet.dismiss());
        });
        sheet.setOnDismissListener(dialog -> { sessionMenu = null; finish(); });
        sheet.show();
    }

    private void showDisconnectPage(FarLoomSheet sheet) {
        sheet.push(R.string.fl_exit_title, column -> {
            FarLoomSheet.body(column, R.string.fl_exit_message);
            FarLoomSheet.primary(column, R.id.flPanelConfirm, R.string.fl_exit, true, v -> {
                FarLoomEventLog.record("stream", "disconnect", "confirmed");
                sheet.dismiss();
                if (connected) finish();
            });
            FarLoomSheet.action(FarLoomSheet.group(column), R.id.flPanelCancel, R.string.fl_panel_cancel, false, false, v -> {
                FarLoomEventLog.record("stream", "disconnect", "cancelled");
                sheet.goBack();
            });
        });
    }

    private void requestSessionKeyboard() {
        if (!textInputAvailable()) return;
        FarLoomEventLog.record("stream", "keyboard", "requested");
        cancelFingerInput();
        streamView.post(() -> {
            if (!connected || isFinishing()) return;
            streamView.requestFocus();
            toggleKeyboard();
        });
    }

    private void openSessionInput() {
        if (inputAreaOpen) return;
        Rect visible = inputVisibleRect();
        inputViewport.open(viewport, streamView.getWidth(), streamView.getHeight(),
                visible.left, visible.top, visible.right, visible.bottom);
        inputAreaOpen = true;
    }

    private boolean changeSessionInputMode(boolean keyboard) {
        if (!inputAreaOpen || !connected || isHidingOverlays) return false;
        if (keyboardInputMode == keyboard) return true;
        if (streamView.hasComposingText()) {
            Toast.makeText(this, R.string.flk_finish_input_composition, Toast.LENGTH_SHORT).show();
            return false;
        }
        cancelFingerInput();
        keyboardInputMode = keyboard;
        updateKeyboardControls();
        if (keyboard) {
            showKeyboardAfterSheet = true;
            showKeyboardWhenFocused();
        } else {
            showKeyboardAfterSheet = false;
            inputModeHidePending = imeVisible;
            hideSystemKeyboard();
        }
        return true;
    }

    /** The clipped video rectangle expressed relative to the unscaled SurfaceView. */
    private Rect inputVisibleRect() {
        Rect visible = sessionLayout.getVisibleVideoRect();
        if (visible.isEmpty() && sessionLayout.getWidth() == 0) {
            visible.set(0, 0, streamView.getWidth(), streamView.getHeight());
        }
        visible.offset(-streamView.getLeft(), -streamView.getTop());
        return visible;
    }

    private void scheduleInputViewport() {
        if (!inputAreaOpen || inputViewportPosted || streamView == null) return;
        inputViewportPosted = true;
        streamView.post(() -> {
            inputViewportPosted = false;
            if (!inputAreaOpen || !connected || isFinishing()) return;
            Rect visible = inputVisibleRect();
            if (inputViewport.focus(viewport, streamView.getWidth(), streamView.getHeight(),
                    visible.left, visible.top, visible.right, visible.bottom)) {
                cancelFingerInput();
                applyViewport();
            }
        });
    }

    private void panViewport(float dx, float dy) {
        if (inputAreaOpen) {
            Rect visible = inputVisibleRect();
            inputViewport.pan(viewport, dx, dy, streamView.getWidth(), streamView.getHeight(),
                    visible.left, visible.top, visible.right, visible.bottom);
        } else viewport.pan(dx, dy, streamView.getWidth(), streamView.getHeight());
    }

    private void pinchViewport(float factor, float oldX, float oldY, float x, float y) {
        if (inputAreaOpen) {
            Rect visible = inputVisibleRect();
            inputViewport.pinch(viewport, factor, oldX, oldY, x, y,
                    streamView.getWidth(), streamView.getHeight(),
                    visible.left, visible.top, visible.right, visible.bottom);
        } else viewport.pinch(factor, oldX, oldY, x, y, streamView.getWidth(), streamView.getHeight());
    }

    // A dialog's dismiss callback and the activity regaining IME focus can arrive in either order.
    private void showKeyboardWhenFocused() {
        if (!showKeyboardAfterSheet || sessionMenu != null || !hasWindowFocus()) return;
        streamView.requestFocus();
        streamView.post(() -> {
            if (!showKeyboardAfterSheet || sessionMenu != null || !hasWindowFocus()) return;
            showKeyboardAfterSheet = false;
            if (!textInputAvailable()) return;
            openSessionInput();
            keyboardInputMode = true;
            updateKeyboardControls();
            InputMethodManager imm = (InputMethodManager) getSystemService(INPUT_METHOD_SERVICE);
            if (inputEditorNeedsRestart) {
                inputEditorNeedsRestart = false;
                imm.restartInput(streamView);
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                WindowInsetsController insets = streamView.getWindowInsetsController();
                if (insets != null) {
                    insets.show(WindowInsets.Type.ime());
                    return;
                }
            }
            imm.showSoftInput(streamView, 0);
        });
    }

    @Override
    public void onBackPressed() {
        if (sessionMenu != null) sessionMenu.goBack();
        else if (inputAreaOpen || imeVisible) hideSessionKeyboard();
        else if (connected) showSessionTools(true);
        else super.onBackPressed();
    }

    private void updateRightModifier() {
        rightModifier.setVisibility(connected && !isHidingOverlays && !sessionViewOnly &&
                !prefConfig.touchscreenTrackpad && !tabletTouchActive() &&
                (showHoldOverlay || rightArmed || rightHeld) ? View.VISIBLE : View.GONE);
        rightModifier.setSelected(rightHeld || rightArmed);
        rightModifier.setContentDescription(getString(rightHeld || rightArmed ? R.string.fl_right_on : R.string.fl_right_hold));
    }

    private void consumeRightModifier() {
        rightUsed = true;
        rightArmed = false;
        updateRightModifier();
        FarLoomEventLog.record("stream", "right_button", "pressed");
    }

    private boolean onRightModifierTouch(View v, MotionEvent event) {
        int action = event.getActionMasked();
        boolean outside = event.getX() < 0 || event.getY() < 0 ||
                event.getX() >= v.getWidth() || event.getY() >= v.getHeight();
        if (action == MotionEvent.ACTION_CANCEL ||
                (action == MotionEvent.ACTION_UP && isCancelledUp(event)) ||
                ((action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_UP) && outside)) {
            // Cancel this press even if it later moves back inside. A drag already started
            // by another finger keeps its chosen mouse button until that finger releases.
            rightHeld = rightArmed = false;
            v.setPressed(false); updateRightModifier(); return true;
        }
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                cancelFingerInput(); rightHeld = true; rightUsed = false;
                v.setPressed(true); updateRightModifier(); return true;
            case MotionEvent.ACTION_UP:
                boolean click = rightHeld && !rightUsed &&
                        event.getEventTime() - event.getDownTime() < ViewConfiguration.getLongPressTimeout();
                rightHeld = false; v.setPressed(false);
                if (click) v.performClick();
                updateRightModifier(); return true;
            default: return true;
        }
    }

    private void resetZoom() { cancelFingerInput(); viewport.reset(); applyViewport(); }

    private void applyViewport() {
        streamView.setPivotX(0); streamView.setPivotY(0);
        streamView.setScaleX(viewport.scale); streamView.setScaleY(viewport.scale);
        streamView.setTranslationX(viewport.tx); streamView.setTranslationY(viewport.ty);
    }

    // Android already inverse-transforms input delivered directly to a transformed View.
    // Our full-screen background input layer instead reports unscaled parent coordinates.
    private float videoX(View source, float x) {
        return source == streamView ? x : viewport.localX(x - streamView.getLeft(), streamView.getWidth());
    }
    private float videoY(View source, float y) {
        return source == streamView ? y : viewport.localY(y - streamView.getTop(), streamView.getHeight());
    }
    private float displayX(View source, float x) {
        return source == streamView ? streamView.getLeft() + viewport.displayX(x) : x;
    }
    private float displayY(View source, float y) {
        return source == streamView ? streamView.getTop() + viewport.displayY(y) : y;
    }

    private boolean onVisibleVideo(View source, float x, float y) {
        View frame = (View) streamView.getParent();
        float frameX = displayX(source, x), frameY = displayY(source, y);
        Rect visible = sessionLayout.getVisibleVideoRect();
        return frameX >= visible.left && frameX < visible.right
                && frameY >= visible.top && frameY < visible.bottom
                && frameX >= frame.getPaddingLeft() && frameX < frame.getWidth() - frame.getPaddingRight()
                && frameY >= frame.getPaddingTop() && frameY < frame.getHeight() - frame.getPaddingBottom()
                && viewport.contains(frameX - streamView.getLeft(), frameY - streamView.getTop(),
                        streamView.getWidth(), streamView.getHeight());
    }

    private void sendTabletContact(View source, MotionEvent event, int index, byte type) {
        float x = videoX(source, event.getX(index));
        float y = videoY(source, event.getY(index));
        int width = streamView.getWidth(), height = streamView.getHeight();
        conn.sendTouchEvent(type, event.getPointerId(index),
                Math.max(0f, Math.min(1f, x / width)), Math.max(0f, Math.min(1f, y / height)),
                Math.min(1f, event.getPressure(index)), 0f, 0f, MoonBridge.LI_ROT_UNKNOWN);
    }

    private boolean handleTabletTouch(View source, MotionEvent event) {
        int action = event.getActionMasked(), index = event.getActionIndex();
        if (action == MotionEvent.ACTION_DOWN) {
            cancelFingerInput();
            awaitFreshTouch = false;
        }
        if (awaitFreshTouch) return true;
        int contact = 1 << event.getPointerId(index);
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                if (onVisibleVideo(source, event.getX(index), event.getY(index))) {
                    sendTabletContact(source, event, index, MoonBridge.LI_TOUCH_EVENT_DOWN);
                    tabletFingers |= contact;
                    FarLoomEventLog.record("stream", "tablet_contact", "down active=" + Integer.bitCount(tabletFingers));
                }
                break;
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < event.getPointerCount(); i++) {
                    if ((tabletFingers & (1 << event.getPointerId(i))) != 0)
                        sendTabletContact(source, event, i, MoonBridge.LI_TOUCH_EVENT_MOVE);
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                if ((tabletFingers & contact) != 0) {
                    sendTabletContact(source, event, index, isCancelledUp(event)
                            ? MoonBridge.LI_TOUCH_EVENT_CANCEL : MoonBridge.LI_TOUCH_EVENT_UP);
                    tabletFingers &= ~contact;
                    if (action == MotionEvent.ACTION_UP && event.getEventTime() - event.getDownTime() < ViewConfiguration.getTapTimeout())
                        inputViewport.recordTap((int)videoX(source, event.getX(index)), (int)videoY(source, event.getY(index)),
                                streamView.getWidth(), streamView.getHeight());
                    FarLoomEventLog.record("stream", "tablet_contact", "up active=" + Integer.bitCount(tabletFingers));
                }
                break;
        }
        return true;
    }

    private void pointTabletMouse(float x, float y) {
        conn.sendMousePosition((short) x, (short) y, (short) streamView.getWidth(), (short) streamView.getHeight());
    }

    private void tabletDesktopGesture() {
        if (multiTouch.kind == FarLoomGestures.Kind.PENDING) return;
        if (!tabletScrollPositioned) {
            tabletScrollPositioned = true;
            pointTabletMouse(videoX(null, multiTouch.x), videoY(null, multiTouch.y));
            FarLoomEventLog.record("stream", "tablet_gesture",
                    multiTouch.kind == FarLoomGestures.Kind.PINCH ? "zoom" : "scroll");
        }
        if (multiTouch.kind == FarLoomGestures.Kind.PINCH) {
            tabletZoomSteps += Math.log(multiTouch.factor) / Math.log(1.18);
            int steps = (int) tabletZoomSteps;
            if (steps == 0) return;
            tabletZoomSteps -= steps;
            short ctrl = keyboardTranslator.translate(KeyEvent.KEYCODE_CTRL_LEFT, -1);
            int modifiers = modifierFlags | remoteKeys.imeModifierFlags();
            boolean synthesizeCtrl = (modifiers & KeyboardPacket.MODIFIER_CTRL) == 0;
            byte withCtrl = (byte) (modifiers | KeyboardPacket.MODIFIER_CTRL);
            if (synthesizeCtrl) sendTrackedKey(ctrl, KeyboardPacket.KEY_DOWN, withCtrl, 0);
            conn.sendMouseHighResScroll((short) (steps * 120));
            if (synthesizeCtrl) sendTrackedKey(ctrl, KeyboardPacket.KEY_UP, (byte) modifiers, 0);
        } else {
            sendTwoFingerScroll(-multiTouch.scrollX, multiTouch.scrollY);
        }
    }

    private boolean handleTabletMouse(int action, float sx, float sy, int x, int y, long time) {
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                tabletSingleScroll = false;
                zoomTapX = x;
                zoomTapY = y;
                zoomFingerDownTime = time;
                oneFingerDrag.begin(sx, sy, ViewConfiguration.get(this).getScaledTouchSlop(), true);
                break;
            case MotionEvent.ACTION_MOVE:
            case MotionEvent.ACTION_UP:
                if (oneFingerDrag.move(sx, sy)) {
                    if (!tabletDragging && !tabletSingleScroll) {
                        pointTabletMouse(zoomTapX, zoomTapY);
                        if (time - zoomFingerDownTime >= ViewConfiguration.getLongPressTimeout()) {
                            sendMouseButton(MouseButtonPacket.BUTTON_LEFT, true);
                            tabletDragging = true;
                        } else tabletSingleScroll = true;
                        FarLoomEventLog.record("stream", "tablet_gesture", tabletDragging ? "drag" : "scroll");
                    }
                    if (tabletDragging) pointTabletMouse(x, y);
                    else {
                        short vertical = (short) Math.round(oneFingerDrag.dy * 3);
                        short horizontal = (short) Math.round(-oneFingerDrag.dx * 3);
                        if (vertical != 0) conn.sendMouseHighResScroll(vertical);
                        if (horizontal != 0) conn.sendMouseHighResHScroll(horizontal);
                    }
                }
                if (action == MotionEvent.ACTION_UP) {
                    long held = time - zoomFingerDownTime;
                    boolean tap = oneFingerDrag.finish(held, Long.MAX_VALUE);
                    if (tabletDragging) {
                        sendMouseButton(MouseButtonPacket.BUTTON_LEFT, false);
                        tabletDragging = false;
                    } else if (tap) {
                        boolean longPress = held >= ViewConfiguration.getLongPressTimeout();
                        byte button = longPress ? MouseButtonPacket.BUTTON_RIGHT : MouseButtonPacket.BUTTON_LEFT;
                        pointTabletMouse(x, y);
                        sendMouseButton(button, true);
                        sendMouseButton(button, false);
                        if (!longPress) inputViewport.recordTap(x, y, streamView.getWidth(), streamView.getHeight());
                        FarLoomEventLog.record("stream", "tablet_gesture", longPress ? "long_press" : "tap");
                    }
                    tabletSingleScroll = false;
                }
                break;
        }
        return true;
    }

    private void cancelTwoFingerClick() {
        if (!twoFingerClickHeld) return;
        streamView.removeCallbacks(releaseTwoFingerClick);
        releaseTwoFingerClick.run();
    }

    private void sendTwoFingerClick() {
        byte right = MouseButtonPacket.BUTTON_RIGHT;
        if ((sentMouseButtons & (1 << right)) != 0) return;
        sendMouseButton(right, true);
        twoFingerClickHeld = true;
        streamView.postDelayed(releaseTwoFingerClick, FarLoomGestures.clickHoldMillis());
        FarLoomEventLog.record("stream", "two_finger_click");
    }

    private static short wheelDelta(float distance) {
        return (short) Math.max(Short.MIN_VALUE, Math.min(Short.MAX_VALUE, Math.round(distance * 3)));
    }

    private void sendTwoFingerScroll(float dx, float dy) {
        short horizontal = wheelDelta(dx), vertical = wheelDelta(dy);
        if (vertical != 0) conn.sendMouseHighResScroll(vertical);
        if (horizontal != 0) conn.sendMouseHighResHScroll(horizontal);
    }

    private boolean handleFinger(View view, MotionEvent e) {
        if (virtualController != null && virtualController.getControllerMode() != VirtualController.ControllerMode.Active) return true;
        int action = e.getActionMasked();
        int count = e.getPointerCount(), first = 0, second = 1;
        if (action == MotionEvent.ACTION_CANCEL) {
            cancelFingerInput();
            return true;
        }
        boolean tabletDesktop = tabletTouchActive() && !nativeTouchSupported;
        if (tabletTouchActive() && nativeTouchSupported) return handleTabletTouch(view, e);
        if (!prefConfig.touchscreenTrackpad) {
            // The full-screen touch layer receives both video and letterbox fingers in the same event.
            int changed = e.getActionIndex();
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
                if (action == MotionEvent.ACTION_DOWN) directFingers.reset();
                action = directFingers.add(e.getPointerId(changed), onVisibleVideo(view, e.getX(changed), e.getY(changed)));
                if (action < 0) return true;
            } else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) {
                count = directFingers.count();
                action = directFingers.remove(e.getPointerId(changed));
                if (action < 0) return true;
            } else {
                changed = -1;
            }
            boolean lifting = action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP;
            if (!lifting) count = directFingers.count();
            if (count == 0) return true;
            if (count < e.getPointerCount() && count <= 2) {
                first = second = -1;
                for (int index = 0; index < e.getPointerCount(); index++) {
                    if (!directFingers.contains(e.getPointerId(index)) && !(lifting && index == changed)) continue;
                    if (first == -1) first = index;
                    else { second = index; break; }
                }
                if (first == -1 || (count == 2 && second == -1)) return true;
            }
        }
        if ((action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP) && isCancelledUp(e)) {
            cancelFingerInput();
            return true;
        }
        int touchSlop = ViewConfiguration.get(this).getScaledTouchSlop();
        if (action == MotionEvent.ACTION_DOWN) {
            multiTouch.end(); awaitFreshTouch = false; threeFingerDownTime = 0;
            first = e.getActionIndex();
            firstFingerDownTime = e.getEventTime();
            firstFingerX = displayX(view, e.getX(first));
            firstFingerY = displayY(view, e.getY(first));
            secondFingerClickAllowed = !tabletDesktop && !rightHeld && !rightArmed &&
                    (!prefConfig.touchscreenTrackpad || !showPointerButtons);
        } else if (awaitFreshTouch) return true;
        if (action == MotionEvent.ACTION_POINTER_DOWN && count >= 3) {
            cancelFingerGesture();
            if (!tabletDesktop && count == 3) { threeFingerDownTime = e.getEventTime(); awaitFreshTouch = false; }
            return true;
        }
        if (threeFingerDownTime != 0) {
            if (action == MotionEvent.ACTION_UP) {
                if (e.getEventTime() - threeFingerDownTime < THREE_FINGER_TAP_THRESHOLD) toggleKeyboard();
                cancelFingerInput();
            }
            return true;
        }
        if (action == MotionEvent.ACTION_POINTER_DOWN && count == 2) {
            cancelFingerGesture(); awaitFreshTouch = false;
            tabletScrollPositioned = false;
            tabletZoomSteps = 0;
            float ax = displayX(view, e.getX(first)), ay = displayY(view, e.getY(first));
            float bx = displayX(view, e.getX(second)), by = displayY(view, e.getY(second));
            boolean canTap = secondFingerClickAllowed &&
                    FarLoomGestures.isClickDuration(e.getEventTime() - firstFingerDownTime) &&
                    FarLoomGestures.withinSlop(ax - firstFingerX, ay - firstFingerY, touchSlop);
            DisplayMetrics metrics = getResources().getDisplayMetrics();
            multiTouch.begin(ax, ay, bx, by, touchSlop, metrics.density,
                    Math.min(metrics.widthPixels, metrics.heightPixels), e.getEventTime(),
                    canTap, viewport.scale > 1, tabletDesktop);
            return true;
        }
        if (multiTouch.kind != FarLoomGestures.Kind.IDLE) {
            if (count == 2 && (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_POINTER_UP)) {
                for (int i = 0; i < e.getHistorySize(); i++) {
                    multiTouch.checkTapMovement(displayX(view, e.getHistoricalX(first, i)),
                            displayY(view, e.getHistoricalY(first, i)), displayX(view, e.getHistoricalX(second, i)),
                            displayY(view, e.getHistoricalY(second, i)));
                }
                multiTouch.move(displayX(view, e.getX(first)), displayY(view, e.getY(first)),
                        displayX(view, e.getX(second)), displayY(view, e.getY(second)), e.getEventTime());
                if (tabletDesktop) tabletDesktopGesture();
                else if (multiTouch.kind == FarLoomGestures.Kind.PINCH || multiTouch.kind == FarLoomGestures.Kind.PAN) {
                    pinchViewport(multiTouch.kind == FarLoomGestures.Kind.PAN ? 1 : multiTouch.factor,
                            multiTouch.oldX - streamView.getLeft(), multiTouch.oldY - streamView.getTop(),
                            multiTouch.x - streamView.getLeft(), multiTouch.y - streamView.getTop());
                    applyViewport();
                } else if (multiTouch.kind == FarLoomGestures.Kind.SCROLL) {
                    if (!tabletScrollPositioned && !prefConfig.touchscreenTrackpad) {
                        tabletScrollPositioned = true;
                        pointTabletMouse(videoX(null, multiTouch.x), videoY(null, multiTouch.y));
                    }
                    sendTwoFingerScroll(-multiTouch.scrollX, multiTouch.scrollY);
                }
            }
            if (action == MotionEvent.ACTION_POINTER_UP || action == MotionEvent.ACTION_UP) {
                if (action == MotionEvent.ACTION_POINTER_UP && count == 2 && multiTouch.isTap(e.getEventTime())) {
                    if (!prefConfig.touchscreenTrackpad)
                        pointTabletMouse(videoX(null, firstFingerX), videoY(null, firstFingerY));
                    sendTwoFingerClick();
                }
                multiTouch.end(); awaitFreshTouch = true;
                if (!tabletDesktop && action == MotionEvent.ACTION_POINTER_UP && count == 2 && viewport.scale > 1 &&
                        (!prefConfig.touchscreenTrackpad || singleFingerScroll) &&
                        !rightHeld && !rightArmed) {
                    int remaining = e.getActionIndex() == first ? second : first;
                    oneFingerDrag.begin(displayX(view, e.getX(remaining)), displayY(view, e.getY(remaining)),
                            ViewConfiguration.get(this).getScaledTouchSlop(), false);
                    zoomFingerDownTime = e.getEventTime();
                    contentScrollGesture = singleFingerScroll; scrollTargeted = false;
                    scrollAnchorX = (int) videoX(view, e.getX(remaining));
                    scrollAnchorY = (int) videoY(view, e.getY(remaining));
                    scrollAnchorVisible = onVisibleVideo(view, e.getX(remaining), e.getY(remaining));
                    awaitFreshTouch = false;
                }
            }
            return true;
        }
        if (count != 1) return true;
        TouchContext primary = touchContextMap[0];
        RelativeTouchContext relative = primary instanceof RelativeTouchContext ? (RelativeTouchContext) primary : null;
        float sx = displayX(view, e.getX(first)), sy = displayY(view, e.getY(first));
        if (secondFingerClickAllowed && action == MotionEvent.ACTION_MOVE) {
            for (int i = 0; i < e.getHistorySize() && secondFingerClickAllowed; i++) {
                float hx = displayX(view, e.getHistoricalX(first, i));
                float hy = displayY(view, e.getHistoricalY(first, i));
                secondFingerClickAllowed = FarLoomGestures.withinSlop(hx - firstFingerX, hy - firstFingerY, touchSlop);
            }
            secondFingerClickAllowed &= FarLoomGestures.withinSlop(sx - firstFingerX, sy - firstFingerY, touchSlop);
        }
        int x = relative != null ? (int) sx : (int) videoX(view, e.getX(first));
        int y = relative != null ? (int) sy : (int) videoY(view, e.getY(first));
        if (tabletDesktop) return handleTabletMouse(action, sx, sy, x, y, e.getEventTime());
        if (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_UP) {
            inputViewport.moveTap(sx, sy);
        }
        if (oneFingerDrag.active() && (action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_UP)) {
            // Read screen-space coordinates before changing the SurfaceView transform.
            if (oneFingerDrag.move(sx, sy)) {
                if (contentScrollGesture) {
                    if (!scrollTargeted) {
                        scrollTargeted = true;
                        if (scrollAnchorVisible) conn.sendMousePosition(
                                (short) Math.max(0, Math.min(streamView.getWidth(), scrollAnchorX)),
                                (short) Math.max(0, Math.min(streamView.getHeight(), scrollAnchorY)),
                                (short) streamView.getWidth(), (short) streamView.getHeight());
                    }
                    short distance = wheelDelta(oneFingerDrag.dy);
                    if (distance != 0) conn.sendMouseHighResScroll(distance);
                } else {
                    panViewport(oneFingerDrag.dx, oneFingerDrag.dy);
                    applyViewport();
                }
            }
            if (action == MotionEvent.ACTION_UP &&
                    oneFingerDrag.finish(e.getEventTime() - zoomFingerDownTime, FarLoomGestures.CLICK_TIMEOUT_MS)) {
                primary.setPrimaryButton(MouseButtonPacket.BUTTON_LEFT);
                primary.setPointerCount(1);
                primary.touchDownEvent(zoomTapX, zoomTapY, e.getEventTime(), true);
                primary.touchUpEvent(zoomTapX, zoomTapY, e.getEventTime());
                primary.setPointerCount(0);
                if (!prefConfig.touchscreenTrackpad && !primary.isCancelled())
                    inputViewport.recordTap(zoomTapX, zoomTapY, streamView.getWidth(), streamView.getHeight());
            }
            return true;
        }
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                boolean right = rightHeld || rightArmed;
                oneFingerDrag.cancel();
                if ((viewport.scale > 1 && relative == null || singleFingerScroll) && !right) {
                    primary.cancelTouch();
                    oneFingerDrag.begin(sx, sy, ViewConfiguration.get(this).getScaledTouchSlop(), true);
                    zoomTapX = x; zoomTapY = y; zoomFingerDownTime = e.getEventTime();
                    contentScrollGesture = singleFingerScroll; scrollTargeted = false;
                    scrollAnchorX = (int) videoX(view, e.getX(first));
                    scrollAnchorY = (int) videoY(view, e.getY(first));
                    scrollAnchorVisible = onVisibleVideo(view, e.getX(first), e.getY(first));
                    return true;
                }
                if (right) consumeRightModifier();
                if (!prefConfig.touchscreenTrackpad && !right)
                    inputViewport.beginTap(x, y, sx, sy,
                            streamView.getWidth(), streamView.getHeight(),
                            ViewConfiguration.get(this).getScaledTouchSlop(), e.getEventTime());
                else inputViewport.cancelTap();
                primary.setPrimaryButton(right ? MouseButtonPacket.BUTTON_RIGHT : MouseButtonPacket.BUTTON_LEFT);
                primary.setPointerCount(1);
                if (relative != null) relative.touchDownEvent(sx, sy, e.getEventTime(), true);
                else primary.touchDownEvent(x, y, e.getEventTime(), true);
                return true;
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < e.getHistorySize(); i++) {
                    float hx = e.getHistoricalX(first, i), hy = e.getHistoricalY(first, i);
                    long time = e.getHistoricalEventTime(i);
                    if (relative != null) relative.touchMoveEvent(displayX(view, hx), displayY(view, hy), time);
                    else primary.touchMoveEvent((int) videoX(view, hx), (int) videoY(view, hy), time);
                }
                if (relative != null) relative.touchMoveEvent(sx, sy, e.getEventTime());
                else primary.touchMoveEvent(x, y, e.getEventTime());
                return true;
            case MotionEvent.ACTION_UP:
                if (relative != null) relative.touchUpEvent(sx, sy, e.getEventTime());
                else primary.touchUpEvent(x, y, e.getEventTime());
                inputViewport.finishTap(e.getEventTime(), FarLoomGestures.CLICK_TIMEOUT_MS,
                        !prefConfig.touchscreenTrackpad && !primary.isCancelled());
                primary.setPointerCount(0); return true;
            default: return false;
        }
    }

    private static boolean isCancelledUp(MotionEvent e) {
        return Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU && (e.getFlags() & MotionEvent.FLAG_CANCELED) != 0;
    }

    private void updateSessionTools() {
        if (sessionTools == null) return;
        boolean visible = connected && !isHidingOverlays;
        sessionBar.setVisibility(visible ? View.VISIBLE : View.GONE);
        singleFingerScrollButton.setEnabled(!sessionViewOnly && !tabletTouchActive());
        findViewById(R.id.flSessionKeyboard).setEnabled(!sessionViewOnly);
        findViewById(R.id.flSessionDesktop).setEnabled(!sessionViewOnly);
        findViewById(R.id.flSessionWindows).setEnabled(!sessionViewOnly);
        updateMouseControls();
        if (visible) {
            sessionBar.bringToFront(); rightModifier.bringToFront(); keyboardControls.bringToFront();
            updateRightModifier(); sessionLayout.requestApplyInsets();
        }
        else {
            if (sessionMenu != null) sessionMenu.dismiss();
            rightHeld = rightArmed = false; updateRightModifier();
            if (viewport.scale != 1) resetZoom();
        }
        updateKeyboardControls();
    }

    private void updateMouseControls() {
        if (mouseControls != null) mouseControls.update(prefConfig.touchscreenTrackpad, virtualMouse,
                connected && !isHidingOverlays && !sessionViewOnly && sessionMenu == null &&
                        (!prefConfig.touchscreenTrackpad || showPointerButtons));
    }

    private void installSessionInsets() {
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING);
        View videoArea = findViewById(R.id.flVideoViewport);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            sessionLayout.setOnApplyWindowInsetsListener((view, insets) -> {
                fitVideoAroundCutout(videoArea, insets);
                android.graphics.Insets safe = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                updateKeyboardInsets(insets.isVisible(WindowInsets.Type.ime()), safe.left, safe.top, safe.right, safe.bottom);
                return insets;
            });
        } else {
            Rect safe = new Rect();
            Rect visibleFrame = new Rect();
            int[] location = new int[2];
            keyboardLayoutListener = () -> {
                sessionLayout.getWindowVisibleDisplayFrame(visibleFrame);
                sessionLayout.getLocationOnScreen(location);
                int occluded = sessionLayout.getHeight() + location[1] - visibleFrame.bottom;
                boolean keyboard = occluded - safe.bottom > Math.round(120 * getResources().getDisplayMetrics().density);
                updateKeyboardInsets(keyboard, safe.left, safe.top, safe.right, keyboard ? occluded : safe.bottom);
            };
            sessionLayout.setOnApplyWindowInsetsListener((view, insets) -> {
                fitVideoAroundCutout(videoArea, insets);
                safe.set(insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(),
                        insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom());
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P && insets.getDisplayCutout() != null) {
                    safe.left = Math.max(safe.left, insets.getDisplayCutout().getSafeInsetLeft());
                    safe.top = Math.max(safe.top, insets.getDisplayCutout().getSafeInsetTop());
                    safe.right = Math.max(safe.right, insets.getDisplayCutout().getSafeInsetRight());
                    safe.bottom = Math.max(safe.bottom, insets.getDisplayCutout().getSafeInsetBottom());
                }
                keyboardLayoutListener.onGlobalLayout();
                return insets;
            });
            sessionLayout.getViewTreeObserver().addOnGlobalLayoutListener(keyboardLayoutListener);
        }
    }

    private static void fitVideoAroundCutout(View videoArea, WindowInsets insets) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.P) return;
        android.view.DisplayCutout cutout = insets.getDisplayCutout();
        videoArea.setPadding(cutout == null ? 0 : cutout.getSafeInsetLeft(), cutout == null ? 0 : cutout.getSafeInsetTop(),
                cutout == null ? 0 : cutout.getSafeInsetRight(), cutout == null ? 0 : cutout.getSafeInsetBottom());
    }

    private void updateKeyboardInsets(boolean visible, int left, int top, int right, int bottom) {
        boolean changed = imeVisible != visible;
        boolean modeHideCompleted = inputModeHidePending && !visible;
        if (modeHideCompleted) inputModeHidePending = false;
        boolean dismissed = imeVisible && !visible && inputAreaOpen && keyboardInputMode && !modeHideCompleted;
        imeVisible = visible;
        sessionLayout.setOcclusion(visible, left, top, right, bottom);
        if (dismissed) hideSessionKeyboard();
        else if (modeHideCompleted && inputAreaOpen && keyboardInputMode) {
            // A rapid Ctrl -> Aa reversal may receive the earlier hide last.
            showKeyboardAfterSheet = true;
            showKeyboardWhenFocused();
        }
        if (changed) updateKeyboardControls();
    }

    private void updateKeyboardControls() {
        if (keyboardControls == null) return;
        runOnUiThread(() -> {
            keyboardControls.setModifiers(streamView.getPendingKeyModifiers());
            keyboardControls.setKeyboardMode(keyboardInputMode);
            keyboardControls.setVisibility(connected && !isHidingOverlays && !sessionViewOnly &&
                    sessionMenu == null && inputAreaOpen ? View.VISIBLE : View.GONE);
        });
    }

    private void hideSessionKeyboard() {
        if (streamView == null) return;
        showKeyboardAfterSheet = false;
        inputModeHidePending = false;
        inputAreaOpen = false;
        inputEditorNeedsRestart = true;
        cancelFingerInput();
        streamView.dismissTextInput();
        hideSystemKeyboard();
        if (inputViewport.close(viewport)) applyViewport();
        updateKeyboardControls();
    }

    private void hideSystemKeyboard() {
        if (Build.VERSION.SDK_INT >= 30 && streamView.getWindowInsetsController() != null)
            streamView.getWindowInsetsController().hide(WindowInsets.Type.ime());
        else ((InputMethodManager)getSystemService(INPUT_METHOD_SERVICE)).hideSoftInputFromWindow(streamView.getWindowToken(), 0);
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);

        // Set requested orientation for possible new screen size
        setPreferredOrientationForCurrentDisplay();

        if (virtualController != null) {
            // Refresh layout of OSC for possible new screen size
            virtualController.refreshLayout();
        }

        // Hide on-screen overlays in PiP mode
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            if (isInPictureInPictureMode()) {
                isHidingOverlays = true;

                if (virtualController != null) {
                    virtualController.hide();
                }

                performanceOverlayView.setVisibility(View.GONE);
                notificationOverlayView.setVisibility(View.GONE);

                // Disable sensors while in PiP mode
                controllerHandler.disableSensors();

                // Update GameManager state to indicate we're in PiP (still gaming, but interruptible)
                UiHelper.notifyStreamEnteringPiP(this);
            }
            else {
                isHidingOverlays = false;

                // Restore overlays to previous state when leaving PiP

                if (virtualController != null) {
                    virtualController.show();
                }

                if (prefConfig.enablePerfOverlay) {
                    performanceOverlayView.setVisibility(View.VISIBLE);
                }

                notificationOverlayView.setVisibility(requestedNotificationOverlayVisibility);

                // Enable sensors again after exiting PiP
                controllerHandler.enableSensors();

                // Update GameManager state to indicate we're out of PiP (gaming, non-interruptible)
                UiHelper.notifyStreamExitingPiP(this);
            }
        }
        updateSessionTools();
    }

    @TargetApi(Build.VERSION_CODES.O)
    private PictureInPictureParams getPictureInPictureParams(boolean autoEnter) {
        PictureInPictureParams.Builder builder =
                new PictureInPictureParams.Builder()
                        .setAspectRatio(new Rational(prefConfig.width, prefConfig.height))
                        .setSourceRectHint(new Rect(
                                streamView.getLeft(), streamView.getTop(),
                                streamView.getRight(), streamView.getBottom()));

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            builder.setAutoEnterEnabled(autoEnter);
            builder.setSeamlessResizeEnabled(true);
        }

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            if (appName != null) {
                builder.setTitle(appName);
                if (pcName != null) {
                    builder.setSubtitle(pcName);
                }
            }
            else if (pcName != null) {
                builder.setTitle(pcName);
            }
        }

        return builder.build();
    }

    private void updatePipAutoEnter() {
        if (!prefConfig.enablePip) {
            return;
        }

        boolean autoEnter = connected && suppressPipRefCount == 0;

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            setPictureInPictureParams(getPictureInPictureParams(autoEnter));
        }
        else {
            autoEnterPip = autoEnter;
        }
    }

    public void setMetaKeyCaptureState(boolean enabled) {
        // Android has native keyboard capture support starting in API 36.1
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.BAKLAVA && Build.VERSION.SDK_INT_FULL >= Build.VERSION_CODES_FULL.BAKLAVA_1) {
            WindowManager.LayoutParams windowLayoutParams = getWindow().getAttributes();
            windowLayoutParams.setKeyboardCaptureEnabled(enabled);
            getWindow().setAttributes(windowLayoutParams);
        }
        else {
            // This uses custom APIs present on some Samsung devices to allow capture of
            // meta key events while streaming.
            try {
                Class<?> semWindowManager = Class.forName("com.samsung.android.view.SemWindowManager");
                Method getInstanceMethod = semWindowManager.getMethod("getInstance");
                Object manager = getInstanceMethod.invoke(null);

                if (manager != null) {
                    Class<?>[] parameterTypes = new Class<?>[2];
                    parameterTypes[0] = ComponentName.class;
                    parameterTypes[1] = boolean.class;
                    Method requestMetaKeyEventMethod = semWindowManager.getDeclaredMethod("requestMetaKeyEvent", parameterTypes);
                    requestMetaKeyEventMethod.invoke(manager, this.getComponentName(), enabled);
                }
                else {
                    LimeLog.warning("SemWindowManager.getInstance() returned null");
                }
            } catch (ClassNotFoundException ignored) {
            } catch (NoSuchMethodException e) {
                e.printStackTrace();
            } catch (InvocationTargetException e) {
                e.printStackTrace();
            } catch (IllegalAccessException e) {
                e.printStackTrace();
            }
        }
    }

    @Override
    public void onUserLeaveHint() {
        super.onUserLeaveHint();

        // PiP is only supported on Oreo and later, and we don't need to manually enter PiP on
        // Android S and later. On Android R, we will use onPictureInPictureRequested() instead.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && Build.VERSION.SDK_INT < Build.VERSION_CODES.R) {
            if (autoEnterPip) {
                tryEnterPictureInPicture(false);
            }
        }
    }

    @Override
    @TargetApi(Build.VERSION_CODES.R)
    public boolean onPictureInPictureRequested() {
        // Enter PiP when requested unless we're on Android 12 which supports auto-enter.
        if (autoEnterPip && Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            return tryEnterPictureInPicture(false);
        }
        return false;
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);

        if (!hasFocus && rightModifier != null) {
            releaseRemoteInputs(); rightHeld = rightArmed = false; updateRightModifier();
            streamView.cancelTextInput();
            streamView.clearKeyTracking();
        }

        // We can't guarantee the state of modifiers keys which may have
        // lifted while focus was not on us. Clear the modifier state.
        this.modifierFlags = 0;

        // With Android native pointer capture, capture is lost when focus is lost,
        // so it must be requested again when focus is regained.
        if (inputCaptureProvider != null) inputCaptureProvider.onWindowFocusChanged(hasFocus);
        if (hasFocus && streamView != null) {
            ((InputMethodManager)getSystemService(INPUT_METHOD_SERVICE)).restartInput(streamView);
            showKeyboardWhenFocused();
            showPipWhenFocused();
        }
    }

    private boolean isRefreshRateEqualMatch(float refreshRate) {
        return refreshRate >= prefConfig.fps &&
                refreshRate <= prefConfig.fps + 3;
    }

    private boolean isRefreshRateGoodMatch(float refreshRate) {
        return refreshRate >= prefConfig.fps &&
                Math.round(refreshRate) % prefConfig.fps <= 3;
    }

    private boolean mayReduceRefreshRate() {
        return prefConfig.framePacing == PreferenceConfiguration.FRAME_PACING_CAP_FPS ||
                prefConfig.framePacing == PreferenceConfiguration.FRAME_PACING_MAX_SMOOTHNESS ||
                (prefConfig.framePacing == PreferenceConfiguration.FRAME_PACING_BALANCED && prefConfig.reduceRefreshRate);
    }

    private float prepareDisplayForRendering() {
        Display display = getWindowManager().getDefaultDisplay();
        WindowManager.LayoutParams windowLayoutParams = getWindow().getAttributes();
        float displayRefreshRate;

        // On M, we can explicitly set the optimal display mode
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            Display.Mode bestMode = display.getMode();
            boolean isNativeResolutionStream = PreferenceConfiguration.isNativeResolution(prefConfig.width, prefConfig.height);
            boolean refreshRateIsGood = isRefreshRateGoodMatch(bestMode.getRefreshRate());
            boolean refreshRateIsEqual = isRefreshRateEqualMatch(bestMode.getRefreshRate());

            LimeLog.info("Current display mode: "+bestMode.getPhysicalWidth()+"x"+
                    bestMode.getPhysicalHeight()+"x"+bestMode.getRefreshRate());

            for (Display.Mode candidate : display.getSupportedModes()) {
                boolean refreshRateReduced = candidate.getRefreshRate() < bestMode.getRefreshRate();
                boolean resolutionReduced = candidate.getPhysicalWidth() < bestMode.getPhysicalWidth() ||
                        candidate.getPhysicalHeight() < bestMode.getPhysicalHeight();
                boolean resolutionFitsStream = candidate.getPhysicalWidth() >= prefConfig.width &&
                        candidate.getPhysicalHeight() >= prefConfig.height;

                LimeLog.info("Examining display mode: "+candidate.getPhysicalWidth()+"x"+
                        candidate.getPhysicalHeight()+"x"+candidate.getRefreshRate());

                if (candidate.getPhysicalWidth() > 4096 && prefConfig.width <= 4096) {
                    // Avoid resolutions options above 4K to be safe
                    continue;
                }

                // On non-4K streams, we force the resolution to never change unless it's above
                // 60 FPS, which may require a resolution reduction due to HDMI bandwidth limitations,
                // or it's a native resolution stream.
                if (prefConfig.width < 3840 && prefConfig.fps <= 60 && !isNativeResolutionStream) {
                    if (display.getMode().getPhysicalWidth() != candidate.getPhysicalWidth() ||
                            display.getMode().getPhysicalHeight() != candidate.getPhysicalHeight()) {
                        continue;
                    }
                }

                // Make sure the resolution doesn't regress unless if it's over 60 FPS
                // where we may need to reduce resolution to achieve the desired refresh rate.
                if (resolutionReduced && !(prefConfig.fps > 60 && resolutionFitsStream)) {
                    continue;
                }

                if (mayReduceRefreshRate() && refreshRateIsEqual && !isRefreshRateEqualMatch(candidate.getRefreshRate())) {
                    // If we had an equal refresh rate and this one is not, skip it. In min latency
                    // mode, we want to always prefer the highest frame rate even though it may cause
                    // microstuttering.
                    continue;
                }
                else if (refreshRateIsGood) {
                    // We've already got a good match, so if this one isn't also good, it's not
                    // worth considering at all.
                    if (!isRefreshRateGoodMatch(candidate.getRefreshRate())) {
                        continue;
                    }

                    if (mayReduceRefreshRate()) {
                        // User asked for the lowest possible refresh rate, so don't raise it if we
                        // have a good match already
                        if (candidate.getRefreshRate() > bestMode.getRefreshRate()) {
                            continue;
                        }
                    }
                    else {
                        // User asked for the highest possible refresh rate, so don't reduce it if we
                        // have a good match already
                        if (refreshRateReduced) {
                            continue;
                        }
                    }
                }
                else if (!isRefreshRateGoodMatch(candidate.getRefreshRate())) {
                    // We didn't have a good match and this match isn't good either, so just don't
                    // reduce the refresh rate.
                    if (refreshRateReduced) {
                        continue;
                    }
                } else {
                    // We didn't have a good match and this match is good. Prefer this refresh rate
                    // even if it reduces the refresh rate. Lowering the refresh rate can be beneficial
                    // when streaming a 60 FPS stream on a 90 Hz device. We want to select 60 Hz to
                    // match the frame rate even if the active display mode is 90 Hz.
                }

                bestMode = candidate;
                refreshRateIsGood = isRefreshRateGoodMatch(candidate.getRefreshRate());
                refreshRateIsEqual = isRefreshRateEqualMatch(candidate.getRefreshRate());
            }

            LimeLog.info("Best display mode: "+bestMode.getPhysicalWidth()+"x"+
                    bestMode.getPhysicalHeight()+"x"+bestMode.getRefreshRate());

            // Only apply new window layout parameters if we've actually changed the display mode
            if (display.getMode().getModeId() != bestMode.getModeId()) {
                // If we only changed refresh rate and we're on an OS that supports Surface.setFrameRate()
                // use that instead of using preferredDisplayModeId to avoid the possibility of triggering
                // bugs that can cause the system to switch from 4K60 to 4K24 on Chromecast 4K.
                if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S ||
                        display.getMode().getPhysicalWidth() != bestMode.getPhysicalWidth() ||
                        display.getMode().getPhysicalHeight() != bestMode.getPhysicalHeight()) {
                    // Apply the display mode change
                    windowLayoutParams.preferredDisplayModeId = bestMode.getModeId();
                    getWindow().setAttributes(windowLayoutParams);
                }
                else {
                    LimeLog.info("Using setFrameRate() instead of preferredDisplayModeId due to matching resolution");
                }
            }
            else {
                LimeLog.info("Current display mode is already the best display mode");
            }

            displayRefreshRate = bestMode.getRefreshRate();
        }
        // On L, we can at least tell the OS that we want a refresh rate
        else {
            float bestRefreshRate = display.getRefreshRate();
            for (float candidate : display.getSupportedRefreshRates()) {
                LimeLog.info("Examining refresh rate: "+candidate);

                if (candidate > bestRefreshRate) {
                    // Ensure the frame rate stays around 60 Hz for <= 60 FPS streams
                    if (prefConfig.fps <= 60) {
                        if (candidate >= 63) {
                            continue;
                        }
                    }

                    bestRefreshRate = candidate;
                }
            }

            LimeLog.info("Selected refresh rate: "+bestRefreshRate);
            windowLayoutParams.preferredRefreshRate = bestRefreshRate;
            displayRefreshRate = bestRefreshRate;

            // Apply the refresh rate change
            getWindow().setAttributes(windowLayoutParams);
        }

        streamView.setVideoSize(prefConfig.width, prefConfig.height);

        // Set the desired refresh rate that will get passed into setFrameRate() later
        desiredRefreshRate = displayRefreshRate;

        if (getPackageManager().hasSystemFeature(PackageManager.FEATURE_TELEVISION) ||
                getPackageManager().hasSystemFeature(PackageManager.FEATURE_LEANBACK)) {
            // TVs may take a few moments to switch refresh rates, and we can probably assume
            // it will be eventually activated.
            // TODO: Improve this
            return displayRefreshRate;
        }
        else {
            // Use the lower of the current refresh rate and the selected refresh rate.
            // The preferred refresh rate may not actually be applied (ex: Battery Saver mode).
            return Math.min(getWindowManager().getDefaultDisplay().getRefreshRate(), displayRefreshRate);
        }
    }

    @SuppressLint("InlinedApi")
    private final Runnable hideSystemUi = new Runnable() {
            @Override
            public void run() {
                // TODO: Do we want to use WindowInsetsController here on R+ instead of
                // SYSTEM_UI_FLAG_IMMERSIVE_STICKY? They seem to do the same thing as of S...

                // In multi-window mode on N+, we need to drop our layout flags or we'll
                // be drawing underneath the system UI.
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && isInMultiWindowMode()) {
                    Game.this.getWindow().getDecorView().setSystemUiVisibility(
                            View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
                }
                else {
                    // Use immersive mode
                    Game.this.getWindow().getDecorView().setSystemUiVisibility(
                            View.SYSTEM_UI_FLAG_LAYOUT_STABLE |
                            View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION |
                            View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN |
                            View.SYSTEM_UI_FLAG_HIDE_NAVIGATION |
                            View.SYSTEM_UI_FLAG_FULLSCREEN |
                            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
                }
            }
    };

    private void hideSystemUi(int delay) {
        Handler h = getWindow().getDecorView().getHandler();
        if (h != null) {
            h.removeCallbacks(hideSystemUi);
            h.postDelayed(hideSystemUi, delay);
        }
    }

    @Override
    @TargetApi(Build.VERSION_CODES.N)
    public void onMultiWindowModeChanged(boolean isInMultiWindowMode) {
        super.onMultiWindowModeChanged(isInMultiWindowMode);
        FarLoomEventLog.record("stream", "multi_window", "enabled=" + isInMultiWindowMode);

        // In multi-window, we don't want to use the full-screen layout
        // flag. It will cause us to collide with the system UI.
        // This function will also be called for PiP so we can cover
        // that case here too.
        if (isInMultiWindowMode) {
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
            if (decoderRenderer != null) decoderRenderer.notifyVideoBackground();
        }
        else {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
            if (decoderRenderer != null) decoderRenderer.notifyVideoForeground();
        }

        // Correct the system UI visibility flags
        hideSystemUi(50);
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        if (sessionDisplays != null) sessionDisplays.close();
        if (sessionAudio != null) sessionAudio.close();
        if (sessionBitrate != null) sessionBitrate.close();
        if (sessionLayout != null && keyboardLayoutListener != null)
            sessionLayout.getViewTreeObserver().removeOnGlobalLayoutListener(keyboardLayoutListener);

        if (controllerHandler != null) {
            controllerHandler.destroy();
        }
        if (keyboardTranslator != null) {
            InputManager inputManager = (InputManager) getSystemService(Context.INPUT_SERVICE);
            inputManager.unregisterInputDeviceListener(keyboardTranslator);
        }

        if (lowLatencyWifiLock != null) {
            lowLatencyWifiLock.release();
        }
        if (highPerfWifiLock != null) {
            highPerfWifiLock.release();
        }

        if (connectedToUsbDriverService) {
            // Unbind from the discovery service
            unbindService(usbDriverServiceConnection);
        }

        // Destroy the capture provider
        if (inputCaptureProvider != null) inputCaptureProvider.destroy();
    }

    @Override protected void onResume() {
        super.onResume();
        foreground = true;
        finishPendingRestart();
        startVideoWatch();
    }

    @Override
    protected void onPause() {
        foreground = false;
        videoWatchHandler.removeCallbacks(videoWatch);
        if (sessionDisplays != null) sessionDisplays.cancel();
        if (sessionAudio != null) sessionAudio.cancel();
        showKeyboardAfterSheet = false;
        enterPipAfterSheet = false;
        releaseRemoteInputs();
        hideSessionKeyboard();
        if (streamView != null) streamView.cancelTextInput();
        if (isFinishing()) {
            // Stop any further input device notifications before we lose focus (and pointer capture)
            if (controllerHandler != null) {
                controllerHandler.stop();
            }

            // Ungrab input to prevent further input device notifications
            setInputGrabState(false);
        }

        super.onPause();
    }

    @Override
    protected void onStop() {
        super.onStop();
        FarLoomEventLog.record("stream", "activity_stopped", "connected=" + connected +
                " surface=" + surfaceCreated + " finishing=" + isFinishing());

        if (sessionMenu != null) sessionMenu.dismiss();
        SpinnerDialog.closeDialogs(this);
        Dialog.closeDialogs();

        if (virtualController != null) {
            virtualController.hide();
        }

        if (conn != null) {
            int videoFormat = decoderRenderer.getActiveVideoFormat();

            displayedFailureDialog = true;
            stopConnection();

            if (prefConfig.enableLatencyToast) {
                int averageEndToEndLat = decoderRenderer.getAverageEndToEndLatency();
                int averageDecoderLat = decoderRenderer.getAverageDecoderLatency();
                String message = null;
                if (averageEndToEndLat > 0) {
                    message = getResources().getString(R.string.conn_client_latency)+" "+averageEndToEndLat+" ms";
                    if (averageDecoderLat > 0) {
                        message += " ("+getResources().getString(R.string.conn_client_latency_hw)+" "+averageDecoderLat+" ms)";
                    }
                }
                else if (averageDecoderLat > 0) {
                    message = getResources().getString(R.string.conn_hardware_latency)+" "+averageDecoderLat+" ms";
                }

                // Add the video codec to the post-stream toast
                if (message != null) {
                    message += " [";

                    if ((videoFormat & MoonBridge.VIDEO_FORMAT_MASK_H264) != 0) {
                        message += "H.264";
                    }
                    else if ((videoFormat & MoonBridge.VIDEO_FORMAT_MASK_H265) != 0) {
                        message += "HEVC";
                    }
                    else if ((videoFormat & MoonBridge.VIDEO_FORMAT_MASK_AV1) != 0) {
                        message += "AV1";
                    }
                    else {
                        message += "UNKNOWN";
                    }

                    if ((videoFormat & MoonBridge.VIDEO_FORMAT_MASK_10BIT) != 0) {
                        message += " HDR";
                    }

                    message += "]";
                }

                if (message != null) {
                    Toast.makeText(this, message, Toast.LENGTH_LONG).show();
                }
            }

            // Clear the tombstone count if we terminated normally
            if (!reportedCrash && tombstonePrefs.getInt("CrashCount", 0) != 0) {
                tombstonePrefs.edit()
                        .putInt("CrashCount", 0)
                        .putInt("LastNotifiedCrashCount", 0)
                        .apply();
            }
        }

        if (pendingRestart == null) finish();
    }

    private void setInputGrabState(boolean grab) {
        // Grab/ungrab the mouse cursor
        if (grab && !sessionViewOnly) {
            inputCaptureProvider.enableCapture();

            // Enabling capture may hide the cursor again, so
            // we will need to show it again.
            if (cursorVisible) {
                inputCaptureProvider.showCursor();
            }
        }
        else {
            inputCaptureProvider.disableCapture();
        }

        // Grab/ungrab system keyboard shortcuts
        setMetaKeyCaptureState(grab && !sessionViewOnly);

        grabbedInput = grab;
    }

    private final Runnable toggleGrab = new Runnable() {
        @Override
        public void run() {
            setInputGrabState(!grabbedInput);
        }
    };

    private static byte modifierForKey(int androidKeyCode) {
        if (androidKeyCode == KeyEvent.KEYCODE_CTRL_LEFT ||
            androidKeyCode == KeyEvent.KEYCODE_CTRL_RIGHT) {
            return KeyboardPacket.MODIFIER_CTRL;
        }
        else if (androidKeyCode == KeyEvent.KEYCODE_SHIFT_LEFT ||
                 androidKeyCode == KeyEvent.KEYCODE_SHIFT_RIGHT) {
            return KeyboardPacket.MODIFIER_SHIFT;
        }
        else if (androidKeyCode == KeyEvent.KEYCODE_ALT_LEFT ||
                 androidKeyCode == KeyEvent.KEYCODE_ALT_RIGHT) {
            return KeyboardPacket.MODIFIER_ALT;
        }
        else if (androidKeyCode == KeyEvent.KEYCODE_META_LEFT ||
                androidKeyCode == KeyEvent.KEYCODE_META_RIGHT) {
            return KeyboardPacket.MODIFIER_META;
        }
        return 0;
    }

    private boolean handleSpecialKeys(int androidKeyCode, boolean down) {
        byte modifierMask = modifierForKey(androidKeyCode);
        int nonModifierKeyCode = modifierMask == 0 ? androidKeyCode : KeyEvent.KEYCODE_UNKNOWN;

        if (down) {
            this.modifierFlags |= modifierMask;
        }
        else {
            this.modifierFlags &= ~modifierMask;
        }

        // Handle the special combos on the key up
        if (waitingForAllModifiersUp || specialKeyCode != KeyEvent.KEYCODE_UNKNOWN) {
            if (specialKeyCode == androidKeyCode) {
                // If this is a key up for the special key itself, eat that because the host never saw the original key down
                return true;
            }
            else if (modifierFlags != 0) {
                // While we're waiting for modifiers to come up, eat all key downs and allow all key ups to pass
                return down;
            }
            else {
                // When all modifiers are up, perform the special action
                switch (specialKeyCode) {
                    // Toggle input grab
                    case KeyEvent.KEYCODE_Z:
                        Handler h = getWindow().getDecorView().getHandler();
                        if (h != null) {
                            h.postDelayed(toggleGrab, 250);
                        }
                        break;

                    // Quit
                    case KeyEvent.KEYCODE_Q:
                        runOnUiThread(() -> showSessionTools(true));
                        break;

                    // Toggle cursor visibility
                    case KeyEvent.KEYCODE_C:
                        if (!grabbedInput) {
                            inputCaptureProvider.enableCapture();
                            grabbedInput = true;
                        }
                        cursorVisible = !cursorVisible;
                        if (cursorVisible) {
                            inputCaptureProvider.showCursor();
                        } else {
                            inputCaptureProvider.hideCursor();
                        }
                        break;

                    default:
                        break;
                }

                // Reset special key state
                specialKeyCode = KeyEvent.KEYCODE_UNKNOWN;
                waitingForAllModifiersUp = false;
            }
        }
        // Check if Ctrl+Alt+Shift is down when a non-modifier key is pressed
        else if ((modifierFlags & (KeyboardPacket.MODIFIER_CTRL | KeyboardPacket.MODIFIER_ALT | KeyboardPacket.MODIFIER_SHIFT)) ==
                (KeyboardPacket.MODIFIER_CTRL | KeyboardPacket.MODIFIER_ALT | KeyboardPacket.MODIFIER_SHIFT) &&
                (down && nonModifierKeyCode != KeyEvent.KEYCODE_UNKNOWN)) {
            switch (androidKeyCode) {
                case KeyEvent.KEYCODE_Z:
                case KeyEvent.KEYCODE_Q:
                case KeyEvent.KEYCODE_C:
                    // Remember that a special key combo was activated, so we can consume all key
                    // events until the modifiers come up
                    specialKeyCode = androidKeyCode;
                    waitingForAllModifiersUp = true;
                    return true;

                default:
                    // This isn't a special combo that we consume on the client side
                    return false;
            }
        }

        // Not a special combo
        return false;
    }

    // We cannot simply use modifierFlags for all key event processing, because
    // some IMEs will not generate real key events for pressing Shift. Instead
    // they will simply send key events with isShiftPressed() returning true,
    // and we will need to send the modifier flag ourselves.
    private byte getModifierState(KeyEvent event) {
        // Start with the global modifier state to ensure we cover the case
        // detailed in https://github.com/moonlight-stream/moonlight-android/issues/840
        byte modifier = getModifierState();
        if (event.isShiftPressed()) {
            modifier |= KeyboardPacket.MODIFIER_SHIFT;
        }
        if (event.isCtrlPressed()) {
            modifier |= KeyboardPacket.MODIFIER_CTRL;
        }
        if (event.isAltPressed()) {
            modifier |= KeyboardPacket.MODIFIER_ALT;
        }
        if (event.isMetaPressed()) {
            modifier |= KeyboardPacket.MODIFIER_META;
        }
        return applyKeySpecificModifiers(event.getKeyCode(), modifier);
    }

    private byte getModifierState(int keyCode) {
        return applyKeySpecificModifiers(keyCode, getModifierState());
    }

    private byte applyKeySpecificModifiers(int keyCode, byte modifier) {
        if (keyCode == KeyEvent.KEYCODE_PLUS) {
            // The host protocol has a single US =/+ virtual key, so Android's semantic plus key needs Shift.
            modifier |= KeyboardPacket.MODIFIER_SHIFT;
        }
        return modifier;
    }

    private byte getModifierState() {
        return (byte) modifierFlags;
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        return handleKeyDown(event) || super.onKeyDown(keyCode, event);
    }

    @Override
    public boolean handleKeyDown(KeyEvent event) {
        if (imeVisible && StreamView.isNavigationBack(event)) return false;
        if (event.getKeyCode() == KeyEvent.KEYCODE_MENU && connected) {
            if (event.getRepeatCount() == 0) showSessionTools(false);
            return true;
        }
        if (!connected || sessionViewOnly || isHidingOverlays || conn == null || keyboardTranslator == null) return false;
        // Pass-through virtual navigation keys
        if ((event.getFlags() & KeyEvent.FLAG_VIRTUAL_HARD_KEY) != 0) {
            return false;
        }

        // Handle a synthetic back button event that some Android OS versions
        // create as a result of a right-click. This event WILL repeat if
        // the right mouse button is held down, so we ignore those.
        int eventSource = event.getSource();
        if ((eventSource == InputDevice.SOURCE_MOUSE ||
                eventSource == InputDevice.SOURCE_MOUSE_RELATIVE) &&
                event.getKeyCode() == KeyEvent.KEYCODE_BACK) {

            // Send the right mouse button event if mouse back and forward
            // are disabled. If they are enabled, handleMotionEvent() will take
            // care of this.
            if (!prefConfig.mouseNavButtons) {
                sendMouseButton(MouseButtonPacket.BUTTON_RIGHT, true);
            }

            // Always return true, otherwise the back press will be propagated
            // up to the parent and finish the activity.
            return true;
        }

        boolean handled = false;

        if (ControllerHandler.isGameControllerDevice(event.getDevice())) {
            // Always try the controller handler first, unless it's an alphanumeric keyboard device.
            // Otherwise, controller handler will eat keyboard d-pad events.
            handled = controllerHandler.handleButtonDown(event);
        }

        // Try the keyboard handler if it wasn't handled as a game controller
        if (!handled) {
            if (remoteKeys.consumeTappedPhysicalKey(StreamView.physicalKeyId(event), true)) return true;
            // Let this method take duplicate key down events
            if (handleSpecialKeys(event.getKeyCode(), true)) {
                return true;
            }

            // Pass through keyboard input if we're not grabbing
            if (!grabbedInput) {
                return false;
            }

            // We'll send it as a raw key event if we have a key mapping, otherwise we'll send it
            // as UTF-8 text (if it's a printable character).
            short translated = keyboardTranslator.translate(event.getKeyCode(), event.getDeviceId());
            if (translated == 0) {
                if (streamView.getPendingKeyModifiers() != 0) return false;
                // Make sure it has a valid Unicode representation and it's not a dead character
                // (which we don't support). If those are true, we can send it as UTF-8 text.
                //
                // NB: We need to be sure this happens before the getRepeatCount() check because
                // UTF-8 events don't auto-repeat on the host side.
                int unicodeChar = event.getUnicodeChar();
                if ((unicodeChar & KeyCharacterMap.COMBINING_ACCENT) == 0 && (unicodeChar & KeyCharacterMap.COMBINING_ACCENT_MASK) != 0) {
                    conn.sendUtf8Text(""+(char)unicodeChar);
                    return true;
                }

                return false;
            }

            // Eat repeat down events
            if (event.getRepeatCount() > 0) {
                return true;
            }

            byte flags = keyboardTranslator.hasNormalizedMapping(event.getKeyCode(), event.getDeviceId()) ? 0 : MoonBridge.SS_KBE_FLAG_NON_NORMALIZED;
            if (streamView.getPendingKeyModifiers() != 0 && !KeyEvent.isModifierKey(event.getKeyCode())) {
                tapSessionKey(event.getKeyCode(), translated, getModifierState(event), flags, event);
            } else {
                sendTrackedKey(translated, KeyboardPacket.KEY_DOWN, getModifierState(event), flags);
            }
        }

        return true;
    }

    @Override
    public boolean onKeyUp(int keyCode, KeyEvent event) {
        return handleKeyUp(event) || super.onKeyUp(keyCode, event);
    }

    @Override
    public boolean handleKeyUp(KeyEvent event) {
        if (imeVisible && StreamView.isNavigationBack(event)) return false;
        if (event.getKeyCode() == KeyEvent.KEYCODE_MENU && connected) return true;
        if (!connected || sessionViewOnly || isHidingOverlays || conn == null || keyboardTranslator == null) return false;
        // Pass-through virtual navigation keys
        if ((event.getFlags() & KeyEvent.FLAG_VIRTUAL_HARD_KEY) != 0) {
            return false;
        }

        // Handle a synthetic back button event that some Android OS versions
        // create as a result of a right-click.
        int eventSource = event.getSource();
        if ((eventSource == InputDevice.SOURCE_MOUSE ||
                eventSource == InputDevice.SOURCE_MOUSE_RELATIVE) &&
                event.getKeyCode() == KeyEvent.KEYCODE_BACK) {

            // Send the right mouse button event if mouse back and forward
            // are disabled. If they are enabled, handleMotionEvent() will take
            // care of this.
            if (!prefConfig.mouseNavButtons) {
                sendMouseButton(MouseButtonPacket.BUTTON_RIGHT, false);
            }

            // Always return true, otherwise the back press will be propagated
            // up to the parent and finish the activity.
            return true;
        }

        boolean handled = false;
        if (ControllerHandler.isGameControllerDevice(event.getDevice())) {
            // Always try the controller handler first, unless it's an alphanumeric keyboard device.
            // Otherwise, controller handler will eat keyboard d-pad events.
            handled = controllerHandler.handleButtonUp(event);
        }

        // Try the keyboard handler if it wasn't handled as a game controller
        if (!handled) {
            if (remoteKeys.consumeTappedPhysicalKey(StreamView.physicalKeyId(event), false)) return true;
            if (handleSpecialKeys(event.getKeyCode(), false)) {
                return true;
            }

            // Pass through keyboard input if we're not grabbing
            if (!grabbedInput) {
                return false;
            }

            short translated = keyboardTranslator.translate(event.getKeyCode(), event.getDeviceId());
            if (translated == 0) {
                // If we sent this event as UTF-8 on key down, also report that it was handled
                // when we get the key up event for it.
                int unicodeChar = event.getUnicodeChar();
                return (unicodeChar & KeyCharacterMap.COMBINING_ACCENT) == 0 && (unicodeChar & KeyCharacterMap.COMBINING_ACCENT_MASK) != 0;
            }

            sendTrackedKey(translated, KeyboardPacket.KEY_UP, getModifierState(event),
                    keyboardTranslator.hasNormalizedMapping(event.getKeyCode(), event.getDeviceId()) ? 0 : MoonBridge.SS_KBE_FLAG_NON_NORMALIZED);
        }

        return true;
    }

    @Override
    public boolean onKeyMultiple(int keyCode, int repeatCount, KeyEvent event) {
        return handleKeyMultiple(event) || super.onKeyMultiple(keyCode, repeatCount, event);
    }

    private boolean handleKeyMultiple(KeyEvent event) {
        // We can receive keys from a software keyboard that don't correspond to any existing
        // KEYCODE value. Android will give those to us as an ACTION_MULTIPLE KeyEvent.
        //
        // Despite the fact that the Android docs say this is unused since API level 29, these
        // events are still sent as of Android 13 for the above case.
        //
        // For other cases of ACTION_MULTIPLE, we will not report those as handled so hopefully
        // they will be passed to us again as regular singular key events.
        if (event.getKeyCode() != KeyEvent.KEYCODE_UNKNOWN || event.getCharacters() == null) {
            return false;
        }

        if (!textInputAvailable()) return false;
        handleTextInput(event.getCharacters());
        return true;
    }

    @Override public boolean textInputAvailable() {
        return connected && !sessionViewOnly && conn != null && foreground && hasWindowFocus() &&
                sessionMenu == null && !isHidingOverlays && !isFinishing();
    }

    private boolean textModifiersArmed() {
        return streamView.getPendingKeyModifiers() != 0 || remoteKeys.imeModifierFlags() != 0 || modifierFlags != 0;
    }

    @Override public void handleTextInput(String text) {
        if (!textInputAvailable() || text == null || text.isEmpty()) return;
        FarLoomEventLog.record("stream", "ime_commit", "received");
        if (textModifiersArmed()) {
            if (text.length() == 1 && text.charAt(0) < 128) {
                KeyEvent[] mapped = KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD).getEvents(new char[]{text.charAt(0)});
                KeyEvent target = null;
                if (mapped != null) for (KeyEvent event : mapped) {
                    if (event.getAction() == KeyEvent.ACTION_DOWN && !KeyEvent.isModifierKey(event.getKeyCode())) {
                        if (target != null) { target = null; break; }
                        target = event;
                    }
                }
                if (target != null) {
                    FarLoomEventLog.record("stream", "ime_commit", "modifier_shortcut");
                    sendSessionKey(target.getKeyCode(), getModifierState(target));
                    return;
                }
            }
            streamView.takePendingKeyModifiers();
            FarLoomEventLog.record("stream", "ime_commit", "modifier_conflict");
            Toast.makeText(this, R.string.fls_modifier_text, Toast.LENGTH_SHORT).show();
            updateKeyboardControls();
            return;
        }
        // Newlines and tabs are desktop keys; all remaining committed text keeps its Unicode.
        int start = 0;
        for (int i = 0; i < text.length(); i++) {
            char ch = text.charAt(i);
            if (ch != '\n' && ch != '\r' && ch != '\t') continue;
            if (i > start) conn.sendUtf8Text(text.substring(start, i));
            sendSessionKey(ch == '\t' ? KeyEvent.KEYCODE_TAB : KeyEvent.KEYCODE_ENTER);
            if (ch == '\r' && i + 1 < text.length() && text.charAt(i + 1) == '\n') i++;
            start = i + 1;
        }
        if (start < text.length()) conn.sendUtf8Text(text.substring(start));
        FarLoomEventLog.record("stream", "ime_commit", "submitted");
    }

    @Override public boolean handleImeKeyEvent(KeyEvent event) {
        if (!textInputAvailable()) return false;
        if (event.getAction() == KeyEvent.ACTION_MULTIPLE && event.getCharacters() != null) {
            handleTextInput(event.getCharacters()); return true;
        }
        byte mask = modifierForKey(event.getKeyCode());
        if (mask != 0) {
            if (event.getAction() != KeyEvent.ACTION_DOWN && event.getAction() != KeyEvent.ACTION_UP) return false;
            remoteKeys.imeModifier(keyboardTranslator.translate(event.getKeyCode(), -1), event.getAction() == KeyEvent.ACTION_DOWN, mask, (byte) modifierFlags);
            return true;
        }
        if (event.getAction() == KeyEvent.ACTION_UP) return true;
        if (event.getAction() != KeyEvent.ACTION_DOWN) return false;
        if (event.getKeyCode() == KeyEvent.KEYCODE_BACK) { hideSessionKeyboard(); return true; }
        sendSessionKey(event.getKeyCode(), getModifierState(event));
        return true;
    }

    private void sendTrackedKey(short key, byte direction, byte modifiers, int flags) {
        if (remoteKeys != null && connected) remoteKeys.event(key, direction == KeyboardPacket.KEY_DOWN, modifiers, (byte) flags);
    }

    @Override public void releaseImeModifiers() {
        if (remoteKeys != null) remoteKeys.releaseImeModifiers((byte) modifierFlags);
    }

    private void sendSessionKey(int keyCode) {
        sendSessionKey(keyCode, 0);
    }

    private void sendSessionKey(int keyCode, int characterModifiers) {
        if (!textInputAvailable() || keyboardTranslator == null || remoteKeys == null) return;
        short key = keyboardTranslator.translate(keyCode, -1);
        if (key == 0) return;
        tapSessionKey(keyCode, key, characterModifiers, (byte) 0, null);
    }

    private void tapSessionKey(int keyCode, short key, int characterModifiers, byte flags, KeyEvent physical) {
        int modifiers = streamView.takePendingKeyModifiers() | characterModifiers;
        int[] masks = {KeyboardPacket.MODIFIER_CTRL, KeyboardPacket.MODIFIER_ALT, KeyboardPacket.MODIFIER_SHIFT, KeyboardPacket.MODIFIER_META};
        int[] codes = {KeyEvent.KEYCODE_CTRL_LEFT, KeyEvent.KEYCODE_ALT_LEFT, KeyEvent.KEYCODE_SHIFT_LEFT, KeyEvent.KEYCODE_META_LEFT};
        int heldModifiers = modifierFlags | remoteKeys.imeModifierFlags();
        byte combined = (byte) (heldModifiers | modifiers);
        short[] keys = new short[masks.length];
        for (int i = 0; i < masks.length; i++) if ((modifiers & ~heldModifiers & masks[i]) != 0) keys[i] = keyboardTranslator.translate(codes[i], -1);
        byte effective = applyKeySpecificModifiers(keyCode, combined);
        boolean sent = physical == null ? remoteKeys.tap(key, keys, effective, flags)
                : remoteKeys.tapForPhysicalKey(StreamView.physicalKeyId(physical), key, keys, effective, flags);
        if (!sent)
            Toast.makeText(this, R.string.fls_release_keys, Toast.LENGTH_SHORT).show();
        updateKeyboardControls();
    }

    private synchronized void sendMouseButton(byte button, boolean down) {
        if (!connected || conn == null) return;
        int mask = 1 << button;
        if (down) {
            if ((sentMouseButtons & mask) != 0) return;
            sentMouseButtons |= mask;
            conn.sendMouseButtonDown(button);
        } else if ((sentMouseButtons & mask) != 0) {
            sentMouseButtons &= ~mask;
            conn.sendMouseButtonUp(button);
        }
    }

    private synchronized void releaseRemoteInputs() {
        if (mouseControls != null) mouseControls.cancel();
        pointerRemainderX = pointerRemainderY = 0;
        cancelFingerInput();
        if (remoteKeys != null) remoteKeys.releaseAll();
        if (conn != null) for (byte button = MouseButtonPacket.BUTTON_LEFT; button <= MouseButtonPacket.BUTTON_X2; button++)
            if ((sentMouseButtons & (1 << button)) != 0) conn.sendMouseButtonUp(button);
        if (streamView != null) streamView.takePendingKeyModifiers();
        sentMouseButtons = lastButtonState = modifierFlags = 0;
        waitingForAllModifiersUp = false;
        specialKeyCode = KeyEvent.KEYCODE_UNKNOWN;
        updateKeyboardControls();
    }

    @Override
    public void toggleKeyboard() {
        if (!textInputAvailable() || streamView == null) return;
        if (inputAreaOpen || imeVisible) hideSessionKeyboard();
        else { showKeyboardAfterSheet = true; showKeyboardWhenFocused(); }
    }

    private byte getLiTouchTypeFromEvent(MotionEvent event) {
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                return MoonBridge.LI_TOUCH_EVENT_DOWN;

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                if ((event.getFlags() & MotionEvent.FLAG_CANCELED) != 0) {
                    return MoonBridge.LI_TOUCH_EVENT_CANCEL;
                }
                else {
                    return MoonBridge.LI_TOUCH_EVENT_UP;
                }

            case MotionEvent.ACTION_MOVE:
                return MoonBridge.LI_TOUCH_EVENT_MOVE;

            case MotionEvent.ACTION_CANCEL:
                // ACTION_CANCEL applies to *all* pointers in the gesture, so it maps to CANCEL_ALL
                // rather than CANCEL. For a single pointer cancellation, that's indicated via
                // FLAG_CANCELED on a ACTION_POINTER_UP.
                // https://developer.android.com/develop/ui/views/touch-and-input/gestures/multi
                return MoonBridge.LI_TOUCH_EVENT_CANCEL_ALL;

            case MotionEvent.ACTION_HOVER_ENTER:
            case MotionEvent.ACTION_HOVER_MOVE:
                return MoonBridge.LI_TOUCH_EVENT_HOVER;

            case MotionEvent.ACTION_HOVER_EXIT:
                return MoonBridge.LI_TOUCH_EVENT_HOVER_LEAVE;

            case MotionEvent.ACTION_BUTTON_PRESS:
            case MotionEvent.ACTION_BUTTON_RELEASE:
                return MoonBridge.LI_TOUCH_EVENT_BUTTON_ONLY;

            default:
               return -1;
        }
    }

    private float[] getStreamViewRelativeNormalizedXY(View view, MotionEvent event, int pointerIndex) {
        float normalizedX = videoX(view, event.getX(pointerIndex));
        float normalizedY = videoY(view, event.getY(pointerIndex));

        normalizedX = Math.max(normalizedX, 0.0f);
        normalizedY = Math.max(normalizedY, 0.0f);

        normalizedX = Math.min(normalizedX, streamView.getWidth());
        normalizedY = Math.min(normalizedY, streamView.getHeight());

        normalizedX /= streamView.getWidth();
        normalizedY /= streamView.getHeight();

        return new float[] { normalizedX, normalizedY };
    }

    private static float normalizeValueInRange(float value, InputDevice.MotionRange range) {
        return (value - range.getMin()) / range.getRange();
    }

    private static float getPressureOrDistance(MotionEvent event, int pointerIndex) {
        InputDevice dev = event.getDevice();
        switch (event.getActionMasked()) {
            case MotionEvent.ACTION_HOVER_ENTER:
            case MotionEvent.ACTION_HOVER_MOVE:
            case MotionEvent.ACTION_HOVER_EXIT:
                // Hover events report distance
                if (dev != null) {
                    InputDevice.MotionRange distanceRange = dev.getMotionRange(MotionEvent.AXIS_DISTANCE, event.getSource());
                    if (distanceRange != null) {
                        return normalizeValueInRange(event.getAxisValue(MotionEvent.AXIS_DISTANCE, pointerIndex), distanceRange);
                    }
                }
                return 0.0f;

            default:
                // Other events report pressure
                return event.getPressure(pointerIndex);
        }
    }

    private static short getRotationDegrees(MotionEvent event, int pointerIndex) {
        InputDevice dev = event.getDevice();
        if (dev != null) {
            if (dev.getMotionRange(MotionEvent.AXIS_ORIENTATION, event.getSource()) != null) {
                short rotationDegrees = (short) Math.toDegrees(event.getOrientation(pointerIndex));
                if (rotationDegrees < 0) {
                    rotationDegrees += 360;
                }
                return rotationDegrees;
            }
        }
        return MoonBridge.LI_ROT_UNKNOWN;
    }

    private static float[] polarToCartesian(float r, float theta) {
        return new float[] { (float)(r * Math.cos(theta)), (float)(r * Math.sin(theta)) };
    }

    private static float cartesianToR(float[] point) {
        return (float)Math.sqrt(Math.pow(point[0], 2) + Math.pow(point[1], 2));
    }

    private float[] getStreamViewNormalizedContactArea(MotionEvent event, int pointerIndex) {
        float orientation;

        // If the orientation is unknown, we'll just assume it's at a 45 degree angle and scale it by
        // X and Y scaling factors evenly.
        if (event.getDevice() == null || event.getDevice().getMotionRange(MotionEvent.AXIS_ORIENTATION, event.getSource()) == null) {
            orientation = (float)(Math.PI / 4);
        }
        else {
            orientation = event.getOrientation(pointerIndex);
        }

        float contactAreaMajor, contactAreaMinor;
        switch (event.getActionMasked()) {
            // Hover events report the tool size
            case MotionEvent.ACTION_HOVER_ENTER:
            case MotionEvent.ACTION_HOVER_MOVE:
            case MotionEvent.ACTION_HOVER_EXIT:
                contactAreaMajor = event.getToolMajor(pointerIndex);
                contactAreaMinor = event.getToolMinor(pointerIndex);
                break;

            // Other events report contact area
            default:
                contactAreaMajor = event.getTouchMajor(pointerIndex);
                contactAreaMinor = event.getTouchMinor(pointerIndex);
                break;
        }

        // The contact area major axis is parallel to the orientation, so we simply convert
        // polar to cartesian coordinates using the orientation as theta.
        float[] contactAreaMajorCartesian = polarToCartesian(contactAreaMajor, orientation);

        // The contact area minor axis is perpendicular to the contact area major axis (and thus
        // the orientation), so rotate the orientation angle by 90 degrees.
        float[] contactAreaMinorCartesian = polarToCartesian(contactAreaMinor, (float)(orientation + (Math.PI / 2)));

        // Normalize the contact area to the stream view size
        contactAreaMajorCartesian[0] = Math.min(Math.abs(contactAreaMajorCartesian[0]), streamView.getWidth()) / streamView.getWidth();
        contactAreaMinorCartesian[0] = Math.min(Math.abs(contactAreaMinorCartesian[0]), streamView.getWidth()) / streamView.getWidth();
        contactAreaMajorCartesian[1] = Math.min(Math.abs(contactAreaMajorCartesian[1]), streamView.getHeight()) / streamView.getHeight();
        contactAreaMinorCartesian[1] = Math.min(Math.abs(contactAreaMinorCartesian[1]), streamView.getHeight()) / streamView.getHeight();

        // Convert the normalized values back into polar coordinates
        return new float[] { cartesianToR(contactAreaMajorCartesian), cartesianToR(contactAreaMinorCartesian) };
    }

    private boolean sendPenEventForPointer(View view, MotionEvent event, byte eventType, byte toolType, int pointerIndex) {
        byte penButtons = 0;
        if ((event.getButtonState() & MotionEvent.BUTTON_STYLUS_PRIMARY) != 0) {
            penButtons |= MoonBridge.LI_PEN_BUTTON_PRIMARY;
        }
        if ((event.getButtonState() & MotionEvent.BUTTON_STYLUS_SECONDARY) != 0) {
            penButtons |= MoonBridge.LI_PEN_BUTTON_SECONDARY;
        }

        byte tiltDegrees = MoonBridge.LI_TILT_UNKNOWN;
        InputDevice dev = event.getDevice();
        if (dev != null) {
            if (dev.getMotionRange(MotionEvent.AXIS_TILT, event.getSource()) != null) {
                tiltDegrees = (byte)Math.toDegrees(event.getAxisValue(MotionEvent.AXIS_TILT, pointerIndex));
            }
        }

        float[] normalizedCoords = getStreamViewRelativeNormalizedXY(view, event, pointerIndex);
        float[] normalizedContactArea = getStreamViewNormalizedContactArea(event, pointerIndex);
        return conn.sendPenEvent(eventType, toolType, penButtons,
                normalizedCoords[0], normalizedCoords[1],
                getPressureOrDistance(event, pointerIndex),
                normalizedContactArea[0], normalizedContactArea[1],
                getRotationDegrees(event, pointerIndex), tiltDegrees) != MoonBridge.LI_ERR_UNSUPPORTED;
    }

    private static byte convertToolTypeToStylusToolType(MotionEvent event, int pointerIndex) {
        switch (event.getToolType(pointerIndex)) {
            case MotionEvent.TOOL_TYPE_ERASER:
                return MoonBridge.LI_TOOL_TYPE_ERASER;
            case MotionEvent.TOOL_TYPE_STYLUS:
                return MoonBridge.LI_TOOL_TYPE_PEN;
            default:
                return MoonBridge.LI_TOOL_TYPE_UNKNOWN;
        }
    }

    private boolean trySendPenEvent(View view, MotionEvent event) {
        byte eventType = getLiTouchTypeFromEvent(event);
        if (eventType < 0) {
            return false;
        }

        if (event.getActionMasked() == MotionEvent.ACTION_MOVE) {
            // Move events may impact all active pointers
            boolean handledStylusEvent = false;
            for (int i = 0; i < event.getPointerCount(); i++) {
                byte toolType = convertToolTypeToStylusToolType(event, i);
                if (toolType == MoonBridge.LI_TOOL_TYPE_UNKNOWN) {
                    // Not a stylus pointer, so skip it
                    continue;
                }
                else {
                    // This pointer is a stylus, so we'll report that we handled this event
                    handledStylusEvent = true;
                }

                if (!sendPenEventForPointer(view, event, eventType, toolType, i)) {
                    // Pen events aren't supported by the host
                    return false;
                }
            }
            return handledStylusEvent;
        }
        else if (event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
            // Cancel impacts all active pointers
            return conn.sendPenEvent(MoonBridge.LI_TOUCH_EVENT_CANCEL_ALL, MoonBridge.LI_TOOL_TYPE_UNKNOWN, (byte)0,
                    0, 0, 0, 0, 0,
                    MoonBridge.LI_ROT_UNKNOWN, MoonBridge.LI_TILT_UNKNOWN) != MoonBridge.LI_ERR_UNSUPPORTED;
        }
        else {
            // Up, Down, and Hover events are specific to the action index
            byte toolType = convertToolTypeToStylusToolType(event, event.getActionIndex());
            if (toolType == MoonBridge.LI_TOOL_TYPE_UNKNOWN) {
                // Not a stylus event
                return false;
            }
            return sendPenEventForPointer(view, event, eventType, toolType, event.getActionIndex());
        }
    }

    // Returns true if the event was consumed
    // NB: View is only present if called from a view callback
    private boolean handleMotionEvent(View view, MotionEvent event) {
        // Pass through mouse/touch/joystick input if we're not grabbing
        if (!grabbedInput || !foreground || sessionViewOnly || isHidingOverlays) {
            return false;
        }

        int eventSource = event.getSource();
        int deviceSources = event.getDevice() != null ? event.getDevice().getSources() : 0;
        if ((eventSource & InputDevice.SOURCE_CLASS_JOYSTICK) != 0) {
            if (controllerHandler.handleMotionEvent(event)) {
                return true;
            }
        }
        else if ((deviceSources & InputDevice.SOURCE_CLASS_JOYSTICK) != 0 && controllerHandler.tryHandleTouchpadEvent(event)) {
            return true;
        }
        else if ((eventSource & InputDevice.SOURCE_CLASS_POINTER) != 0 ||
                 (eventSource & InputDevice.SOURCE_CLASS_POSITION) != 0 ||
                 eventSource == InputDevice.SOURCE_MOUSE_RELATIVE)
        {
            // This case is for mice and non-finger touch devices
            if (eventSource == InputDevice.SOURCE_MOUSE ||
                    (eventSource & InputDevice.SOURCE_CLASS_POSITION) != 0 || // SOURCE_TOUCHPAD
                    eventSource == InputDevice.SOURCE_MOUSE_RELATIVE ||
                    (event.getPointerCount() >= 1 &&
                            (event.getToolType(0) == MotionEvent.TOOL_TYPE_MOUSE ||
                                    event.getToolType(0) == MotionEvent.TOOL_TYPE_STYLUS ||
                                    event.getToolType(0) == MotionEvent.TOOL_TYPE_ERASER)) ||
                    eventSource == 12290) // 12290 = Samsung DeX mode desktop mouse
            {
                int buttonState = event.getButtonState();
                int changedButtons = buttonState ^ lastButtonState;

                // The DeX touchpad on the Fold 4 sends proper right click events using BUTTON_SECONDARY,
                // but doesn't send BUTTON_PRIMARY for a regular click. Instead it sends ACTION_DOWN/UP,
                // so we need to fix that up to look like a sane input event to process it correctly.
                if (eventSource == 12290) {
                    if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
                        buttonState |= MotionEvent.BUTTON_PRIMARY;
                    }
                    else if (event.getAction() == MotionEvent.ACTION_UP) {
                        buttonState &= ~MotionEvent.BUTTON_PRIMARY;
                    }
                    else {
                        // We may be faking the primary button down from a previous event,
                        // so be sure to add that bit back into the button state.
                        buttonState |= (lastButtonState & MotionEvent.BUTTON_PRIMARY);
                    }

                    changedButtons = buttonState ^ lastButtonState;
                }

                // Ignore mouse input if we're not capturing from our input source
                if (!inputCaptureProvider.isCapturingActive()) {
                    // We return true here because otherwise the events may end up causing
                    // Android to synthesize d-pad events.
                    return true;
                }

                // Always update the position before sending any button events. If we're
                // dealing with a stylus without hover support, our position might be
                // significantly different than before.
                if (inputCaptureProvider.eventHasRelativeMouseAxes(event)) {
                    // Send the deltas straight from the motion event
                    short deltaX = (short)inputCaptureProvider.getRelativeAxisX(event);
                    short deltaY = (short)inputCaptureProvider.getRelativeAxisY(event);

                    if (deltaX != 0 || deltaY != 0) {
                        if (prefConfig.absoluteMouseMode) {
                            // NB: view may be null, but we can unconditionally use streamView because we don't need to adjust
                            // relative axis deltas for the position of the streamView within the parent's coordinate system.
                            conn.sendMouseMoveAsMousePosition(deltaX, deltaY, (short)streamView.getWidth(), (short)streamView.getHeight());
                        }
                        else {
                            conn.sendMouseMove(deltaX, deltaY);
                        }
                    }
                }
                else if ((eventSource & InputDevice.SOURCE_CLASS_POSITION) != 0) {
                    // If this input device is not associated with the view itself (like a trackpad),
                    // we'll convert the device-specific coordinates to use to send the cursor position.
                    // This really isn't ideal but it's probably better than nothing.
                    //
                    // Trackpad on newer versions of Android (Oreo and later) should be caught by the
                    // relative axes case above. If we get here, we're on an older version that doesn't
                    // support pointer capture.
                    InputDevice device = event.getDevice();
                    if (device != null) {
                        InputDevice.MotionRange xRange = device.getMotionRange(MotionEvent.AXIS_X, eventSource);
                        InputDevice.MotionRange yRange = device.getMotionRange(MotionEvent.AXIS_Y, eventSource);

                        // All touchpads coordinate planes should start at (0, 0)
                        if (xRange != null && yRange != null && xRange.getMin() == 0 && yRange.getMin() == 0) {
                            int xMax = (int)xRange.getMax();
                            int yMax = (int)yRange.getMax();

                            // Touchpads must be smaller than (65535, 65535)
                            if (xMax <= Short.MAX_VALUE && yMax <= Short.MAX_VALUE) {
                                conn.sendMousePosition((short)event.getX(), (short)event.getY(),
                                                       (short)xMax, (short)yMax);
                            }
                        }
                    }
                }
                else if (view != null && trySendPenEvent(view, event)) {
                    // If our host supports pen events, send it directly
                    return true;
                }
                else if (view != null) {
                    // Otherwise send absolute position based on the view for SOURCE_CLASS_POINTER
                    updateMousePosition(view, event);
                }

                if (event.getActionMasked() == MotionEvent.ACTION_SCROLL) {
                    // Send the vertical scroll packet
                    conn.sendMouseHighResScroll((short)(event.getAxisValue(MotionEvent.AXIS_VSCROLL) * 120));
                    conn.sendMouseHighResHScroll((short)(event.getAxisValue(MotionEvent.AXIS_HSCROLL) * 120));
                }

                if ((changedButtons & MotionEvent.BUTTON_PRIMARY) != 0) {
                    if ((buttonState & MotionEvent.BUTTON_PRIMARY) != 0) {
                        sendMouseButton(MouseButtonPacket.BUTTON_LEFT, true);
                    }
                    else {
                        sendMouseButton(MouseButtonPacket.BUTTON_LEFT, false);
                    }
                }

                // Mouse secondary or stylus primary is right click (stylus down is left click)
                if ((changedButtons & (MotionEvent.BUTTON_SECONDARY | MotionEvent.BUTTON_STYLUS_PRIMARY)) != 0) {
                    if ((buttonState & (MotionEvent.BUTTON_SECONDARY | MotionEvent.BUTTON_STYLUS_PRIMARY)) != 0) {
                        sendMouseButton(MouseButtonPacket.BUTTON_RIGHT, true);
                    }
                    else {
                        sendMouseButton(MouseButtonPacket.BUTTON_RIGHT, false);
                    }
                }

                // Mouse tertiary or stylus secondary is middle click
                if ((changedButtons & (MotionEvent.BUTTON_TERTIARY | MotionEvent.BUTTON_STYLUS_SECONDARY)) != 0) {
                    if ((buttonState & (MotionEvent.BUTTON_TERTIARY | MotionEvent.BUTTON_STYLUS_SECONDARY)) != 0) {
                        sendMouseButton(MouseButtonPacket.BUTTON_MIDDLE, true);
                    }
                    else {
                        sendMouseButton(MouseButtonPacket.BUTTON_MIDDLE, false);
                    }
                }

                if (prefConfig.mouseNavButtons) {
                    if ((changedButtons & MotionEvent.BUTTON_BACK) != 0) {
                        if ((buttonState & MotionEvent.BUTTON_BACK) != 0) {
                            sendMouseButton(MouseButtonPacket.BUTTON_X1, true);
                        }
                        else {
                            sendMouseButton(MouseButtonPacket.BUTTON_X1, false);
                        }
                    }

                    if ((changedButtons & MotionEvent.BUTTON_FORWARD) != 0) {
                        if ((buttonState & MotionEvent.BUTTON_FORWARD) != 0) {
                            sendMouseButton(MouseButtonPacket.BUTTON_X2, true);
                        }
                        else {
                            sendMouseButton(MouseButtonPacket.BUTTON_X2, false);
                        }
                    }
                }

                // Handle stylus presses
                if (event.getPointerCount() == 1 && event.getActionIndex() == 0) {
                    if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
                        if (event.getToolType(0) == MotionEvent.TOOL_TYPE_STYLUS) {
                            lastAbsTouchDownTime = event.getEventTime();
                            lastAbsTouchDownX = videoX(view, event.getX(0));
                            lastAbsTouchDownY = videoY(view, event.getY(0));

                            // Stylus is left click
                            sendMouseButton(MouseButtonPacket.BUTTON_LEFT, true);
                        } else if (event.getToolType(0) == MotionEvent.TOOL_TYPE_ERASER) {
                            lastAbsTouchDownTime = event.getEventTime();
                            lastAbsTouchDownX = videoX(view, event.getX(0));
                            lastAbsTouchDownY = videoY(view, event.getY(0));

                            // Eraser is right click
                            sendMouseButton(MouseButtonPacket.BUTTON_RIGHT, true);
                        }
                    }
                    else if (event.getActionMasked() == MotionEvent.ACTION_UP || event.getActionMasked() == MotionEvent.ACTION_CANCEL) {
                        if (event.getToolType(0) == MotionEvent.TOOL_TYPE_STYLUS) {
                            lastAbsTouchUpTime = event.getEventTime();
                            lastAbsTouchUpX = videoX(view, event.getX(0));
                            lastAbsTouchUpY = videoY(view, event.getY(0));

                            // Stylus is left click
                            sendMouseButton(MouseButtonPacket.BUTTON_LEFT, false);
                        } else if (event.getToolType(0) == MotionEvent.TOOL_TYPE_ERASER) {
                            lastAbsTouchUpTime = event.getEventTime();
                            lastAbsTouchUpX = videoX(view, event.getX(0));
                            lastAbsTouchUpY = videoY(view, event.getY(0));

                            // Eraser is right click
                            sendMouseButton(MouseButtonPacket.BUTTON_RIGHT, false);
                        }
                    }
                }

                lastButtonState = buttonState;
            }
            else {
                return handleFinger(view, event);
            }

            // Handled a known source
            return true;
        }

        // Unknown class
        return false;
    }

    @Override
    public boolean onGenericMotionEvent(MotionEvent event) {
        return handleMotionEvent(null, event) || super.onGenericMotionEvent(event);

    }

    private void updateMousePosition(View touchedView, MotionEvent event) {
        float eventX = videoX(touchedView, event.getX(0));
        float eventY = videoY(touchedView, event.getY(0));

        if (event.getPointerCount() == 1 && event.getActionIndex() == 0 &&
                (event.getToolType(0) == MotionEvent.TOOL_TYPE_ERASER ||
                event.getToolType(0) == MotionEvent.TOOL_TYPE_STYLUS))
        {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                case MotionEvent.ACTION_HOVER_ENTER:
                case MotionEvent.ACTION_HOVER_EXIT:
                case MotionEvent.ACTION_HOVER_MOVE:
                    if (event.getEventTime() - lastAbsTouchUpTime <= STYLUS_UP_DEAD_ZONE_DELAY &&
                            Math.sqrt(Math.pow(eventX - lastAbsTouchUpX, 2) + Math.pow(eventY - lastAbsTouchUpY, 2)) <= STYLUS_UP_DEAD_ZONE_RADIUS) {
                        // Enforce a small deadzone between touch up and hover or touch down to allow more precise double-clicking
                        return;
                    }
                    break;

                case MotionEvent.ACTION_MOVE:
                case MotionEvent.ACTION_UP:
                    if (event.getEventTime() - lastAbsTouchDownTime <= STYLUS_DOWN_DEAD_ZONE_DELAY &&
                            Math.sqrt(Math.pow(eventX - lastAbsTouchDownX, 2) + Math.pow(eventY - lastAbsTouchDownY, 2)) <= STYLUS_DOWN_DEAD_ZONE_RADIUS) {
                        // Enforce a small deadzone between touch down and move or touch up to allow more precise double-clicking
                        return;
                    }
                    break;
            }
        }

        // We may get values slightly outside our view region on ACTION_HOVER_ENTER and ACTION_HOVER_EXIT.
        // Normalize these to the view size. We can't just drop them because we won't always get an event
        // right at the boundary of the view, so dropping them would result in our cursor never really
        // reaching the sides of the screen.
        eventX = Math.min(Math.max(eventX, 0), streamView.getWidth());
        eventY = Math.min(Math.max(eventY, 0), streamView.getHeight());

        conn.sendMousePosition((short)eventX, (short)eventY, (short)streamView.getWidth(), (short)streamView.getHeight());
    }

    @Override
    public boolean onGenericMotion(View view, MotionEvent event) {
        return handleMotionEvent(view, event);
    }

    @SuppressLint("ClickableViewAccessibility")
    @Override
    public boolean onTouch(View view, MotionEvent event) {
        if (event.getAction() == MotionEvent.ACTION_DOWN) {
            // Tell the OS not to buffer input events for us
            //
            // NB: This is still needed even when we call the newer requestUnbufferedDispatch()!
            view.requestUnbufferedDispatch(event);
        }

        boolean handled = handleMotionEvent(view, event);
        int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP ||
                action == MotionEvent.ACTION_CANCEL) {
            FarLoomEventLog.record("stream", action == MotionEvent.ACTION_CANCEL || isCancelledUp(event)
                    ? "touch_cancel" : "touch_end", handled ? "handled_locally" : "not_handled");
        }
        return handled;
    }

    private static String loggedStage(String stage) {
        // NvConnection can use the remote application name as a stage. Never record it.
        if (!FarLoomEventLog.enabled()) return "disabled";
        for (int index = 0; index < 12; index++) {
            if (MoonBridge.getStageName(index).equals(stage)) return "native_" + index;
        }
        return "application";
    }

    @Override
    public void stageStarting(final String stage) {
        if (stopRequested) return;
        FarLoomEventLog.record("stream", "stage_start", loggedStage(stage));
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (stopRequested || !foreground || isFinishing()) return;
                if (spinner != null) {
                    spinner.setMessage(getResources().getString(R.string.conn_starting) + " " + stage);
                }
            }
        });
    }

    @Override
    public void stageComplete(String stage) {
        FarLoomEventLog.record("stream", "stage_complete", loggedStage(stage));
    }

    private void startVideoWatch() {
        videoWatchHandler.removeCallbacks(videoWatch);
        if (!foreground || !connected || stopRequested || isFinishing()) return;
        videoWatchStartedMs = SystemClock.uptimeMillis();
        videoRecoveryFrameMs = -1;
        videoWatchHandler.postDelayed(videoWatch, 1500);
    }

    private void checkVideoProgress() {
        if (!foreground || !connected || stopRequested || isFinishing() || isDestroyed()) return;
        long lastFrame = decoderRenderer.getLastDecodedFrameMs();
        long now = SystemClock.uptimeMillis();
        // The control channel is ready before the host encoder. Query live
        // bitrate capability only once video proves the encoder is running.
        if (lastFrame > 0 && sessionBitrate != null) sessionBitrate.start();
        if (lastFrame > 0 && now - lastFrame >= 1500 && videoRecoveryFrameMs != lastFrame) {
            videoRecoveryFrameMs = lastFrame;
            MoonBridge.requestIdrFrame();
            FarLoomEventLog.record("stream", "video_progress", "refresh_requested");
        }
        long deadline = Math.max(lastFrame, videoWatchStartedMs) + (lastFrame == 0 ? FIRST_DECODED_FRAME_MS : VIDEO_STALL_MS);
        if (deadline > now) {
            videoWatchHandler.postAtTime(videoWatch, Math.min(deadline, now + 1500));
            return;
        }
        displayedFailureDialog = true;
        FarLoomEventLog.record("stream", "video_progress", lastFrame == 0 ? "first_frame_timeout" : "stalled");
        stopConnection();
        hideSessionKeyboard();
        showConnectionRecovery(R.string.fls_connection_lost, getString(R.string.fls_video_stalled));
    }

    private void stopConnection() {
        if (sessionBitrate != null) sessionBitrate.close();
        videoWatchHandler.removeCallbacks(videoWatch);
        if (sessionDisplays != null) sessionDisplays.cancel();
        if (sessionAudio != null) sessionAudio.cancel();
        if (!stopRequested && conn != null && attemptedConnection) {
            FarLoomEventLog.record("stream", "connection_stop", "requested");
            stopRequested = true;
            releaseRemoteInputs();
            connecting = connected = false;
            if (inputCaptureProvider != null) setInputGrabState(false);
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            updateSessionTools();
            updatePipAutoEnter();

            if (controllerHandler != null) controllerHandler.stop();

            // Update GameManager state to indicate we're no longer in game
            UiHelper.notifyStreamEnded(this);

            // Stop may take a few hundred ms to do some network I/O to tell
            // the server we're going away and clean up. Let it run in a separate
            // thread to keep things smooth for the UI. Inside moonlight-common,
            // we prevent another thread from starting a connection before and
            // during the process of stopping this one.
            new Thread() {
                public void run() {
                    conn.stop();
                    stopComplete = true;
                    runOnUiThread(() -> finishPendingRestart());
                }
            }.start();
        }
        if (!attemptedConnection) stopComplete = true;
    }

    private void restartSession(boolean resumeOnly) {
        if (pendingRestart != null || isFinishing()) return;
        FarLoomEventLog.record("stream", "reconnect", resumeOnly || hasStreamed ? "resume_requested" : "start_requested");
        if (!FarLoomRecent.isCurrentConnection(this, connectionUuid, connectionEpoch)) {
            stopConnection();
            rejectStreamRequest(getString(R.string.fls_host_removed));
            return;
        }
        displayedFailureDialog = true;
        pendingRestart = new Intent(getIntent());
        pendingRestart.putExtra(EXTRA_CONNECTION_EPOCH, connectionEpoch);
        pendingRestart.putExtra(EXTRA_RESUME_ONLY, resumeOnly || hasStreamed || getIntent().getBooleanExtra(EXTRA_RESUME_ONLY, false));
        pendingRestart.putExtra(EXTRA_CONFIRMED_QUIT_ID, 0);
        if (sessionMenu != null) sessionMenu.dismiss();
        hideSessionKeyboard();
        spinner = SpinnerDialog.displayDialog(this, getString(R.string.fls_reconnecting), getString(R.string.fls_reconnecting_detail), true);
        stopConnection();
        if (stopComplete) finishPendingRestart();
    }

    private void finishPendingRestart() {
        if (pendingRestart == null || !stopComplete || !foreground || isFinishing() || isDestroyed()) return;
        Intent next = pendingRestart;
        pendingRestart = null;
        if (spinner != null) { spinner.dismiss(); spinner = null; }
        finish();
        startActivity(next);
    }

    private void showConnectionRecovery(int title, String details) {
        if (isFinishing() || !foreground || pendingRestart != null) return;
        if (sessionMenu != null) sessionMenu.dismiss();
        FarLoomSheet sheet = new FarLoomSheet(this, true);
        sessionMenu = sheet;
        String diagnostics = lastConnectionMessage == null ? details : lastConnectionMessage + "\n\n" + details;
        sheet.push(title, R.string.fls_return_device, column -> {
            FarLoomSheet.body(column, R.string.fls_recovery_detail);
            LinearLayout group = FarLoomSheet.group(column);
            FarLoomSheet.action(group, R.id.flsRetry, R.string.fls_retry, false, false, v -> restartSession(hasStreamed));
            FarLoomSheet.action(group, R.id.flsReturn, R.string.fls_return_device, false, false, v -> sheet.dismiss());
            FarLoomSheet.action(group, R.id.flsFailureDetails, R.string.fls_failure_details, true, false,
                    v -> sheet.push(R.string.fls_failure_details, detailColumn -> {
                        FarLoomSheet.field(FarLoomSheet.group(detailColumn), R.string.fls_failure_reason, diagnostics, true);
                    }));
        });
        sheet.setOnDismissListener(d -> {
            sessionMenu = null;
            if (pendingRestart == null && !connected && !isFinishing()) finish();
        });
        sheet.show();
    }

    @Override
    public void stageFailed(final String stage, final int portFlags, final int errorCode) {
        if (stopRequested) return;
        FarLoomEventLog.record("stream", "stage_failed", loggedStage(stage) + "_code_" + errorCode + "_ports_" + portFlags);
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (stopRequested || !foreground || isFinishing()) return;
                if (spinner != null) {
                    spinner.dismiss();
                    spinner = null;
                }

                if (!displayedFailureDialog) {
                    displayedFailureDialog = true;
                    LimeLog.severe(stage + " failed: " + errorCode);

                    // If video initialization failed and the surface is still valid, display extra information for the user
                    if (stage.contains("video") && streamView.getHolder().getSurface().isValid()) {
                        Toast.makeText(Game.this, getResources().getText(R.string.video_decoder_init_failed), Toast.LENGTH_LONG).show();
                    }

                    String dialogText = getResources().getString(R.string.conn_error_msg) + " " + stage +" (error "+errorCode+")";

                    if (portFlags != 0) {
                        dialogText += "\n\n" + getResources().getString(R.string.check_ports_msg) + "\n" +
                                MoonBridge.stringifyPortFlags(portFlags, "\n");
                    }

                    stopConnection();
                    showConnectionRecovery(R.string.fls_connect_failed, dialogText);
                }
            }
        });
    }

    @Override
    public void connectionTerminated(final int errorCode) {
        if (stopRequested) return;
        FarLoomEventLog.record("stream", "connection_terminated", "code_" + errorCode);
        final int portFlags = MoonBridge.getPortFlagsFromTerminationErrorCode(errorCode);

        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (stopRequested || !foreground || isFinishing()) return;
                if (!displayedFailureDialog) {
                    displayedFailureDialog = true;
                    LimeLog.severe("Connection terminated: " + errorCode);
                    stopConnection();

                    // Display the error dialog if it was an unexpected termination.
                    // Otherwise, just finish the activity immediately.
                    if (errorCode != MoonBridge.ML_ERROR_GRACEFUL_TERMINATION) {
                        String message;

                        switch (errorCode) {
                            case MoonBridge.ML_ERROR_NO_VIDEO_TRAFFIC:
                                message = getString(R.string.no_video_received_error);
                                break;
                            case MoonBridge.ML_ERROR_NO_VIDEO_FRAME:
                                message = getString(R.string.no_frame_received_error);
                                break;
                            case MoonBridge.ML_ERROR_UNEXPECTED_EARLY_TERMINATION:
                            case MoonBridge.ML_ERROR_PROTECTED_CONTENT:
                                message = getString(R.string.early_termination_error);
                                break;
                            case MoonBridge.ML_ERROR_FRAME_CONVERSION:
                                message = getString(R.string.frame_conversion_error);
                                break;
                            default:
                                message = getString(R.string.conn_terminated_msg);
                                break;
                        }
                        String code = Math.abs((long) errorCode) > 1000 ? Integer.toHexString(errorCode) : Integer.toString(errorCode);
                        message += "\n\n" + getString(R.string.error_code_prefix) + " " + code;

                        if (portFlags != 0) {
                            message += "\n\n" + getResources().getString(R.string.check_ports_msg) + "\n" +
                                    MoonBridge.stringifyPortFlags(portFlags, "\n");
                        }

                        showConnectionRecovery(R.string.fls_connection_lost, message);
                    }
                    else {
                        finish();
                    }
                }
            }
        });
    }

    @Override
    public void connectionStatusUpdate(final int connectionStatus) {
        if (loggedConnectionStatus != connectionStatus) {
            loggedConnectionStatus = connectionStatus;
            FarLoomEventLog.record("stream", "connection_status", "state_" + connectionStatus);
        }
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (prefConfig.disableWarnings) {
                    return;
                }

                if (connectionStatus == MoonBridge.CONN_STATUS_POOR) {
                    if (sessionBitrate != null && sessionBitrate.enabled()) {
                        notificationOverlayView.setText(R.string.fls_bitrate_adapting);
                    } else if (prefConfig.bitrate > 5000) {
                        notificationOverlayView.setText(getResources().getString(R.string.slow_connection_msg));
                    }
                    else {
                        notificationOverlayView.setText(getResources().getString(R.string.poor_connection_msg));
                    }

                    requestedNotificationOverlayVisibility = View.VISIBLE;
                }
                else if (connectionStatus == MoonBridge.CONN_STATUS_OKAY) {
                    requestedNotificationOverlayVisibility = View.GONE;
                }

                if (!isHidingOverlays) {
                    notificationOverlayView.setVisibility(requestedNotificationOverlayVisibility);
                }
            }
        });
    }

    @Override
    public void connectionStarted() {
        if (stopRequested) return;
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (stopRequested || isFinishing() || !foreground || connected || hasStreamed) return;
                if (!FarLoomRecent.recordStarted(Game.this, connectionUuid, connectionEpoch)) {
                    stopConnection();
                    rejectStreamRequest(getString(R.string.fls_host_removed));
                    return;
                }
                if (spinner != null) {
                    spinner.dismiss();
                    spinner = null;
                }

                connected = true;
                nativeTouchSupported = MoonBridge.supportsNativeTouch();
                connecting = false;
                hasStreamed = true;
                FarLoomEventLog.record("stream", "connected", "accepted");
                startVideoWatch();
                ComputerDetails computer = new ComputerDetails();
                computer.name = pcName;
                computer.uuid = connectionUuid;
                new Thread(() -> {
                    if (stopRequested || !FarLoomRecent.isCurrentConnection(Game.this, connectionUuid, connectionEpoch)) return;
                    ShortcutHelper shortcuts = new ShortcutHelper(Game.this);
                    shortcuts.reportComputerShortcutUsed(computer);
                    if (appName != null) shortcuts.reportGameLaunched(computer, app);
                }, "FarLoom shortcut usage").start();
                updateSessionTools();
                updatePipAutoEnter();
                if (sessionDisplays != null) sessionDisplays.refresh();

                // Hide the mouse cursor now after a short delay.
                // Doing it before dismissing the spinner seems to be undone
                // when the spinner gets displayed. On Android Q, even now
                // is too early to capture. We will delay a second to allow
                // the spinner to dismiss before capturing.
                Handler h = new Handler();
                h.postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        if (connected && !stopRequested && !isFinishing()) setInputGrabState(true);
                    }
                }, 500);

                // Keep the display on
                getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

                // Update GameManager state to indicate we're in game
                UiHelper.notifyStreamConnected(Game.this);

                hideSystemUi(1000);
            }
        });

    }

    @Override
    public void displayMessage(final String message) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (stopRequested || isFinishing()) return;
                lastConnectionMessage = message;
                Toast.makeText(Game.this, message, Toast.LENGTH_LONG).show();
            }
        });
    }

    @Override
    public void displayTransientMessage(final String message) {
        if (!prefConfig.disableWarnings) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    Toast.makeText(Game.this, message, Toast.LENGTH_LONG).show();
                }
            });
        }
    }

    @Override
    public void rumble(short controllerNumber, short lowFreqMotor, short highFreqMotor) {
        LimeLog.info(String.format((Locale)null, "Rumble on gamepad %d: %04x %04x", controllerNumber, lowFreqMotor, highFreqMotor));

        controllerHandler.handleRumble(controllerNumber, lowFreqMotor, highFreqMotor);
    }

    @Override
    public void rumbleTriggers(short controllerNumber, short leftTrigger, short rightTrigger) {
        LimeLog.info(String.format((Locale)null, "Rumble on gamepad triggers %d: %04x %04x", controllerNumber, leftTrigger, rightTrigger));

        controllerHandler.handleRumbleTriggers(controllerNumber, leftTrigger, rightTrigger);
    }

    @Override
    public void setHdrMode(boolean enabled, byte[] hdrMetadata) {
        LimeLog.info("Display HDR mode: " + (enabled ? "enabled" : "disabled"));
        decoderRenderer.setHdrMode(enabled, hdrMetadata);
    }

    @Override
    public void setMotionEventState(short controllerNumber, byte motionType, short reportRateHz) {
        controllerHandler.handleSetMotionEventState(controllerNumber, motionType, reportRateHz);
    }

    @Override
    public void setControllerLED(short controllerNumber, byte r, byte g, byte b) {
        controllerHandler.handleSetControllerLED(controllerNumber, r, g, b);
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        FarLoomEventLog.record("stream", "surface_changed", "width=" + width + " height=" + height);
        if (!surfaceCreated) {
            throw new IllegalStateException("Surface changed before creation!");
        }

        if (!attemptedConnection) {
            if (stopRequested || isFinishing()) return;
            if (!FarLoomRecent.isCurrentConnection(this, connectionUuid, connectionEpoch)) {
                rejectStreamRequest(getString(R.string.fls_host_removed));
                return;
            }
            attemptedConnection = true;
            connecting = true;

            // Update GameManager state to indicate we're "loading" while connecting
            UiHelper.notifyStreamConnecting(Game.this);

            decoderRenderer.setRenderTarget(holder);
            conn.start(audioRenderer,
                    decoderRenderer, Game.this);
        }
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        FarLoomEventLog.record("stream", "surface_created", "connected=" + connected + " stopping=" + stopRequested);
        float desiredFrameRate;

        surfaceCreated = true;

        // Android will pick the lowest matching refresh rate for a given frame rate value, so we want
        // to report the true FPS value if refresh rate reduction is enabled. We also report the true
        // FPS value if there's no suitable matching refresh rate. In that case, Android could try to
        // select a lower refresh rate that avoids uneven pull-down (ex: 30 Hz for a 60 FPS stream on
        // a display that maxes out at 50 Hz).
        if (mayReduceRefreshRate() || desiredRefreshRate < prefConfig.fps) {
            desiredFrameRate = prefConfig.fps;
        }
        else {
            // Otherwise, we will pretend that our frame rate matches the refresh rate we picked in
            // prepareDisplayForRendering(). This will usually be the highest refresh rate that our
            // frame rate evenly divides into, which ensures the lowest possible display latency.
            desiredFrameRate = desiredRefreshRate;
        }

        // Tell the OS about our frame rate to allow it to adapt the display refresh rate appropriately
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            // We want to change frame rate even if it's not seamless, since prepareDisplayForRendering()
            // will not set the display mode on S+ if it only differs by the refresh rate. It depends
            // on us to trigger the frame rate switch here.
            holder.getSurface().setFrameRate(desiredFrameRate,
                    Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                    Surface.CHANGE_FRAME_RATE_ALWAYS);
        }
        else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            holder.getSurface().setFrameRate(desiredFrameRate,
                    Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE);
        }

        // Disable producer throttling on the underlying surface for reduced latency
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.CINNAMON_BUN) {
            holder.getSurface().setProducerThrottlingEnabled(false);
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        FarLoomEventLog.record("stream", "surface_destroyed", "connected=" + connected +
                " foreground=" + foreground + " finishing=" + isFinishing());
        if (!surfaceCreated) {
            throw new IllegalStateException("Surface destroyed before creation!");
        }

        if (attemptedConnection) {
            videoWatchHandler.removeCallbacks(videoWatch);
            // Let the decoder know immediately that the surface is gone
            decoderRenderer.prepareForStop();

            if (connected) {
                stopConnection();
            }
        }
    }

    @Override
    public void mouseMove(int deltaX, int deltaY) {
        conn.sendMouseMove((short) deltaX, (short) deltaY);
    }

    @Override
    public void mouseButtonEvent(int buttonId, boolean down) {
        byte buttonIndex;

        switch (buttonId)
        {
        case EvdevListener.BUTTON_LEFT:
            buttonIndex = MouseButtonPacket.BUTTON_LEFT;
            break;
        case EvdevListener.BUTTON_MIDDLE:
            buttonIndex = MouseButtonPacket.BUTTON_MIDDLE;
            break;
        case EvdevListener.BUTTON_RIGHT:
            buttonIndex = MouseButtonPacket.BUTTON_RIGHT;
            break;
        case EvdevListener.BUTTON_X1:
            buttonIndex = MouseButtonPacket.BUTTON_X1;
            break;
        case EvdevListener.BUTTON_X2:
            buttonIndex = MouseButtonPacket.BUTTON_X2;
            break;
        default:
            LimeLog.warning("Unhandled button: "+buttonId);
            return;
        }

        if (down) {
            sendMouseButton(buttonIndex, true);
        }
        else {
            sendMouseButton(buttonIndex, false);
        }
    }

    @Override
    public void mouseVScroll(byte amount) {
        conn.sendMouseScroll(amount);
    }

    @Override
    public void mouseHScroll(byte amount) {
        conn.sendMouseHScroll(amount);
    }

    @Override
    public void keyboardEvent(boolean buttonDown, short keyCode) {
        short keyMap = keyboardTranslator.translate(keyCode, -1);
        if (keyMap != 0) {
            // handleSpecialKeys() takes the Android keycode
            if (handleSpecialKeys(keyCode, buttonDown)) {
                return;
            }

            if (buttonDown) {
                sendTrackedKey(keyMap, KeyboardPacket.KEY_DOWN, getModifierState(keyCode), (byte)0);
            }
            else {
                sendTrackedKey(keyMap, KeyboardPacket.KEY_UP, getModifierState(keyCode), (byte)0);
            }
        }
    }

    @Override
    public void onSystemUiVisibilityChange(int visibility) {
        // Don't do anything if we're not connected
        if (!connected) {
            return;
        }

        // This flag is set for all devices
        if ((visibility & View.SYSTEM_UI_FLAG_FULLSCREEN) == 0) {
            hideSystemUi(2000);
        }
        else if ((visibility & View.SYSTEM_UI_FLAG_HIDE_NAVIGATION) == 0) {
            hideSystemUi(2000);
        }
    }

    @Override
    public void onVideoSizeChanged(int width, int height) {
        FarLoomEventLog.record("stream", "video_size", "width_" + width + "_height_" + height);
        runOnUiThread(() -> {
            if (stopRequested || isFinishing() || isDestroyed()) return;
            if (!com.limelight.nvstream.FarLoomVideoContract.matchesRequestedSize(
                    prefConfig.width, prefConfig.height, width, height)) {
                displayedFailureDialog = true;
                stopConnection();
                rejectStreamRequest(getString(R.string.fls_resolution_mismatch));
                return;
            }
            if (streamView.setVideoSize(width, height)) {
                hideSessionKeyboard();
                inputViewport.forgetTarget();
                cancelFingerInput();
                resetZoom();
            }
        });
    }

    @Override
    public void onPerfUpdate(final String text) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (stopRequested || isFinishing()) return;
                lastPerformanceText = text;
                performanceOverlayView.setText(text);
                if (statsDetailView != null && statsDetailView.isAttachedToWindow()) statsDetailView.setText(text);
            }
        });
    }

    @Override
    public void onUsbPermissionPromptStarting() {
        // Disable PiP auto-enter while the USB permission prompt is on-screen. This prevents
        // us from entering PiP while the user is interacting with the OS permission dialog.
        suppressPipRefCount++;
        updatePipAutoEnter();
    }

    @Override
    public void onUsbPermissionPromptCompleted() {
        suppressPipRefCount--;
        updatePipAutoEnter();
    }

    @Override
    public boolean onKey(View view, int keyCode, KeyEvent keyEvent) {
        switch (keyEvent.getAction()) {
            case KeyEvent.ACTION_DOWN:
                return handleKeyDown(keyEvent);
            case KeyEvent.ACTION_UP:
                return handleKeyUp(keyEvent);
            case KeyEvent.ACTION_MULTIPLE:
                return handleKeyMultiple(keyEvent);
            default:
                return false;
        }
    }
}
