package com.limelight.nvstream;

/** Preflight capability checks. Missing declarations remain unknown; RTSP must enforce the request. */
public final class FarLoomVideoContract {
    public static boolean matchesRequestedSize(int requestedWidth, int requestedHeight, int width, int height) {
        return com.limelight.preferences.FarLoomVideoMode.match(requestedWidth, requestedHeight) != null
                && width == requestedWidth && height == requestedHeight;
    }
    public static int visibleExtent(int coded, int first, int last, int fallback) {
        if (coded <= 0) return fallback;
        if (first == -1 && last == -1) return coded;
        return first >= 0 && last >= first && last < coded ? last - first + 1 : fallback;
    }

    private FarLoomVideoContract() {}

    // Exact definitions from the pinned moonlight-common-c/src/Limelight.h.
    private static final int H264 = 0x000F, HEVC = 0x0F00, AV1 = 0xF000, TEN_BIT = 0xAA00;
    private static final int SERVER_H264 = 0x00000001 | 0x00040000;
    private static final int SERVER_HEVC = 0x00000100 | 0x00000200 | 0x00080000 | 0x00100000;
    private static final int SERVER_AV1 = 0x00010000 | 0x00020000 | 0x00200000 | 0x00400000;
    private static final int SERVER_HEVC_TEN = 0x00000200 | 0x00100000;
    private static final int SERVER_AV1_TEN = 0x00020000 | 0x00400000;

    public static boolean canNegotiate(int formats, int declaredModes, boolean known) {
        if (formats == 0) return false;
        if (!known) return true;
        return ((formats & H264) != 0 && (declaredModes & SERVER_H264) != 0)
                || ((formats & HEVC) != 0 && (declaredModes & SERVER_HEVC) != 0)
                || ((formats & AV1) != 0 && (declaredModes & SERVER_AV1) != 0);
    }

    public static boolean canUseHdr(int formats, int declaredModes, boolean known) {
        if ((formats & TEN_BIT) == 0 || !known) return true;
        return ((formats & HEVC & TEN_BIT) != 0 && (declaredModes & SERVER_HEVC_TEN) != 0)
                || ((formats & AV1 & TEN_BIT) != 0 && (declaredModes & SERVER_AV1_TEN) != 0);
    }
}
