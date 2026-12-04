package com.limelight.nvstream;

import java.util.ArrayList;
import java.util.List;

/** Records calls that would cross JNI. It opens no sockets and does not emulate a host. */
public final class NvConnection {
    public record Touch(byte type, int id, float x, float y, float pressure) {}
    public final List<String> events = new ArrayList<>();
    public final List<Touch> touches = new ArrayList<>();
    public int touchResult;
    public int sendTouchEvent(byte type, int id, float x, float y, float pressure,
                              float major, float minor, short rotation) {
        touches.add(new Touch(type, id, x, y, pressure));
        return touchResult;
    }
    public void sendMouseButtonDown(byte b) { events.add("down:" + b); }
    public void sendMouseButtonUp(byte b) { events.add("up:" + b); }
    public void sendMousePosition(short x, short y, short w, short h) { events.add("pos:" + x + "," + y); }
    public void sendMouseMove(short x, short y) { events.add("rel:" + x + "," + y); }
    public void sendMouseMoveAsMousePosition(short x, short y, short w, short h) { events.add("absrel:" + x + "," + y); }
    public void sendMouseHighResScroll(short amount) { events.add("scroll:" + amount); }
}
