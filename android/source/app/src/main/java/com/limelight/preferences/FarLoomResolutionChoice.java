package com.limelight.preferences;

public enum FarLoomResolutionChoice {
    DISPLAY, ABOVE_DISPLAY, UNAVAILABLE;

    interface DecoderSupport {
        boolean supports(PreferenceConfiguration.FormatOption format, boolean hdr, int width, int height, int fps);
    }

    static FarLoomResolutionChoice classify(boolean fitsDisplay, boolean selected, PreferenceConfiguration.FormatOption format,
                                           boolean hdr, int width, int height, int fps, DecoderSupport decoder) {
        if (fitsDisplay) return DISPLAY;
        if (selected) return ABOVE_DISPLAY;
        try {
            return decoder.supports(format, hdr, width, height, fps) ? ABOVE_DISPLAY : UNAVAILABLE;
        } catch (RuntimeException unavailable) {
            return UNAVAILABLE;
        }
    }
}
