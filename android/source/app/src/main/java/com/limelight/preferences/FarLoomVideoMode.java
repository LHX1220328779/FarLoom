package com.limelight.preferences;

/** Resolution, frame rate and bitrate are independent requests in every video picker. */
public enum FarLoomVideoMode {
    FULL_HD("1080P", 1920, 1080),
    QHD("2K", 2560, 1440),
    UHD("4K", 3840, 2160);

    public final String title;
    public final int width, height;
    private static final int[] RATES = {30, 60, 90, 120};
    private static final int[] BITRATES = {4000, 6000, 10000, 15000, 20000, 30000, 40000, 60000, 80000};

    FarLoomVideoMode(String title, int width, int height) {
        this.title = title;
        this.width = width;
        this.height = height;
    }

    public static FarLoomVideoMode match(int width, int height) {
        for (FarLoomVideoMode mode : values()) {
            if (mode.width == width && mode.height == height) return mode;
        }
        return null;
    }

    public static String nameOf(int width, int height) {
        FarLoomVideoMode mode = match(width, height);
        return mode == null ? width + " × " + height : mode.title;
    }

    public static void requireSupported(int width, int height) {
        if (match(width, height) == null) throw new IllegalArgumentException(
                "此分辨率不再支持。请在画质设置选择 1080P、2K 或 4K，确认应用后重新连接。");
    }

    public static int[] rates() { return RATES.clone(); }
    public static int[] bitrates() { return BITRATES.clone(); }

    public void select(FarLoomStreamDraft draft) {
        draft.width = width;
        draft.height = height;
    }
}
