package com.limelight.ui;

/** Actions the local host state actually supports. A null reachability is still being probed. */
public enum FarLoomDeviceAction {
    CHECKING, OFFLINE, WAKE, PAIR, START, RESUME;

    public enum Group { ONLINE, OFFLINE, CHECKING }

    public Group group() {
        switch (this) {
            case CHECKING: return Group.CHECKING;
            case WAKE: case OFFLINE: return Group.OFFLINE;
            default: return Group.ONLINE;
        }
    }

    public static FarLoomDeviceAction choose(Boolean reachable, boolean paired, int runningId, boolean wakeable) {
        if (reachable == null) return CHECKING;
        if (!reachable) return wakeable ? WAKE : OFFLINE;
        if (!paired) return PAIR;
        return runningId == 0 ? START : RESUME;
    }
}
