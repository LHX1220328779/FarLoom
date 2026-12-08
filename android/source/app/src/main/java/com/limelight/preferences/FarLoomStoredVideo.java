package com.limelight.preferences;

/** Read historical video selections without rewriting preferences or choosing a replacement. */
public final class FarLoomStoredVideo {
    public final int width, height, fps;
    private FarLoomStoredVideo(int width, int height, int fps) {
        this.width = width; this.height = height; this.fps = fps;
    }

    public static int[] parseResolution(String value) {
        if (value == null) return new int[]{0, 0};
        switch (value.toLowerCase(java.util.Locale.ROOT)) {
            // These aliases are read-only migration inputs, never offered stream modes.
            case "360p": return new int[]{640, 360};
            case "480p": return new int[]{854, 480};
            case "720p": return new int[]{1280, 720};
            case "1080p": return new int[]{1920, 1080};
            case "1440p": return new int[]{2560, 1440};
            case "4k": return new int[]{3840, 2160};
            default:
                if (!value.matches("[0-9]{1,5}x[0-9]{1,5}")) return new int[]{0, 0};
                String[] parts = value.split("x");
                return new int[]{Integer.parseInt(parts[0]), Integer.parseInt(parts[1])};
        }
    }

    public static FarLoomStoredVideo read(String legacy, String resolution, String rate) {
        if (legacy != null) {
            for (String suffix : new String[]{"30", "60"}) {
                if (legacy.endsWith(suffix)) {
                    int[] size = parseResolution(legacy.substring(0, legacy.length() - suffix.length()));
                    return new FarLoomStoredVideo(size[0], size[1], Integer.parseInt(suffix));
                }
            }
            return new FarLoomStoredVideo(0, 0, 60);
        }
        int[] size = parseResolution(resolution);
        int fps;
        try { fps = Integer.parseInt(rate); } catch (RuntimeException invalid) { fps = 0; }
        return new FarLoomStoredVideo(size[0], size[1], fps);
    }
}
