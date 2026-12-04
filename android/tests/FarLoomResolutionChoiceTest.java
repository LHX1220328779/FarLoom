package com.limelight.preferences;

import com.limelight.preferences.PreferenceConfiguration.FormatOption;

public final class FarLoomResolutionChoiceTest {
    public static void main(String[] args) {
        FarLoomResolutionChoice.DecoderSupport support = (format, hdr, width, height, fps) ->
                format == FormatOption.FORCE_HEVC && !hdr && width == 3840 && height == 2160 && fps == 60;
        check(FarLoomResolutionChoice.ABOVE_DISPLAY, false, false, FormatOption.FORCE_HEVC, false, 3840, 2160, 60, support);
        check(FarLoomResolutionChoice.UNAVAILABLE, false, false, FormatOption.FORCE_H264, false, 3840, 2160, 60, support);
        check(FarLoomResolutionChoice.UNAVAILABLE, false, false, FormatOption.FORCE_HEVC, false, 3840, 2160, 120, support);
        check(FarLoomResolutionChoice.UNAVAILABLE, false, false, FormatOption.FORCE_HEVC, true, 3840, 2160, 60, support);
        check(FarLoomResolutionChoice.UNAVAILABLE, false, false, FormatOption.FORCE_HEVC, false, 3840, 2304, 60, support);
        check(FarLoomResolutionChoice.UNAVAILABLE, false, false, FormatOption.AUTO, false, 2560, 1440, 60,
                (format, hdr, width, height, fps) -> { throw new IllegalArgumentException("broken codec metadata"); });

        FarLoomResolutionChoice.DecoderSupport neverQuery = (format, hdr, width, height, fps) -> {
            throw new AssertionError("Preserved entries must not query decoder metadata");
        };
        check(FarLoomResolutionChoice.DISPLAY, true, false, FormatOption.AUTO, false, 1920, 1080, 120, neverQuery);
        check(FarLoomResolutionChoice.ABOVE_DISPLAY, false, true, FormatOption.FORCE_H264, false, 3840, 2160, 120, neverQuery);
        System.out.println("FarLoom resolution-choice checks passed: 8");
    }

    private static void check(FarLoomResolutionChoice expected, boolean fitsDisplay, boolean selected, FormatOption format,
                              boolean hdr, int width, int height, int fps, FarLoomResolutionChoice.DecoderSupport decoder) {
        FarLoomResolutionChoice actual = FarLoomResolutionChoice.classify(fitsDisplay, selected, format, hdr, width, height, fps, decoder);
        if (actual != expected) throw new AssertionError("Expected " + expected + ", got " + actual + " for "
                + format + " " + width + "x" + height + "@" + fps + " HDR=" + hdr + " selected=" + selected);
    }
}
