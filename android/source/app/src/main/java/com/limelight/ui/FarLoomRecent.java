package com.limelight.ui;

import android.content.Context;

public final class FarLoomRecent {
    private FarLoomRecent() {}

    public static String read(Context context) { return FarLoomHistory.latestUuid(context); }

    @Deprecated public static void recordStarted(Context context, String uuid) {
        FarLoomHistory.recordStarted(context, uuid);
    }

    public static String beginConnection(Context context, String uuid) {
        return FarLoomHistory.beginConnection(context, uuid);
    }

    public static boolean recordStarted(Context context, String uuid, String epoch) {
        return FarLoomHistory.recordStarted(context, uuid, epoch);
    }

    public static String hostAdded(Context context, String uuid) {
        return FarLoomHistory.hostAdded(context, uuid);
    }

    public static boolean isRemoved(Context context, String uuid) {
        return FarLoomHistory.isRemoved(context, uuid);
    }

    public static boolean isCurrentConnection(Context context, String uuid, String epoch) {
        return FarLoomHistory.isCurrentConnection(context, uuid, epoch);
    }

    public static void forget(Context context, String uuid) {
        FarLoomHistory.forgetHost(context, uuid);
    }

    public static boolean isCurrent(String recorded, String uuid) {
        return recorded != null && !recorded.isEmpty() && recorded.equalsIgnoreCase(uuid);
    }
}
