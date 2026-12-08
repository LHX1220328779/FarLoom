package com.limelight;

import android.app.Activity;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.os.Build;
import android.os.Bundle;
import android.view.Display;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.*;

import com.limelight.preferences.FarLoomVideoMode;
import com.limelight.preferences.FarLoomResolutionChoice;
import com.limelight.preferences.FarLoomVideoOptions;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.preferences.StreamSettings;
import com.limelight.ui.FarLoomUi;
import com.limelight.ui.FarLoomMotion;
import com.limelight.utils.UiHelper;

import java.util.HashMap;
import java.util.Map;
import java.util.function.Consumer;

import static com.limelight.preferences.FarLoomVideoOptions.mbps;

/** Native hierarchical preferences. Selection pages are restorable; bitrate changes are staged. */
public final class FarLoomPreferences extends FarLoomActivity {
    private enum Page {
        HOME(R.string.flp_home,null), VIDEO(R.string.flp_video,HOME), INPUT(R.string.flp_input,HOME),
        RESOLUTION(R.string.flp_resolution,VIDEO), FPS(R.string.flp_fps,VIDEO), BITRATE(R.string.flp_bitrate,VIDEO);
        final int title; final Page parent;
        Page(int title,Page parent) { this.title=title; this.parent=parent; }
    }
    private static final int MATCH=ViewGroup.LayoutParams.MATCH_PARENT, WRAP=ViewGroup.LayoutParams.WRAP_CONTENT;
    private Page page=Page.HOME;
    private Page entry=Page.HOME;
    private FarLoomVideoOptions options;
    private PreferenceConfiguration config;
    private FarLoomUi.PageColumn root;
    private LinearLayout content, group;
    private int draft=-1;
    private int formatWidth=-1, formatHeight=-1, formatRate=-1;
    private boolean rendered;

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        UiHelper.setLocale(this);
        options=new FarLoomVideoOptions(this);
        String requested=getIntent().getStringExtra("flp.page");
        if (requested!=null) {
            try { entry=Page.valueOf(requested); } catch(IllegalArgumentException ignored) { entry=Page.HOME; }
        }
        page=entry;
        if (state!=null) {
            try { page=Page.valueOf(state.getString("flp.page",entry.name())); } catch(IllegalArgumentException ignored) { page=entry; }
        }
        if (state!=null) {
            draft=state.getInt("flp.draft",-1);
            formatWidth=state.getInt("flp.width",-1);formatHeight=state.getInt("flp.height",-1);formatRate=state.getInt("flp.fps",-1);
        }
        root=new FarLoomUi.PageColumn(this,null);
        root.setOrientation(LinearLayout.VERTICAL); root.setBackgroundResource(R.drawable.fl_workspace);
        setContentView(root); FarLoomUi.installPage(this,false);
        if (Build.VERSION.SDK_INT >= 33) getOnBackInvokedDispatcher().registerOnBackInvokedCallback(0,this::up);
    }
    @Override protected void onResume() { super.onResume(); render(0); }
    @Override protected void onSaveInstanceState(Bundle b) { super.onSaveInstanceState(b); b.putString("flp.page",page.name()); b.putInt("flp.draft",draft); b.putInt("flp.width",formatWidth); b.putInt("flp.height",formatHeight); b.putInt("flp.fps",formatRate); }
    @Override public void onBackPressed() { up(); }
    private void up() { if (page==entry||page.parent==null) finish(); else go(page.parent,-1); }
    private void go(Page next,int direction) { page=next; draft=-1; formatWidth=formatHeight=formatRate=-1; render(direction); }
    private int dp(float n) { return Math.round(getResources().getDisplayMetrics().density*n); }
    private int color(int id) { return getResources().getColor(id); }
    private GradientDrawable fill(int id,float radius) {
        GradientDrawable d=new GradientDrawable(); d.setColor(color(id)); d.setCornerRadius(dp(radius)); return d;
    }
    private RippleDrawable touch(Drawable bg) { return new RippleDrawable(ColorStateList.valueOf(color(R.color.fl_focus)),bg,bg==null?fill(R.color.fl_surface,0):null); }
    private LinearLayout column() { LinearLayout box=new LinearLayout(this); box.setOrientation(LinearLayout.VERTICAL); return box; }
    private LinearLayout.LayoutParams lp(int w,int h) { return new LinearLayout.LayoutParams(w,h); }
    private TextView text(CharSequence value,float size,int ink,boolean bold) {
        TextView t=new TextView(this); t.setText(value); t.setTextSize(size); t.setTextColor(color(ink));
        t.setLetterSpacing(0); t.setTypeface(Typeface.create(bold?"sans-serif-medium":"sans-serif",Typeface.NORMAL)); return t;
    }
    private void header(TextView t) { if(Build.VERSION.SDK_INT>=28)t.setAccessibilityHeading(true); }
    private void pad(View v,int x,int y) { v.setPaddingRelative(dp(x),dp(y),dp(x),dp(y)); }
    private ImageView icon(int drawable,int tint) {
        ImageView i=new ImageView(this);i.setImageResource(drawable);i.setColorFilter(color(tint));i.setScaleType(ImageView.ScaleType.FIT_CENTER);
        i.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO); return i;
    }
    private static String resolution(PreferenceConfiguration c) { return c.width+"x"+c.height; }
    private static String dimensions(int w,int h) { return w+" × "+h; }
    private static String rate(int fps) { return fps+" fps"; }
    private void render(int direction) {
        config=options.current(); root.removeAllViews(); group=null;
        LinearLayout nav=new LinearLayout(this); nav.setGravity(Gravity.CENTER_VERTICAL); nav.setPadding(0,dp(6),0,0);
        LinearLayout back=new LinearLayout(this); back.setId(R.id.flpBack); back.setGravity(Gravity.CENTER); back.setMinimumHeight(dp(48));
        back.setMinimumWidth(dp(48)); back.setBackground(touch(getDrawable(R.drawable.fl_glass_nav))); back.setFocusable(true);
        String parent=getString(page==entry&&entry!=Page.HOME?R.string.flp_advanced:page.parent==null?R.string.fl_devices:page.parent.title);
        back.setContentDescription(getString(R.string.fl_back)+"，"+parent);back.setOnClickListener(v->up());
        if(Build.VERSION.SDK_INT>=26) back.setTooltipText(back.getContentDescription());
        back.addView(icon(R.drawable.fl_ic_back,R.color.fl_text),lp(dp(20),dp(20)));nav.addView(back,lp(dp(48),dp(48)));
        TextView context=text(parent,15,R.color.fl_muted,false);context.setPaddingRelative(dp(10),0,0,0);
        nav.addView(context,new LinearLayout.LayoutParams(0,WRAP,1));root.addView(nav,lp(MATCH,WRAP));
        ScrollView scroll=new ScrollView(this);scroll.setClipToPadding(false);
        root.addView(scroll,new LinearLayout.LayoutParams(MATCH,0,1));
        content=column(); content.setPadding(0,dp(18),0,dp(32)); scroll.addView(content);
        TextView title=new TextView(this);title.setTextAppearance(this,R.style.FlTitle);
        title.setText(page.title);header(title);content.addView(title,lp(MATCH,WRAP));
        setTitle(page.title);if(Build.VERSION.SDK_INT>=28) content.setAccessibilityPaneTitle(getString(page.title));
        switch(page) {
            case HOME:
                section(R.string.flp_session);
                row(R.id.flpVideo,R.drawable.fl_monitor,R.string.flp_video,FarLoomVideoMode.nameOf(config.width,config.height)+" · "+rate(config.fps),()->go(Page.VIDEO,1));
                row(R.id.flpInput,R.drawable.fl_ic_keyboard,R.string.flp_input,getString(config.touchscreenTrackpad?R.string.fl_mode_trackpad:R.string.fl_mode_direct),()->go(Page.INPUT,1));
                section(0);row(R.id.flpAdvanced,R.drawable.fl_ic_settings,R.string.flp_advanced,null,()->startActivity(new Intent(this,StreamSettings.class)));
                row(R.id.fluOpen,0,R.string.flu_title,null,()->FarLoomUpdateActivity.open(this));
                break;
            case VIDEO:
                section(0);
                row(R.id.flpResolution,0,R.string.flp_resolution,FarLoomVideoMode.nameOf(config.width,config.height),()->go(Page.RESOLUTION,1));
                row(R.id.flpFps,0,R.string.flp_fps,rate(config.fps),()->go(Page.FPS,1));
                row(R.id.flpBitrate,0,R.string.flp_bitrate,mbps(config.bitrate)+" Mbps",()->go(Page.BITRATE,1));
                section(R.string.flp_diagnostics);stats();footer(R.string.flp_next);break;
            case INPUT:
                section(0);
                choice(getString(R.string.fl_mode_trackpad),getString(R.string.fl_mode_trackpad_detail),config.touchscreenTrackpad,()->setInput(true));
                choice(getString(R.string.fl_mode_direct),getString(R.string.fl_mode_direct_detail),!config.touchscreenTrackpad,()->setInput(false));break;
            case RESOLUTION:
                section(0);formats();footer(R.string.flp_fit_desktop);footer(R.string.flp_next);break;
            case FPS:
                section(0);formats();footer(R.string.flp_next);break;
            case BITRATE:
                section(0);bitrate();break;
        }
        FarLoomMotion.controls(root);
        if(rendered)FarLoomMotion.enter(content,direction,14,false);
        rendered=true;
    }
    private void section(int title) {
        if (title!=0) { TextView s=text(getString(title),13,R.color.fl_muted,true);header(s);s.setPaddingRelative(dp(4),dp(22),0,dp(8));content.addView(s); }
        group=column();group.setBackgroundResource(R.drawable.fl_group);group.setClipToOutline(true);
        LinearLayout.LayoutParams p=lp(MATCH,WRAP);if(title==0)p.topMargin=dp(18);content.addView(group,p);
    }
    private void rule(int inset) {
        if(group.getChildCount()==0)return;
        View rule=new View(this);rule.setBackgroundColor(color(R.color.fl_line));LinearLayout.LayoutParams p=lp(MATCH,1);p.setMarginStart(dp(inset));group.addView(rule,p);
    }
    private LinearLayout line(int inset,Runnable click) {
        rule(inset);LinearLayout line=new LinearLayout(this);line.setGravity(Gravity.CENTER_VERTICAL);line.setMinimumHeight(dp(56));pad(line,16,8);
        if(click!=null){ line.setBackground(touch(null));line.setFocusable(true);line.setOnClickListener(v->click.run()); }
        group.addView(line,lp(MATCH,WRAP));return line;
    }
    private void row(int id,int image,int title,String value,Runnable action) {
        LinearLayout line=line(image==0?16:60,action);line.setId(id);
        if (image!=0){ ImageView i=icon(image,R.color.fl_instrument_ink);pad(i,6,6);i.setBackground(fill(R.color.fl_icon_bg,9));
            LinearLayout.LayoutParams p=lp(dp(31),dp(31));p.setMarginEnd(dp(12));line.addView(i,p); }
        TextView name=text(getString(title),16,R.color.fl_text,false);line.addView(name,new LinearLayout.LayoutParams(0,WRAP,1));
        if(value!=null){TextView v=text(value,14,R.color.fl_muted,false);v.setMaxWidth(dp(144));v.setGravity(Gravity.END);v.setPaddingRelative(dp(6),0,dp(6),0);line.addView(v,lp(WRAP,WRAP));}
        ImageView next=icon(R.drawable.flp_chevron,R.color.fl_muted);line.addView(next,lp(dp(15),dp(15)));
        line.setContentDescription(getString(title)+(value==null?"":"，"+value));
    }
    private void choice(String title,String detail,boolean checked,Runnable action) {
        choice(title,detail,checked,true,action);
    }
    private Consumer<Boolean> choice(String title,String detail,boolean checked,boolean enabled,Runnable action) {
        LinearLayout line=line(16,action);LinearLayout labels=column();labels.addView(text(title,17,R.color.fl_text,false));
        if (detail!=null){ TextView d=text(detail,13,R.color.fl_muted,false);d.setPadding(0,dp(4),0,0);labels.addView(d); }
        line.addView(labels,new LinearLayout.LayoutParams(0,WRAP,1));
        ImageView mark=icon(R.drawable.flp_check,R.color.fl_accent);line.addView(mark,lp(dp(22),dp(22)));
        Consumer<Boolean> select=selected->{
            mark.setVisibility(selected?View.VISIBLE:View.INVISIBLE);
            line.setBackground(touch(selected?fill(R.color.fl_selected,0):null));
            line.setContentDescription(title+(detail==null?"":"，"+detail)+(selected?"，"+getString(R.string.flp_selected):""));
            line.setSelected(selected);
        };
        select.accept(checked);
        line.setEnabled(enabled);line.setAlpha(enabled?1f:.45f);
        return select;
    }
    private void footer(int id) {footer(getString(id));}
    private void footer(String value) {TextView t=text(value,13,R.color.fl_muted,false);t.setPaddingRelative(dp(4),dp(9),0,0);content.addView(t);}
    private void setInput(boolean value){PreferenceConfiguration.saveTouchscreenTrackpad(this,value);up();}
    private void formats() {
        if(formatWidth<0) {formatWidth=config.width;formatHeight=config.height;formatRate=config.fps;}
        final Display display=getWindowManager().getDefaultDisplay();
        if(page==Page.RESOLUTION) {
            for(FarLoomVideoMode mode:FarLoomVideoMode.values()) {
                final int w=mode.width,h=mode.height;
                boolean selected=w==formatWidth&&h==formatHeight;
                boolean enabled=options.resolutionChoice(display,w,h,formatRate,config.videoFormat,config.enableHdr,selected)
                        !=FarLoomResolutionChoice.UNAVAILABLE;
                choice(mode.title,dimensions(w,h)+(enabled?"":" · "+getString(R.string.flp_resolution_unavailable)),selected,enabled,
                        ()->{formatWidth=w;formatHeight=h;render(0);});
            }
        } else {
            for(int fps:FarLoomVideoMode.rates()) {
                boolean selected=formatRate==fps;
                boolean enabled=selected||options.offersRate(display,fps,config.unlockFps);
                choice(rate(fps),enabled?null:getString(R.string.flp_rate_unavailable),selected,enabled,
                        ()->{formatRate=fps;render(0);});
            }
        }
        if(FarLoomVideoMode.match(formatWidth,formatHeight)==null) {
            footer(getString(R.string.flp_saved_value,dimensions(config.width,config.height)));
            footer(R.string.fls_resolution_selection_required);
            if(page==Page.FPS) {
                section(0);row(R.id.flpResolution,0,R.string.flp_resolution,null,()->go(Page.RESOLUTION,1));
            }
        }
        LinearLayout actions=column();actions.setBackgroundResource(R.drawable.fl_glass_nav);pad(actions,8,6);
        TextView summary=text(dimensions(formatWidth,formatHeight)+" · "+rate(formatRate)+" · "+mbps(config.bitrate)+" Mbps",14,R.color.fl_muted,false);
        summary.setGravity(Gravity.CENTER);summary.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        actions.addView(summary,lp(MATCH,WRAP));
        Button apply=new Button(this,null,0,R.style.FlPrimary);apply.setId(R.id.flpSave);apply.setText(R.string.flp_save);
        apply.setEnabled(FarLoomVideoMode.match(formatWidth,formatHeight)!=null);
        apply.setOnClickListener(view->{
            if(options.resolutionChoice(display,formatWidth,formatHeight,formatRate,config.videoFormat,config.enableHdr,false)
                    ==FarLoomResolutionChoice.UNAVAILABLE) {
                Toast.makeText(this,R.string.fls_resolution_device,Toast.LENGTH_LONG).show();return;
            }
            options.setFormat(formatWidth+"x"+formatHeight,formatRate);up();
        });
        actions.addView(apply,lp(MATCH,WRAP));root.addView(actions,lp(MATCH,WRAP));
    }
    private void stats() {
        rule(16);Switch toggle=new Switch(this);toggle.setId(R.id.flpStats);toggle.setText(R.string.flp_stats);toggle.setTextSize(16);toggle.setTextColor(color(R.color.fl_text));
        pad(toggle,16,8);toggle.setMinHeight(dp(56));toggle.setChecked(config.enablePerfOverlay);toggle.setOnCheckedChangeListener((v,b)->options.setStats(b));group.addView(toggle,lp(MATCH,WRAP));
    }
    private void bitrate() {
        if(draft<0)draft=config.bitrate;
        TextView summary=text(getString(R.string.flp_bitrate_selection,mbps(draft)),14,R.color.fl_muted,false);
        summary.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        Map<Integer,Consumer<Boolean>> selection=new HashMap<>();
        for(int kbps:FarLoomVideoMode.bitrates()) {
            selection.put(kbps,choice(mbps(kbps)+" Mbps",null,draft==kbps,true,()->{
                if(draft==kbps)return;
                Consumer<Boolean> previous=selection.get(draft);
                if(previous!=null)previous.accept(false);
                draft=kbps;
                selection.get(kbps).accept(true);
                summary.setText(getString(R.string.flp_bitrate_selection,mbps(draft)));
            }));
        }
        footer(R.string.flp_next);
        LinearLayout actions=column();
        actions.setBackgroundResource(R.drawable.fl_glass_nav);
        pad(actions,8,6);
        summary.setGravity(Gravity.CENTER);
        actions.addView(summary,lp(MATCH,WRAP));
        Button apply=new Button(this,null,0,R.style.FlPrimary);
        apply.setId(R.id.flpSave);apply.setText(R.string.flp_save);
        apply.setOnClickListener(b->{options.setBitrate(draft);up();});
        LinearLayout.LayoutParams button=lp(MATCH,WRAP);
        button.topMargin=dp(4);
        actions.addView(apply,button);
        LinearLayout.LayoutParams dock=lp(MATCH,WRAP);
        dock.bottomMargin=dp(10);
        root.addView(actions,dock);
    }
}
