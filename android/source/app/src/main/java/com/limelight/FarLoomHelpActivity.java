package com.limelight;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;

import com.limelight.preferences.AddComputerManually;
import com.limelight.ui.FarLoomUi;
import com.limelight.utils.UiHelper;

/** Bundled connection help. This activity displays only local Android resources. */
public final class FarLoomHelpActivity extends FarLoomActivity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        UiHelper.setLocale(this);
        setContentView(R.layout.fl_help);
        FarLoomUi.installPage(this, false);
        findViewById(R.id.flHelpBack).setOnClickListener(v -> finish());
        findViewById(R.id.flHelpAdd).setOnClickListener(v -> {
            if (!getIntent().getBooleanExtra("from_address_form", false))
                startActivity(new Intent(this, AddComputerManually.class));
            finish();
        });
    }

    public static void open(Activity parent, boolean fromAddressForm) {
        parent.startActivity(new Intent(parent, FarLoomHelpActivity.class).putExtra("from_address_form", fromAddressForm));
    }
}
