import android.os.Handler;
import android.view.View;

import com.limelight.binding.input.touch.NativeTouchContext;
import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.input.MouseButtonPacket;
import com.limelight.nvstream.jni.MoonBridge;

import java.util.List;

/** Exercises real direct-touch routing against a recording connection, without JNI or a host. */
public final class FarLoomNativeTouchTest {
    private static int checks;

    private static void check(boolean result, String message) {
        checks++;
        if (!result) throw new AssertionError(message);
    }

    private static List<Byte> types(NvConnection connection) {
        return connection.touches.stream().map(NvConnection.Touch::type).toList();
    }

    public static void main(String[] args) {
        NvConnection connection = new NvConnection();
        NativeTouchContext touch = new NativeTouchContext(connection, 0, new View());
        touch.setPointerCount(1);
        touch.touchDownEvent(640, 360, 1000, true);
        check(types(connection).equals(List.of((byte) 1)), "finger down reaches host immediately");
        check(connection.touches.get(0).x() == .5f && connection.touches.get(0).y() == .5f,
                "direct coordinates use video dimensions");
        Handler.advance(700);
        check(connection.events.isEmpty() && connection.touches.size() == 1,
                "native long hold does not start mouse click or right-click timers");
        touch.touchMoveEvent(640, 180, 1700);
        touch.touchUpEvent(640, 180, 1800);
        touch.setPointerCount(0);
        Handler.advance(700);
        check(types(connection).equals(List.of((byte) 1, (byte) 3, (byte) 2)),
                "single-finger swipe sends touchscreen down/move/up");
        check(connection.events.isEmpty(), "native swipe never becomes mouse drag or wheel input");
        check(connection.touches.get(2).pressure() == 0, "release ends contact pressure");
        touch.cancelTouch();
        check(connection.touches.size() == 3, "finished native contact is not released twice");

        connection.touches.clear();
        touch.touchDownEvent(1, 1, 2000, true);
        touch.touchMoveEvent(-40, 900, 2020);
        check(connection.touches.get(1).x() == 0f && connection.touches.get(1).y() == 1f,
                "an admitted finger remains within normalized video coordinates");
        touch.setPointerCount(2);
        touch.touchMoveEvent(300, 300, 2040);
        touch.touchUpEvent(300, 300, 2060);
        touch.cancelTouch();
        check(types(connection).equals(List.of((byte) 1, (byte) 3, (byte) 4)),
                "second-finger local gesture cancels native contact exactly once");
        check(touch.isCancelled(), "cancelled finger cannot reenter without a fresh down");
        touch.touchDownEvent(400, 200, 2100, true);
        touch.cancelTouch();
        check(types(connection).equals(List.of((byte) 1, (byte) 3, (byte) 4, (byte) 1, (byte) 4)),
                "fresh down works after cancellation and focus loss cancels it");

        connection.touches.clear();
        touch.touchDownEvent(20, 20, 3000, true);
        touch.setPrimaryButton(MouseButtonPacket.BUTTON_RIGHT);
        check(types(connection).equals(List.of((byte) 1, (byte) 4)),
                "switching to explicit right button cancels any native finger");
        touch.touchDownEvent(200, 100, 3200, true);
        Handler.advance(300);
        touch.touchMoveEvent(260, 180, 3330);
        touch.touchUpEvent(260, 180, 3400);
        check(connection.events.equals(List.of("pos:200,100", "down:3", "pos:260,180", "up:3")),
                "explicit right modifier still produces right press, drag and release");
        check(connection.touches.size() == 2, "right modifier does not inject a native left touch");
        touch.setPrimaryButton(MouseButtonPacket.BUTTON_LEFT);
        touch.touchDownEvent(100, 100, 3500, true);
        touch.touchUpEvent(100, 100, 3550);
        check(types(connection).equals(List.of((byte) 1, (byte) 4, (byte) 1, (byte) 2)),
                "returning to ordinary direct touch restores native touch");

        connection = new NvConnection();
        connection.touchResult = MoonBridge.LI_ERR_UNSUPPORTED;
        touch = new NativeTouchContext(connection, 0, new View());
        touch.touchDownEvent(300, 200, 4000, true);
        touch.touchUpEvent(300, 200, 4050);
        Handler.advance(69);
        check(connection.events.equals(List.of("pos:300,200", "down:1")),
                "synthetic click remains pressed before the 70 ms lower bound");
        Handler.advance(30);
        check(connection.events.equals(List.of("pos:300,200", "down:1", "up:1")),
                "compatibility tap releases by the 99 ms upper bound");
        touch.touchDownEvent(500, 400, 4400, true);
        Handler.advance(300);
        touch.cancelTouch();
        check(connection.touches.size() == 1, "unsupported capability is not probed on every touch");
        check(connection.events.get(connection.events.size() - 1).equals("up:1"),
                "compatibility-mode cancellation releases mouse button");

        connection.events.clear();
        touch.touchDownEvent(300, 200, 4500, true);
        touch.touchMoveEvent(304, 204, 4510);
        Handler.advance(300);
        touch.setPointerCount(2);
        touch.touchUpEvent(304, 204, 4800);
        check(connection.events.equals(List.of("pos:300,200", "down:1", "up:1")),
                "motion at half slop still permits a hold, and a second finger releases it");

        connection.events.clear();
        touch.touchDownEvent(300, 200, 5000, true);
        touch.touchMoveEvent(305, 200, 5010);
        Handler.advance(300);
        touch.touchUpEvent(300, 200, 5300);
        check(connection.events.isEmpty(), "motion past half slop cancels a hold and 300 ms is outside click time");
        touch.touchDownEvent(300, 200, 5400, true);
        touch.touchMoveEvent(305, 200, 5410);
        touch.touchUpEvent(308, 208, 5699);
        Handler.advance(99);
        check(connection.events.equals(List.of("pos:300,200", "down:1", "up:1")),
                "release at full per-axis slop within 300 ms clicks the original anchor");

        connection.events.clear();
        touch.touchDownEvent(300, 200, 5800, true);
        touch.touchUpEvent(309, 200, 5850);
        Handler.advance(300);
        check(connection.events.isEmpty(), "release outside the touch slop cannot click");

        connection = new NvConnection();
        connection.touchResult = -2;
        touch = new NativeTouchContext(connection, 0, new View());
        touch.touchDownEvent(200, 200, 5000, true);
        Handler.advance(700);
        touch.touchUpEvent(200, 200, 5800);
        check(connection.events.isEmpty(), "transient send error does not duplicate touch as a mouse click");
        connection.touchResult = 0;
        touch.touchDownEvent(600, 300, 6000, true);
        touch.touchDownEvent(700, 400, 6100, true);
        touch.cancelTouch();
        check(types(connection).equals(List.of((byte) 1, (byte) 2, (byte) 1, (byte) 4, (byte) 1, (byte) 4)),
                "a fresh finger closes stale contact before reuse and capability can recover");
        System.out.println("FarLoom native-touch routing checks passed: " + checks);
    }
}
