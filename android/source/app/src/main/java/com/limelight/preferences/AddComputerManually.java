package com.limelight.preferences;

import android.app.Service;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.content.res.Configuration;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.TextView;
import android.widget.Toast;

import com.limelight.FarLoomHelpActivity;
import com.limelight.FarLoomActivity;
import com.limelight.FarLoomEventLog;
import com.limelight.R;
import com.limelight.computers.ComputerManagerService;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.ui.FarLoomRecent;
import com.limelight.ui.FarLoomUi;
import com.limelight.ui.FarLoomWorkbench;
import com.limelight.utils.UiHelper;

import org.json.JSONArray;
import org.json.JSONObject;

import java.net.URI;

import static com.limelight.ui.FarLoomWorkbench.json;

public class AddComputerManually extends FarLoomActivity {
    private TextView hostText;
    private TextView errorText;
    private ComputerManagerService.ComputerManagerBinder managerBinder;
    private Thread lookup;
    private FarLoomWorkbench workbench;
    private android.window.OnBackInvokedCallback workbenchBack;
    private int workbenchError;
    private boolean bound;
    private boolean visible;
    private final ServiceConnection serviceConnection = new ServiceConnection() {
        public void onServiceConnected(ComponentName className, IBinder binder) {
            managerBinder = (ComputerManagerService.ComputerManagerBinder) binder;
            updateButton();
        }

        public void onServiceDisconnected(ComponentName className) {
            managerBinder = null;
            stopLookup();
            if (visible) showError(R.string.error_manager_not_running);
        }
    };

    private void updateButton() {
        if (workbench != null) { workbench.publish(); return; }
        TextView action = findViewById(R.id.addPcButton);
        action.setText(lookup == null ? R.string.fl_add_device : R.string.fl_address_checking);
        action.setEnabled(visible && managerBinder != null && lookup == null);
        hostText.setEnabled(lookup == null);
    }

    private void showError(int message) {
        if (workbench != null) {
            workbenchError = message;
            workbench.publish();
            return;
        }
        errorText.setVisibility(View.VISIBLE);
        errorText.setText(message);
        hostText.requestFocus();
    }

    private void stopLookup() {
        if (lookup != null) {
            FarLoomEventLog.record("address", "discover", "cancelled");
            lookup.interrupt();
        }
        lookup = null;
        updateButton();
    }

    private boolean submit(String value) {
        if (!visible || lookup != null || managerBinder == null) return false;
        String input = value.trim();
        URI address = FarLoomManualAddress.parse(input);
        if (address == null) {
            FarLoomEventLog.record("address", "discover", "rejected");
            showError(input.isEmpty() ? R.string.fl_address_empty : R.string.fl_address_invalid);
            return true;
        }
        if (workbench == null) errorText.setVisibility(View.GONE);
        else workbenchError = 0;
        ComputerDetails details = new ComputerDetails();
        details.manualAddress = new ComputerDetails.AddressTuple(address.getHost(),
                address.getPort() < 0 ? NvHTTP.DEFAULT_HTTP_PORT : address.getPort());
        ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        FarLoomEventLog.record("address", "discover", "started");
        lookup = new Thread(() -> {
            Thread request = Thread.currentThread();
            int failure = 0;
            try {
                if (!binder.addComputerBlocking(details)) failure = R.string.fl_address_unreachable;
            } catch (InterruptedException interrupted) {
                return;
            } catch (IllegalArgumentException invalid) {
                failure = R.string.fl_address_invalid;
            }
            final int result = failure;
            runOnUiThread(() -> {
                if (!visible || isFinishing() || isDestroyed() || lookup != request || binder != managerBinder) return;
                lookup = null;
                updateButton();
                if (result != 0) {
                    FarLoomEventLog.record("address", "discover", "rejected");
                    showError(result);
                } else {
                    FarLoomEventLog.record("address", "discover", "accepted");
                    FarLoomRecent.hostAdded(this, details.uuid);
                    Toast.makeText(this, R.string.addpc_success, Toast.LENGTH_SHORT).show();
                    finish();
                }
            });
        }, "FarLoom - add device");
        updateButton();
        lookup.start();
        return true;
    }

    @Override
    protected void onStart() {
        super.onStart();
        visible = true;
        updateButton();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (workbench != null) workbench.resume();
    }

    @Override
    protected void onPause() {
        if (workbench != null) workbench.pause();
        super.onPause();
    }

    @Override
    protected void onStop() {
        visible = false;
        stopLookup();
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        if (bound) unbindService(serviceConnection);
        if (workbench != null) {
            if (Build.VERSION.SDK_INT >= 33) getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(workbenchBack);
            workbench.close();
        }
        super.onDestroy();
    }

    @Override public void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        if (workbench != null) { workbench.applyBars(); workbench.publish(); }
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus && workbench != null) workbench.applyBars();
    }

    private JSONObject workbenchState() {
        return json("platform", "android", "screen", "add", "devices", new JSONArray(),
                "add", json("busy", lookup != null, "disabled", !visible || managerBinder == null,
                        "error", workbenchError == 0 ? "" : getString(workbenchError)));
    }

    private boolean workbenchAction(JSONObject frame) {
        if (!visible || !hasWindowFocus()) return false;
        switch (frame.optString("action")) {
            case "back.root": finish(); return true;
            case "help": FarLoomHelpActivity.open(this, true); return true;
            case "device.add":
                Object address = frame.opt("address");
                return address instanceof String && submit((String) address);
            default: return false;
        }
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        UiHelper.setLocale(this);
        workbench = FarLoomWorkbench.mount(this, true, this::workbenchState, this::workbenchAction);
        if (workbench == null) initializeNativeForm();
        else if (Build.VERSION.SDK_INT >= 33) {
            workbenchBack = this::finish;
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(0, workbenchBack);
        }
        bound = bindService(new Intent(this, ComputerManagerService.class), serviceConnection, Service.BIND_AUTO_CREATE);
        if (!bound) showError(R.string.error_manager_not_running);
    }

    private void initializeNativeForm() {
        setContentView(R.layout.activity_add_computer_manually);
        FarLoomUi.installPage(this, true);
        findViewById(R.id.flAddBack).setOnClickListener(view -> finish());
        findViewById(R.id.flAddHelp).setOnClickListener(view -> FarLoomHelpActivity.open(this, true));
        hostText = findViewById(R.id.hostTextView);
        errorText = findViewById(R.id.flAddressError);
        hostText.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        hostText.setOnEditorActionListener((field, action, key) -> {
            if (action == EditorInfo.IME_ACTION_DONE || (key != null && key.getAction() == KeyEvent.ACTION_DOWN &&
                    key.getKeyCode() == KeyEvent.KEYCODE_ENTER)) return submit(hostText.getText().toString());
            if (action == EditorInfo.IME_ACTION_PREVIOUS) {
                InputMethodManager keyboard = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
                keyboard.hideSoftInputFromWindow(hostText.getWindowToken(), 0);
            }
            return false;
        });
        findViewById(R.id.addPcButton).setOnClickListener(view -> submit(hostText.getText().toString()));
    }
}
