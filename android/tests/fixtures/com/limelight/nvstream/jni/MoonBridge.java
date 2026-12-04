package com.limelight.nvstream.jni;

/** Protocol constants only; JVM input tests never load JNI. */
public final class MoonBridge {
    public static final int LI_ERR_UNSUPPORTED = -5501;
    public static final byte LI_TOUCH_EVENT_DOWN = 0x01;
    public static final byte LI_TOUCH_EVENT_UP = 0x02;
    public static final byte LI_TOUCH_EVENT_MOVE = 0x03;
    public static final byte LI_TOUCH_EVENT_CANCEL = 0x04;
    public static final short LI_ROT_UNKNOWN = (short) 0xFFFF;
}
