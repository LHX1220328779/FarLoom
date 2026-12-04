package com.limelight.grid;

import android.content.Context;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ImageView;
import android.widget.ProgressBar;
import android.widget.TextView;

import com.limelight.PcView;
import com.limelight.R;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.PairingManager;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.ui.FarLoomDeviceAction;
import com.limelight.ui.FarLoomDeviceAction.Group;
import com.limelight.ui.FarLoomHistory;
import com.limelight.ui.FarLoomMotion;
import com.limelight.ui.FarLoomRecent;

import java.util.ArrayList;
import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.Objects;

public class PcGridAdapter extends GenericGridAdapter<PcView.ComputerObject> {
    public interface QuickAction { void run(ComputerDetails host); }
    private final QuickAction quick;
    private final ArrayList<Object> rows = new ArrayList<>();
    private final IdentityHashMap<PcView.ComputerObject, Long> deviceIds = new IdentityHashMap<>();
    private long nextId = 1;
    private String recentUuid;

    public PcGridAdapter(Context context, PreferenceConfiguration prefs, QuickAction quick) {
        super(context, getLayoutIdForPreferences(prefs));
        this.quick = quick;
    }

    private static int getLayoutIdForPreferences(PreferenceConfiguration prefs) {
        return R.layout.fl_device_row;
    }

    public void updateLayoutWithPreferences(Context context, PreferenceConfiguration prefs) {
        // This will trigger the view to reload with the new layout
        setLayoutId(getLayoutIdForPreferences(prefs));
    }

    public void updateComputer(ComputerDetails host) {
        for (PcView.ComputerObject computer : itemList) {
            if (host.uuid.equals(computer.details.uuid)) {
                computer.details = host;
                rebuildRows();
                return;
            }
        }
        PcView.ComputerObject computer = new PcView.ComputerObject(host);
        deviceIds.put(computer, nextId++);
        itemList.add(computer);
        rebuildRows();
    }

    public void setRecentUuid(String uuid) {
        if (Objects.equals(recentUuid, uuid)) return;
        recentUuid = uuid;
        rebuildRows();
    }

    public void rebuildRows() {
        Collections.sort(itemList, (a, b) -> {
            int recentOrder = Boolean.compare(FarLoomRecent.isCurrent(recentUuid, b.details.uuid), FarLoomRecent.isCurrent(recentUuid, a.details.uuid));
            return recentOrder != 0 ? recentOrder : displayName(a.details).compareToIgnoreCase(displayName(b.details));
        });
        rows.clear();
        for (Group group : Group.values()) {
            boolean first = true;
            for (PcView.ComputerObject computer : itemList) {
                if (action(computer.details).group() != group) continue;
                if (first) rows.add(group);
                rows.add(computer);
                first = false;
            }
        }
        notifyDataSetChanged();
    }

    private String displayName(ComputerDetails host) {
        return FarLoomHistory.displayName(context, host.uuid, host.name);
    }

    public void removeComputer(String uuid) {
        for (int i = 0; i < itemList.size(); i++) {
            if (uuid.equals(itemList.get(i).details.uuid)) {
                deviceIds.remove(itemList.remove(i));
                rebuildRows();
                return;
            }
        }
    }

    @Override
    public void clear() {
        super.clear();
        deviceIds.clear();
        rebuildRows();
    }

    @Override public int getCount() { return rows.size(); }
    @Override public Object getItem(int position) { return rows.get(position); }
    @Override public int getViewTypeCount() { return 2; }
    @Override public int getItemViewType(int position) { return getItem(position) instanceof Group ? 1 : 0; }
    @Override public boolean areAllItemsEnabled() { return false; }
    @Override public boolean isEnabled(int position) { return getItemViewType(position) == 0; }
    @Override public boolean hasStableIds() { return true; }

    @Override
    public long getItemId(int position) {
        Object item = getItem(position);
        return item instanceof Group ? -1L - ((Group)item).ordinal() : deviceIds.get(item);
    }

    @Override
    public View getView(int position, View convertView, ViewGroup parent) {
        Object item = getItem(position);
        if (!(item instanceof Group)) return getItemView((PcView.ComputerObject)item, convertView, parent);
        TextView header = convertView == null ? (TextView) LayoutInflater.from(context)
                .inflate(R.layout.fl_device_group_header, parent, false) : (TextView)convertView;
        switch ((Group)item) {
            case ONLINE: header.setText(R.string.fl_group_online); break;
            case OFFLINE: header.setText(R.string.fl_group_offline); break;
            default: header.setText(R.string.fl_group_checking); break;
        }
        return header;
    }

    public static FarLoomDeviceAction action(ComputerDetails host) {
        if (host == null) return FarLoomDeviceAction.CHECKING;
        Boolean up = host.state == ComputerDetails.State.UNKNOWN ? null : host.state == ComputerDetails.State.ONLINE;
        return FarLoomDeviceAction.choose(up, host.pairState == PairingManager.PairState.PAIRED,
                host.runningGameId, host.macAddress != null);
    }

    public static int status(FarLoomDeviceAction action) {
        switch (action) {
            case START: return R.string.fl_ready;
            case RESUME: return R.string.fl_busy;
            case PAIR: return R.string.fl_new_host;
            case CHECKING: return R.string.fl_checking;
            default: return R.string.fl_offline;
        }
    }

    public static int primaryLabel(FarLoomDeviceAction action) {
        switch (action) {
            case START: return R.string.fl_start;
            case RESUME: return R.string.fl_resume;
            case PAIR: return R.string.fl_pair;
            case WAKE: return R.string.fl_wake;
            default: return status(action);
        }
    }

    public static int stateColor(FarLoomDeviceAction action) {
        switch (action) {
            case START: return R.color.fl_good;
            case RESUME: case PAIR: return R.color.fl_caution;
            default: return R.color.fl_muted;
        }
    }

    @Override
    public void populateView(View parentView, ImageView imgView, ProgressBar prgView, TextView txtView, ImageView overlayView, PcView.ComputerObject obj) {
        // Long press and keyboard actions use the host actually bound to this recycled row.
        parentView.setTag(R.id.flDeviceRow, obj.details);
        FarLoomDeviceAction action = action(obj.details);
        int status = status(action);
        imgView.setAlpha(obj.details.state == ComputerDetails.State.ONLINE ? 1f : 0.5f);
        prgView.setVisibility(obj.details.state == ComputerDetails.State.UNKNOWN ? View.VISIBLE : View.GONE);
        String name = displayName(obj.details);
        txtView.setText(name);
        TextView state = parentView.findViewById(R.id.flDeviceState);
        state.setText(status);
        state.setTextColor(context.getResources().getColor(stateColor(action)));
        parentView.findViewById(R.id.flDeviceRecent).setVisibility(FarLoomRecent.isCurrent(recentUuid, obj.details.uuid) ? View.VISIBLE : View.GONE);
        TextView button = parentView.findViewById(R.id.flRowQuick);
        button.setVisibility(action == FarLoomDeviceAction.START || action == FarLoomDeviceAction.RESUME ||
                action == FarLoomDeviceAction.PAIR ? View.VISIBLE : View.GONE);
        button.setText(primaryLabel(action));
        button.setContentDescription(context.getString(R.string.fl_speak_host, name, button.getText()));
        button.setOnClickListener(v -> quick.run(obj.details));
        FarLoomMotion.controls(parentView);
    }
}
