package com.limelight.nvstream;

import com.limelight.nvstream.http.NvApp;

/** Resolve user intent against host-provided IDs, never against list position or a guessed ID. */
public final class FarLoomLaunch {
    private FarLoomLaunch() {}

    public enum Action { START, RESUME, REPLACE_CONFIRMED, STATE_CHANGED }

    public static boolean mayQuit(int liveId, int confirmedId) {
        return liveId != 0 && liveId == confirmedId;
    }

    public static NvApp findDesktop(Iterable<NvApp> apps) {
        NvApp desktop = null;
        for (NvApp app : apps) {
            if (app.getAppId() == 0 || app.getAppName() == null) continue;
            String title = app.getAppName().trim();
            if (!"Desktop".equalsIgnoreCase(title) && !"桌面".equals(title)) continue;
            if (desktop != null && desktop.getAppId() != app.getAppId()) return null;
            desktop = app;
        }
        return desktop;
    }

    public static Action decide(int liveId, int targetId, boolean resumeOnly, int confirmedQuitId) {
        if (targetId == 0) return Action.STATE_CHANGED;
        if (liveId == targetId) return Action.RESUME;
        if (resumeOnly) return Action.STATE_CHANGED;
        if (liveId == 0) return Action.START;
        return mayQuit(liveId, confirmedQuitId) ? Action.REPLACE_CONFIRMED : Action.STATE_CHANGED;
    }
}
