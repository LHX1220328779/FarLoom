package com.limelight.preferences;

/** An uncommitted request. Navigating away never writes native stream preferences. */
public final class FarLoomStreamDraft {
    public int width, height, fps, bitrate;
    public String codec;

    public FarLoomStreamDraft(int width, int height, int fps, int bitrate, String codec) {
        this.width = width; this.height = height; this.fps = fps; this.bitrate = bitrate; this.codec = codec;
    }

    public void validate() {
        FarLoomVideoMode.requireSupported(width, height);
        if (width <= 0 || height <= 0 || width > 16384 || height > 16384 || fps <= 0 || fps > 1000
                || bitrate < 500 || bitrate > 150000 || !("auto".equals(codec) || "neverh265".equals(codec)
                || "forceh265".equals(codec) || "forceav1".equals(codec))) throw new IllegalArgumentException("stream request");
    }
}
