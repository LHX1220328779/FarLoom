package com.limelight.ui;

import android.animation.ObjectAnimator;
import android.animation.PropertyValuesHolder;
import android.animation.StateListAnimator;
import android.animation.ValueAnimator;
import android.os.Build;
import android.provider.Settings;
import android.view.View;
import android.view.ViewGroup;
import android.view.animation.PathInterpolator;
import android.widget.AbsListView;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ImageButton;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import com.limelight.R;

/** Compositor-only feedback on controls. It never intercepts input or animates the stream surface. */
public final class FarLoomMotion {
    private FarLoomMotion() {}
    private static final PathInterpolator PRESS=new PathInterpolator(.22f,.65f,.28f,1f);
    private static final PathInterpolator SETTLE=new PathInterpolator(.22f,1f,.34f,1f);

    private static boolean enabled(View view) {
        if (Build.VERSION.SDK_INT>=26) return ValueAnimator.areAnimatorsEnabled();
        return Settings.Global.getFloat(view.getContext().getContentResolver(),Settings.Global.ANIMATOR_DURATION_SCALE,1f)>0;
    }

    private static ObjectAnimator size(float scale,int ms,PathInterpolator curve) {
        ObjectAnimator a=ObjectAnimator.ofPropertyValuesHolder((Object)null,
                PropertyValuesHolder.ofFloat(View.SCALE_X,scale), PropertyValuesHolder.ofFloat(View.SCALE_Y,scale));
        a.setDuration(ms);a.setInterpolator(curve);return a;
    }

    public static void controls(View root) {
        if(root!=null && enabled(root)) add(root);
    }
    private static void add(View v) {
        boolean textField=v instanceof EditText || v instanceof SeekBar || v instanceof Switch;
        boolean container=v instanceof AbsListView || v instanceof ScrollView;
        if (!textField && !container && (v instanceof Button || v instanceof ImageButton || v.hasOnClickListeners() || v.getId()==R.id.flDeviceRow) &&
                v.getTag(R.id.flpMotion)==null) {
            // Wide rows compress less than compact controls. A state animator leaves click timing and hit testing native.
            float pressed=(v instanceof ImageButton) ? .94f : (v instanceof Button ? .975f : .99f);
            StateListAnimator states=new StateListAnimator();
            states.addState(new int[]{android.R.attr.state_enabled,android.R.attr.state_pressed},size(pressed,78,PRESS));
            states.addState(new int[0], size(1f,145,SETTLE));
            v.setStateListAnimator(states);v.setTag(R.id.flpMotion,Boolean.TRUE);
        }
        if(v instanceof ViewGroup && !textField) {
            ViewGroup g=(ViewGroup)v;for(int i=0;i<g.getChildCount();i++)add(g.getChildAt(i));
        }
    }

    public static void enter(View v,int direction,float distanceDp,boolean vertical) {
        if(v==null)return;
        v.animate().cancel();v.setTranslationX(0);v.setTranslationY(0);v.setAlpha(1f);
        if (direction==0 || !enabled(v))return;
        float delta=Math.signum(direction)*distanceDp*v.getResources().getDisplayMetrics().density;
        if(vertical)v.setTranslationY(delta);else v.setTranslationX(v.getLayoutDirection()==View.LAYOUT_DIRECTION_RTL?-delta:delta);
        v.setAlpha(.8f);v.animate().translationX(0).translationY(0).alpha(1f).setDuration(vertical?210:175).setInterpolator(SETTLE).start();
    }
}
