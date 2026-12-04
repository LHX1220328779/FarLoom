import android.content.Context;
import android.content.SharedPreferences;
import android.os.Handler;
import android.view.View;
import com.limelight.binding.input.touch.*;
import com.limelight.nvstream.FarLoomLaunch;
import com.limelight.nvstream.NvConnection;
import com.limelight.nvstream.http.NvApp;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.ui.FarLoomGestures;
import com.limelight.ui.FarLoomDeviceAction;
import com.limelight.ui.FarLoomRecent;
import com.limelight.ui.FarLoomHistory;
import com.limelight.ui.FarLoomQuickApps;
import static com.limelight.ui.FarLoomDeviceAction.choose;
import java.util.List;
import java.util.Objects;
import java.util.HashMap;
import java.util.Map;
import java.util.ArrayList;
import java.util.Set;
import static com.limelight.nvstream.FarLoomLaunch.Action.*;

public final class FarLoomTest {
    private static int checks;
    private static void eq(String label, Object expected, Object actual) {
        if (!Objects.equals(expected, actual)) throw new AssertionError(label + ": " + actual + " != " + expected);
        checks++;
    }
    private static void events(String label, NvConnection conn, String... expected) {
        eq(label, List.of(expected), conn.events); conn.events.clear();
    }

    private static void launchPolicy() {
        NvApp app = new NvApp(" dEsKtOp ", 7137, true);
        NvApp zh = new NvApp("桌面", 568, false);
        eq("use host ID, not list order", app, FarLoomLaunch.findDesktop(List.of(new NvApp("Steam", 1, false), app)));
        eq("Chinese title", zh, FarLoomLaunch.findDesktop(List.of(zh)));
        eq("ambiguous alias", null, FarLoomLaunch.findDesktop(List.of(zh, app)));
        eq("no substring match", null, FarLoomLaunch.findDesktop(List.of(new NvApp("Desktop Game", 17, false))));
        eq("no bogus zero ID", null, FarLoomLaunch.findDesktop(List.of(new NvApp("Desktop", 0, false))));
        eq("empty list", null, FarLoomLaunch.findDesktop(List.of()));
        eq("idle: start explicit ID", START, FarLoomLaunch.decide(0, 7137, false, 0));
        eq("occupied: resume same ID", RESUME, FarLoomLaunch.decide(19, 19, true, 0));
        eq("just started: same desktop", RESUME, FarLoomLaunch.decide(7137, 7137, false, 0));
        eq("racing app: no implicit quit", STATE_CHANGED, FarLoomLaunch.decide(42, 7137, false, 0));
        eq("ended since tapped: do not relaunch", STATE_CHANGED, FarLoomLaunch.decide(0, 19, true, 0));
        eq("replaced since tapped: do not quit", STATE_CHANGED, FarLoomLaunch.decide(42, 19, true, 0));
        eq("specific confirmed switch", REPLACE_CONFIRMED, FarLoomLaunch.decide(42, 7, false, 42));
        eq("confirmation for wrong session", STATE_CHANGED, FarLoomLaunch.decide(45, 7, false, 42));
        eq("no zero target", STATE_CHANGED, FarLoomLaunch.decide(0, 0, false, 0));
        eq("quit confirmation is for a live app", true, FarLoomLaunch.mayQuit(42, 42));
        eq("quit confirmation cannot cancel a later app", false, FarLoomLaunch.mayQuit(45, 42));
        eq("idle is not permission to quit", false, FarLoomLaunch.mayQuit(0, 0));
    }

    private static void touch() {
        NvConnection conn = new NvConnection();
        View surface = new View();
        TouchContext rel = new RelativeTouchContext(conn, 0, 1280, 720, surface, new PreferenceConfiguration());
        rel.setPointerCount(1);
        rel.touchDownEvent(42, 53, 1000, true); rel.touchUpEvent(42, 53, 1010);
        events("trackpad tap begins", conn, "down:1");
        rel.cancelTouch(); rel.setPointerCount(0);
        events("switch flushes delayed trackpad up", conn, "up:1");

        TouchContext direct = new AbsoluteTouchContext(conn, 0, surface);
        direct.setPointerCount(1);
        direct.touchDownEvent(100, 90, 2000, true); Handler.advance(299);
        events("direct mode waits for movement or the hold threshold", conn);
        Handler.advance(1);
        events("direct hold positions before pressing the left button", conn, "pos:100,90", "down:1");
        direct.touchMoveEvent(140, 110, 2310);
        events("direct mode moves by position", conn, "pos:140,110");
        direct.cancelTouch(); Handler.advance(700);
        events("direct held button released without a delayed click", conn, "up:1");
        direct.cancelTouch(); events("second cancel is a no-op", conn);

        rel.setPointerCount(1); rel.touchDownEvent(10, 20, 3000, true);
        rel.touchMoveEvent(45, 70, 3010); rel.touchUpEvent(45, 70, 3020);
        events("trackpad moves by delta", conn, "rel:35,50");
        rel.touchDownEvent(9, 18, 3500, true); Handler.advance(650); rel.cancelTouch();
        events("switch during drag releases once", conn, "down:1", "up:1");

        direct.touchDownEvent(300, 70, 4000, true);
        direct.touchMoveEvent(308, 70, 4010);
        events("direct swipe crosses full touch slop and presses at its anchor", conn, "pos:300,70", "down:1");
        direct.touchMoveEvent(321, 82, 4020);
        direct.touchUpEvent(330, 90, 4030);
        Handler.advance(700);
        events("direct swipe sends subsequent moves and one release", conn, "pos:321,82", "up:1");
        direct.touchDownEvent(900, 500, 5000, true); direct.touchUpEvent(900, 500, 5010);
        direct.cancelTouch(); Handler.advance(700);
        events("direct delayed click ends once", conn, "pos:900,500", "down:1", "up:1");

        TouchContext right = new RelativeTouchContext(conn, 1, 1280, 720, surface, new PreferenceConfiguration());
        right.setPointerCount(2); right.touchDownEvent(100, 80, 6100, true); right.touchUpEvent(100, 80, 6160);
        right.cancelTouch(); Handler.advance(700);
        events("second finger right tap release", conn, "down:3", "up:3");

        direct.setPrimaryButton((byte)3); direct.touchDownEvent(800, 420, 7100, true);
        direct.touchUpEvent(800, 420, 7210); Handler.advance(100);
        events("held modifier maps direct primary to right", conn, "pos:800,420", "down:3", "up:3");
        rel.setPrimaryButton((byte)3); rel.setPointerCount(1); rel.touchDownEvent(25, 35, 8000, true);
        Handler.advance(650); rel.setPrimaryButton((byte)1);
        events("right drag releases old button on remap", conn, "down:3", "up:3");
        rel.touchDownEvent(25, 35, 9000, true); rel.touchUpEvent(25, 35, 9050); Handler.advance(100);
        events("following ordinary tap is left", conn, "down:1", "up:1");
    }

    private static void pointerControls() {
        NvConnection connection = new NvConnection();
        View surface = new View();
        PreferenceConfiguration preferences = new PreferenceConfiguration();
        RelativeTouchContext withButtons = new RelativeTouchContext(connection, 0, 1280, 720, surface, preferences);
        withButtons.setMoveOnly();
        withButtons.setPointerCount(1);
        withButtons.touchDownEvent(100, 100, 1000, true);
        Handler.advance(700);
        withButtons.touchUpEvent(100, 100, 1700);
        events("visible pointer buttons own the clicks, even after a background hold", connection);
        withButtons.touchDownEvent(100, 100, 2000, true);
        withButtons.touchUpEvent(131, 109, 2030);
        events("visible buttons keep final-sample relative pointer motion", connection, "rel:31,9");

        withButtons.cancelTouch();
        RelativeTouchContext withoutButtons = new RelativeTouchContext(connection, 0, 1280, 720, surface, preferences);
        withoutButtons.setPointerCount(1);
        withoutButtons.touchDownEvent(100, 100, 2200, true);
        withoutButtons.touchMoveEvent(108, 92, 2280);
        Handler.advance(299);
        withoutButtons.touchUpEvent(108, 92, 2499);
        Handler.advance(100);
        events("hidden buttons allow a 299 ms tap within full system slop", connection, "down:1", "up:1");

        withoutButtons.touchDownEvent(100, 100, 2500, true);
        withoutButtons.touchMoveEvent(105, 100, 2590);
        withoutButtons.touchMoveEvent(100, 100, 2670);
        Handler.advance(300);
        withoutButtons.touchUpEvent(100, 100, 2800);
        events("leaving half slop cancels drag after returning, and 300 ms is too long to tap", connection);

        withoutButtons.touchDownEvent(100, 100, 2900, true);
        withoutButtons.touchUpEvent(109, 100, 2960);
        Handler.advance(700);
        events("a swipe outside full slop moves the pointer without clicking", connection, "rel:9,0");

        withoutButtons.touchDownEvent(100, 100, 3300, true);
        withoutButtons.touchMoveEvent(104, 96, 3360);
        Handler.advance(299);
        events("drag can wait inside half slop without moving the remote pointer", connection);
        Handler.advance(1);
        events("drag presses at 300 ms with no position change", connection, "down:1");
        withoutButtons.touchMoveEvent(126, 98, 3630);
        withoutButtons.touchUpEvent(130, 97, 3650);
        events("drag keeps the original anchor, emits final movement, and releases once",
                connection, "rel:26,-2", "rel:4,-1", "up:1");

        withoutButtons.touchDownEvent(100, 100, 3800, true);
        Handler.advance(300);
        withoutButtons.touchMoveEvent(126, 98, 4120);
        withoutButtons.cancelTouch();
        withoutButtons.touchUpEvent(130, 98, 4140);
        events("a mode switch releases a held hidden-button drag once",
                connection, "down:1", "rel:26,-2", "up:1");

        withoutButtons.touchDownEvent(100, 100, 4300, true);
        Handler.advance(120);
        withoutButtons.cancelTouch();
        Handler.advance(300);
        events("cancellation disarms a pending drag", connection);
    }

    private static void singleFingerEdge(TouchContext context, int action, int x, int y, long time) {
        switch (action) {
            case 0 -> { context.setPointerCount(1); context.touchDownEvent(x, y, time, true); }
            case 1 -> { context.touchUpEvent(x, y, time); context.setPointerCount(0); }
            case -1 -> {}
            default -> throw new AssertionError("unexpected multi-finger action: " + action);
        }
    }

    private static void fingerOwnership() {
        FarLoomGestures.FingerSet fingers = new FarLoomGestures.FingerSet();
        FarLoomGestures.Viewport viewport = new FarLoomGestures.Viewport();
        NvConnection conn = new NvConnection();
        View surface = new View();
        TouchContext direct = new AbsoluteTouchContext(conn, 0, surface);
        boolean onVideo = viewport.contains(-45, 90, surface.getWidth(), surface.getHeight());
        eq("test start lies in the black bar", false, onVideo);
        int action = fingers.add(31, onVideo);
        eq("first finger in a bar has no normalized down", -1, action);
        singleFingerEdge(direct, action, 0, 90, 1000);
        if (fingers.contains(31)) direct.touchMoveEvent(140, 90, 1050);
        Handler.advance(700);
        events("crossing into the picture from a bar neither moves nor starts a click timer", conn);

        action = fingers.add(7, true);
        eq("first on-video finger starts a new gesture with a bar finger still down", 0, action);
        singleFingerEdge(direct, action, 140, 90, 2000);
        Handler.advance(300);
        events("admitted hold reaches the intended remote position", conn, "pos:140,90", "down:1");
        eq("another bar down does not add a remote finger", -1, fingers.add(9, false));
        eq("a bar finger does not promote the active drag to multitouch", 1, fingers.count());
        singleFingerEdge(direct, fingers.remove(9), 0, 90, 2310);
        events("bar up cannot release the held button", conn);
        if (fingers.contains(7)) direct.touchMoveEvent(-45, 160, 2320);
        action = fingers.remove(7);
        eq("last admitted finger still gets up while excluded finger remains", 1, action);
        singleFingerEdge(direct, action, 0, 160, 2330);
        Handler.advance(700);
        events("drag from desktop into bar reaches the edge and releases exactly once", conn, "pos:0,160", "up:1");
        eq("excluded finger moving over video cannot take over", false, fingers.contains(31));
        eq("fresh inside contact can reenter while excluded finger remains", 0, fingers.add(13, true));
        eq("old excluded up cannot disturb the new contact", -1, fingers.remove(31));

        eq("high pointer id can be reused by a new on-video contact", 5, fingers.add(31, true));
        eq("third admitted contact also gets pointer down", 5, fingers.add(0, true));
        eq("count includes only admitted contacts", 3, fingers.count());
        eq("original contact may lift before later contacts", 6, fingers.remove(13));
        eq("remaining high id stays owned after pointer indices shift", true, fingers.contains(31));
        eq("non-final admitted up remains pointer up", 6, fingers.remove(31));
        eq("last remaining contact is a normalized up", 1, fingers.remove(0));
        eq("no admitted contacts remain", 0, fingers.count());

        TouchContext trackpad = new RelativeTouchContext(conn, 0, 1280, 720, surface, new PreferenceConfiguration());
        singleFingerEdge(trackpad, fingers.add(4, true), -45, 90, 3000);
        if (fingers.contains(4)) trackpad.touchMoveEvent(-20, 130, 3010);
        singleFingerEdge(trackpad, fingers.remove(4), -20, 130, 3020);
        events("trackpad admission keeps relative motion entirely within a bar", conn, "rel:25,40");
        fingers.add(31, true);
        fingers.reset();
        eq("cancel forgets all accepted pointers", 0, fingers.count());
        eq("a late up after reset cannot affect the next gesture", -1, fingers.remove(31));
    }

    private static void home() {
        eq("unprobed home", FarLoomDeviceAction.CHECKING, choose(null, true, 11, true));
        eq("offline may wake", FarLoomDeviceAction.WAKE, choose(false, true, 11, true));
        eq("offline without address for WoL", FarLoomDeviceAction.OFFLINE, choose(false, false, 0, false));
        eq("must pair before controlling", FarLoomDeviceAction.PAIR, choose(true, false, 11, true));
        eq("ready home", FarLoomDeviceAction.START, choose(true, true, 0, false));
        eq("occupied home", FarLoomDeviceAction.RESUME, choose(true, true, 11, false));
        eq("unknown is not offline", FarLoomDeviceAction.Group.CHECKING, choose(null, true, 0, true).group());
        eq("wakeable belongs in offline", FarLoomDeviceAction.Group.OFFLINE, choose(false, true, 0, true).group());
        eq("unpaired reachable host is online", FarLoomDeviceAction.Group.ONLINE, choose(true, false, 0, false).group());
        eq("busy host is online", FarLoomDeviceAction.Group.ONLINE, choose(true, true, 11, false).group());
    }

    private static void gestures() {
        FarLoomGestures.TwoFinger g = new FarLoomGestures.TwoFinger();
        g.begin(20, 50, 100, 50, 6, 1, 720, 100, true, false, false);
        g.move(21, 51, 101, 51, 130);
        eq("jitter is a candidate tap", true, g.isTap(399));
        eq("the second finger must release before 300 ms", false, g.isTap(400));
        g.move(20, 70, 100, 70, 190);
        eq("parallel fingers scroll", FarLoomGestures.Kind.SCROLL, g.kind);
        eq("first scroll delta retained", 20f, g.scrollY);
        g.move(0, 76, 120, 76, 210);
        eq("scroll cannot become pinch mid-gesture", FarLoomGestures.Kind.SCROLL, g.kind);
        eq("scroll increments", 6f, g.scrollY); eq("no tap after scroll", false, g.isTap(220));
        g.begin(20, 50, 100, 50, 6, 1, 720, 100, true, false, false);
        g.move(0, 50, 120, 50, 200);
        eq("spread pinches", FarLoomGestures.Kind.PINCH, g.kind);
        eq("first pinch span ratio", 1.5f, g.factor);
        g.move(0, 90, 120, 90, 220);
        eq("pinch stays pinch despite later parallel pan", FarLoomGestures.Kind.PINCH, g.kind);
        eq("no tap after pinch", false, g.isTap(220)); g.end(); eq("cancel", FarLoomGestures.Kind.IDLE, g.kind);
        g.begin(0, 0, 100, 0, 6, 1, 720, 100, true, false, false);
        g.move(0, 0, 140, 0, 599);
        eq("early movement with one stationary finger stays pending", FarLoomGestures.Kind.PENDING, g.kind);
        g.move(0, 0, 140, 0, 600);
        eq("single fixed finger can pinch", FarLoomGestures.Kind.PINCH, g.kind);
        g.begin(0, 20, 100, 20, 6, 1, 720, 100, true, false, false);
        g.move(20, 25, 120, 25, 160);
        eq("horizontal motion scrolls", FarLoomGestures.Kind.SCROLL, g.kind);
        eq("horizontal distance", 20f, g.scrollX);
        eq("minor axis omitted", 0f, g.scrollY);
        g.begin(0, 0, 100, 0, 6, 2, 720, 100, true, false, false);
        g.move(30, 0, 106, 12, 200);
        eq("angle above 60 degrees pinches after both fingers move", FarLoomGestures.Kind.PINCH, g.kind);
        g.begin(0, 0, 100, 0, 6, 1, 720, 100, true, false, false);
        g.checkTapMovement(0, 0, 107, 0);
        g.move(0, 0, 100, 0, 200);
        eq("batched motion outside slop cancels tap", false, g.isTap(200));
        g.begin(0, 0, 100, 0, 6, 1, 720, 100, false, false, false);
        eq("late second contact cannot right click", false, g.isTap(110));

        FarLoomGestures.Viewport v = new FarLoomGestures.Viewport();
        v.pinch(2, 60, 40, 60, 40, 200, 100);
        eq("focal scale", 2f, v.scale); eq("translation x", -60f, v.tx); eq("translation y", -40f, v.ty);
        eq("inverse x", 60f, v.localX(60, 200)); eq("inverse y", 40f, v.localY(40, 100));
        eq("physical x round trip", 140f, v.displayX(v.localX(140, 200)));
        eq("clipped source x", 0f, v.localX(-5000, 200)); eq("clipped source y", 100f, v.localY(5000, 100));
        v.pinch(4, 60, 40, 2000, -2000, 200, 100);
        eq("max zoom", 4f, v.scale); eq("left boundary", 0f, v.tx); eq("bottom boundary", -300f, v.ty);
        v.pinch(.01f, 60, 40, 500, -50, 200, 100);
        eq("min zoom", 1f, v.scale); eq("reset translation x", 0f, v.tx); eq("reset translation y", 0f, v.ty);
        v.pinch(Float.NaN, 0, 0, 2, 2, 200, 100); eq("ignore bad factor", 1f, v.scale);
    }

    private static void visibleVideoHit() {
        FarLoomGestures.Viewport viewport = new FarLoomGestures.Viewport();
        int width = 1920, height = 1080;
        eq("unmeasured video cannot receive a finger", false, viewport.contains(0, 0, 0, height));
        eq("fitted top-left pixel is inside", true, viewport.contains(0, 0, width, height));
        eq("last fractional pixel is inside", true, viewport.contains(1919.9f, 1079.9f, width, height));
        eq("left bar does not round into the picture", false, viewport.contains(-0.1f, 540, width, height));
        eq("top bar does not round into the picture", false, viewport.contains(960, -0.1f, width, height));
        eq("fitted right bound is exclusive", false, viewport.contains(width, 540, width, height));
        eq("fitted bottom bound is exclusive", false, viewport.contains(960, height, width, height));
        viewport.pinch(2, 960, 540, 960, 540, width, height);
        eq("zoom can expose video in the old left bar", true, viewport.contains(-140, 540, width, height));
        eq("zoomed top-left is inclusive", true, viewport.contains(-960, -540, width, height));
        eq("zoomed right bound remains exclusive", false, viewport.contains(2880, 0, width, height));
        eq("zoomed bottom bound remains exclusive", false, viewport.contains(0, 1620, width, height));
        viewport.pinch(1, 960, 540, 2100, 540, width, height);
        eq("panning can uncover the same left bar again", false, viewport.contains(-140, 540, width, height));
    }

    private static void recent() {
        Map<String, String> values = new HashMap<>();
        Context context = new Context() {
            @Override public SharedPreferences getSharedPreferences(String name, int mode) {
                return new SharedPreferences() {
                    @Override public String getString(String key, String fallback) { return values.getOrDefault(key, fallback); }
                    @Override public Editor edit() {
                        return new Editor() {
                            @Override public Editor putString(String key, String value) { values.put(key, value); return this; }
                            @Override public Editor remove(String key) { values.remove(key); return this; }
                            @Override public void apply() {}
                        };
                    }
                };
            }
        };
        eq("empty history", null, FarLoomRecent.read(context));
        FarLoomRecent.recordStarted(context, "host-A");
        eq("record successful host ID", "host-A", FarLoomRecent.read(context));
        eq("case-insensitive UUID match", true, FarLoomRecent.isCurrent(FarLoomRecent.read(context), "HOST-a"));
        eq("unrelated registered ID is not recent", false, FarLoomRecent.isCurrent(FarLoomRecent.read(context), "host-b"));
        FarLoomRecent.recordStarted(context, null);
        FarLoomRecent.recordStarted(context, "");
        eq("invalid IDs preserve history", "host-A", FarLoomRecent.read(context));
        FarLoomRecent.recordStarted(context, "host-B");
        eq("only latest is retained", "host-B", FarLoomRecent.read(context));
        FarLoomRecent.forget(context, "host-A");
        eq("deleting another host does not remove recent", "host-B", FarLoomRecent.read(context));
        FarLoomRecent.forget(context, "host-b");
        eq("removing registered host clears recent", null, FarLoomRecent.read(context));
    }

    private static final class MemoryContext extends Context {
        final Map<String, Map<String, String>> stores = new HashMap<>();
        @Override public SharedPreferences getSharedPreferences(String name, int mode) {
            Map<String, String> values = stores.computeIfAbsent(name, ignored -> new HashMap<>());
            return new SharedPreferences() {
                @Override public String getString(String key, String fallback) { return values.getOrDefault(key, fallback); }
                @Override public Editor edit() {
                    return new Editor() {
                        @Override public Editor putString(String key, String value) { values.put(key, value); return this; }
                        @Override public Editor remove(String key) { values.remove(key); return this; }
                        @Override public void apply() {}
                    };
                }
            };
        }
    }

    private static void history() {
        MemoryContext context = new MemoryContext();
        context.getSharedPreferences("farloom_recent", Context.MODE_PRIVATE).edit()
                .putString("last_connected_uuid", "host-A").apply();
        List<FarLoomHistory.Entry> old = FarLoomHistory.read(context);
        eq("legacy most-recent host migrates", "host-A", old.get(0).uuid);
        eq("migration does not invent a connection time", 0L, old.get(0).connectedAtMillis);
        eq("migration is only performed once", 1, FarLoomHistory.read(context).size());
        FarLoomHistory.recordStarted(context, "host-A", 1000);
        eq("timed success supersedes untimed legacy row", 1, FarLoomHistory.read(context).size());
        eq("successful timestamp persists", 1000L, FarLoomHistory.read(context).get(0).connectedAtMillis);
        FarLoomHistory.recordStarted(context, "HOST-a", 1000);
        eq("duplicate success callback does not add a row", 1, FarLoomHistory.read(context).size());
        FarLoomHistory.recordStarted(context, "host-A", 2000);
        eq("two distinct successful sessions remain in history", 2, FarLoomHistory.read(context).size());
        FarLoomHistory.recordStarted(context, "host-B", 1500);
        eq("older success cannot replace newer ordering", "host-A", FarLoomRecent.read(context));
        eq("history is newest first", "host-B", FarLoomHistory.read(context).get(1).uuid);
        FarLoomHistory.remove(context, new FarLoomHistory.Entry("HOST-A", 2000));
        eq("remove only the selected session", 2, FarLoomHistory.read(context).size());
        eq("removing newest reveals next recent host", "host-B", FarLoomRecent.read(context));
        FarLoomHistory.forgetHost(context, "HOST-a");
        eq("removing device clears every matching session", 1, FarLoomHistory.read(context).size());
        List<FarLoomHistory.Entry> snapshot = FarLoomHistory.read(context);
        boolean immutable = false;
        try { snapshot.clear(); } catch (UnsupportedOperationException expected) { immutable = true; }
        eq("history callers cannot mutate stored snapshots", true, immutable);
        FarLoomHistory.recordStarted(context, "host-C\n2000\thost-D", 4000);
        FarLoomHistory.recordStarted(context, "host-C", -1);
        FarLoomHistory.recordStarted(context, "", 4000);
        eq("invalid IDs and times preserve valid history", 1, FarLoomHistory.read(context).size());
        FarLoomHistory.clear(context);
        context.getSharedPreferences("farloom_recent", Context.MODE_PRIVATE).edit()
                .putString("last_connected_uuid", "host-stale").apply();
        eq("clear marker prevents legacy resurrection", 0, FarLoomHistory.read(context).size());
        for (int i = 1; i <= 45; i++) FarLoomHistory.recordStarted(context, "host-" + i, i * 1000L);
        eq("success history is bounded", FarLoomHistory.MAX_ENTRIES, FarLoomHistory.read(context).size());
        eq("history retains newest success", "host-45", FarLoomRecent.read(context));
        eq("history discards oldest events", "host-16", FarLoomHistory.read(context).get(29).uuid);
        List<FarLoomHistory.Entry> parsed = FarLoomHistory.decode("v1\nabc\thost-a\n-1\thost-b\n20\thost-c\n"
                + "10\thost-d\n20\tHOST-C\n30\thost bad\n99999999999999999999\thost-z\n");
        eq("corrupt records are discarded without duplicate entries", 2, parsed.size());
        eq("valid entries retain timestamps and order", 20L, parsed.get(0).connectedAtMillis);
        eq("unknown format is not interpreted as a host", 0, FarLoomHistory.decode("not-history").size());
        eq("history serialization round trip", "host-d", FarLoomHistory.decode(FarLoomHistory.encode(parsed)).get(1).uuid);
    }

    private static List<Integer> ids(List<NvApp> apps) {
        ArrayList<Integer> ids = new ArrayList<>();
        for (NvApp app : apps) ids.add(app.getAppId());
        return ids;
    }

    private static MemoryContext reopened(MemoryContext old) {
        MemoryContext copy = new MemoryContext();
        for (Map.Entry<String, Map<String, String>> entry : old.stores.entrySet())
            copy.stores.put(entry.getKey(), new HashMap<>(entry.getValue()));
        return copy;
    }

    private static void identityEpoch() {
        MemoryContext context = new MemoryContext();
        String first = FarLoomRecent.beginConnection(context, "host-A");
        eq("initial attempt captures an epoch", true, first != null);
        eq("host casing preserves captured epoch", first, FarLoomRecent.beginConnection(context, "HOST-a"));
        eq("checking current epoch does not add history", 0, FarLoomHistory.read(context).size());
        eq("captured active epoch is current", true, FarLoomRecent.isCurrentConnection(context, "host-A", first));
        eq("active attempt records success", true, FarLoomHistory.recordStarted(context, "host-A", first, 1000));
        FarLoomRecent.forget(context, "HOST-A");
        eq("remove clears success history", 0, FarLoomHistory.read(context).size());
        eq("remove leaves a persistent tombstone", true, FarLoomRecent.isRemoved(context, "host-A"));
        eq("removed host cannot capture a new attempt", null, FarLoomRecent.beginConnection(context, "host-A"));
        eq("deleted epoch is no longer current", false, FarLoomRecent.isCurrentConnection(context, "host-A", first));
        eq("late success after delete is rejected", false, FarLoomHistory.recordStarted(context, "host-A", first, 2000));
        FarLoomRecent.recordStarted(context, "host-A");
        eq("epochless late callback cannot revive deleted host", 0, FarLoomHistory.read(context).size());
        MemoryContext restored = reopened(context);
        eq("tombstone survives preference reopen", null, FarLoomRecent.beginConnection(restored, "host-A"));
        String next = FarLoomRecent.hostAdded(context, "host-A");
        eq("explicit re-add creates a different identity epoch", true, next != null && !next.equals(first));
        eq("explicit re-add reactivates host", false, FarLoomRecent.isRemoved(context, "HOST-A"));
        eq("old callback remains blocked after re-add", false, FarLoomHistory.recordStarted(context, "host-A", first, 3000));
        FarLoomRecent.recordStarted(context, "host-A");
        eq("epochless old callback remains blocked after re-add", 0, FarLoomHistory.read(context).size());
        eq("new re-added attempt may record success", true, FarLoomHistory.recordStarted(context, "host-A", next, 4000));
        eq("duplicate explicit add preserves an active attempt", next, FarLoomRecent.hostAdded(context, "host-A"));
        eq("active epoch survives reopen", next, FarLoomRecent.beginConnection(reopened(context), "host-A"));
        String other = FarLoomRecent.beginConnection(context, "host-B");
        eq("epochs do not authorize another host", false, FarLoomHistory.recordStarted(context, "host-B", next, 5000));
        eq("other host has its own active epoch", true, FarLoomRecent.isCurrentConnection(context, "host-B", other));
        FarLoomHistory.clear(context);
        eq("clear history preserves a registered active epoch", next, FarLoomRecent.beginConnection(context, "host-A"));
        context.getSharedPreferences("farloom_recent", Context.MODE_PRIVATE).edit()
                .putString("host_epoch.host-c", "a1:corrupt-token").apply();
        eq("corrupt epoch cannot begin a request", null, FarLoomRecent.beginConnection(context, "host-C"));
        eq("corrupt epoch cannot authorize a callback", false, FarLoomRecent.isCurrentConnection(context, "host-C", "corrupt-token"));
        String repaired = FarLoomRecent.hostAdded(context, "host-C");
        eq("explicit add repairs corrupt host state", true, FarLoomRecent.isCurrentConnection(context, "host-C", repaired));
        eq("invalid host cannot allocate an epoch", null, FarLoomRecent.beginConnection(context, "host\nother"));

        MemoryContext concurrent = new MemoryContext();
        String epoch = FarLoomRecent.beginConnection(concurrent, "host-race");
        java.util.concurrent.CountDownLatch start = new java.util.concurrent.CountDownLatch(1);
        java.util.concurrent.atomic.AtomicReference<Throwable> failure = new java.util.concurrent.atomic.AtomicReference<>();
        Thread writer = new Thread(() -> {
            try {
                start.await();
                for (int i = 0; i < 120; i++) FarLoomHistory.recordStarted(concurrent, "host-race", epoch, 1000 + i);
            } catch (Throwable error) { failure.set(error); }
        });
        Thread remover = new Thread(() -> {
            try { start.await(); FarLoomRecent.forget(concurrent, "host-race"); }
            catch (Throwable error) { failure.set(error); }
        });
        writer.start(); remover.start(); start.countDown();
        try { writer.join(4000); remover.join(4000); }
        catch (InterruptedException error) { Thread.currentThread().interrupt(); throw new AssertionError(error); }
        eq("concurrent delete and callbacks complete", true, !writer.isAlive() && !remover.isAlive() && failure.get() == null);
        eq("concurrent delete cannot leave a late history row", 0, FarLoomHistory.read(concurrent).size());
        eq("concurrent delete preserves tombstone", true, FarLoomRecent.isRemoved(concurrent, "host-race"));
    }

    private static void quickApps() {
        MemoryContext context = new MemoryContext();
        NvApp editor = new NvApp("Editor", 91, false);
        NvApp browser = new NvApp("Browser", 13, true);
        NvApp files = new NvApp("Files", 500, false);
        List<NvApp> catalog = FarLoomQuickApps.catalog(List.of(editor, browser, files,
                new NvApp("Ghost", 0, false), new NvApp("Hidden", 7, false)), Set.of(7));
        eq("quick apps exclude invalid and hidden host IDs", List.of(13, 91, 500), ids(catalog));
        eq("new host defaults use its real app IDs", List.of(13, 91, 500), ids(FarLoomQuickApps.visible(context, "host-A", catalog)));
        FarLoomQuickApps.save(context, "host-A", List.of(500, 13, 500, 0, 999), catalog);
        eq("pins preserve chosen order and reject absent IDs", List.of(500, 13), ids(FarLoomQuickApps.visible(context, "HOST-a", catalog)));
        eq("pins are isolated between hosts", List.of(13, 91, 500), ids(FarLoomQuickApps.visible(context, "host-B", catalog)));
        List<NvApp> fewer = FarLoomQuickApps.catalog(List.of(editor, browser), Set.of());
        eq("removed host app cannot remain launchable", List.of(13), ids(FarLoomQuickApps.visible(context, "host-A", fewer)));
        eq("fresh catalogue resolves the exact ID and name", browser, FarLoomQuickApps.resolve(browser, List.of(editor, browser)));
        eq("removed target cancels app launch", null, FarLoomQuickApps.resolve(browser, List.of(editor)));
        eq("reused ID with changed app name cancels launch", null,
                FarLoomQuickApps.resolve(browser, List.of(new NvApp("Another app", 13, false))));
        eq("duplicate conflicting IDs cannot be exposed as quick apps", List.of(91),
                ids(FarLoomQuickApps.catalog(List.of(browser, new NvApp("Other", 13, false), editor), Set.of())));
        FarLoomQuickApps.save(context, "host-A", List.of(), catalog);
        eq("explicit empty pins do not restore defaults", 0, FarLoomQuickApps.visible(context, "host-A", catalog).size());
        FarLoomQuickApps.forgetHost(context, "HOST-A");
        eq("removing a host clears its pin selection", List.of(13, 91, 500), ids(FarLoomQuickApps.visible(context, "host-A", catalog)));
        ArrayList<NvApp> many = new ArrayList<>();
        ArrayList<Integer> all = new ArrayList<>();
        for (int i = 1; i <= 20; i++) { many.add(new NvApp("App " + i, i, false)); all.add(i); }
        FarLoomQuickApps.save(context, "host-A", all, many);
        eq("stored quick app selection is bounded", FarLoomQuickApps.MAX_PINNED,
                FarLoomQuickApps.visible(context, "host-A", many).size());
        eq("pin decoding accepts signed native IDs and rejects zero or malformed values", List.of(-4, 7, 9),
                FarLoomQuickApps.decode("v1;0,-4,7,abc,7,9,"));
        NvApp signed = new NvApp("Native signed ID", -44, false);
        eq("catalog preserves nonzero signed native IDs", List.of(-44), ids(FarLoomQuickApps.catalog(List.of(signed), Set.of())));
        eq("unknown pin format is rejected", 0, FarLoomQuickApps.decode("7,9").size());
    }

    private static void pinIdentity() {
        MemoryContext context = new MemoryContext();
        NvApp first = new NvApp("Browser", 13, false), files = new NvApp("Files", 500, false);
        List<NvApp> catalog = List.of(first, files);
        eq("unavailable catalogue does not initialize empty defaults", 0, FarLoomQuickApps.visible(context, "host-A", List.of()).size());
        eq("first real catalogue initializes bound defaults", List.of(13, 500), ids(FarLoomQuickApps.visible(context, "host-A", catalog)));
        eq("default selections persist the versioned identities", true,
                context.getSharedPreferences("farloom_quick_apps", Context.MODE_PRIVATE).getString("host.host-a", "").startsWith("v2\n"));
        NvApp reused = new NvApp("Different browser", 13, false);
        List<NvApp> changed = List.of(reused, files);
        eq("cross-session ID reuse never retargets a stored pin", List.of(500), ids(FarLoomQuickApps.visible(reopened(context), "host-A", changed)));
        eq("ID reuse requests explicit selection review", true, FarLoomQuickApps.requiresReview(context, "host-A", changed));
        eq("original exact identity remains valid", List.of(13, 500), ids(FarLoomQuickApps.visible(context, "host-A", catalog)));
        FarLoomQuickApps.save(context, "host-A", List.of(13, 500), changed);
        eq("explicit save binds the newly selected identity", List.of(13, 500), ids(FarLoomQuickApps.visible(context, "host-A", changed)));
        eq("confirmed replacement no longer needs review", false, FarLoomQuickApps.requiresReview(context, "host-A", changed));
        eq("confirmed replacement does not revive the old name", List.of(500), ids(FarLoomQuickApps.visible(context, "host-A", catalog)));
        context.getSharedPreferences("farloom_quick_apps", Context.MODE_PRIVATE).edit()
                .putString("host.host-legacy", "v1;13,500,").apply();
        eq("legacy IDs are not launchable before confirmation", 0, FarLoomQuickApps.visible(context, "host-legacy", catalog).size());
        eq("legacy ID migration requests explicit review", true, FarLoomQuickApps.requiresReview(context, "host-legacy", catalog));
        eq("reading legacy pins does not silently bind current names", "v1;13,500,",
                context.getSharedPreferences("farloom_quick_apps", Context.MODE_PRIVATE).getString("host.host-legacy", null));
        FarLoomQuickApps.save(context, "host-legacy", List.of(500), catalog);
        eq("explicit legacy re-selection keeps only confirmed apps", List.of(500), ids(FarLoomQuickApps.visible(context, "host-legacy", catalog)));
        eq("confirmed legacy migration clears review state", false, FarLoomQuickApps.requiresReview(context, "host-legacy", catalog));
        context.getSharedPreferences("farloom_quick_apps", Context.MODE_PRIVATE).edit()
                .putString("host.host-empty", "v1;").apply();
        eq("legacy explicit empty stays empty", 0, FarLoomQuickApps.visible(context, "host-empty", catalog).size());
        eq("legacy empty requires no identity confirmation", false, FarLoomQuickApps.requiresReview(context, "host-empty", catalog));
        String unicode = "应用\t名称\n🙂";
        NvApp unusual = new NvApp(unicode, -44, false);
        FarLoomQuickApps.save(context, "host-unicode", List.of(-44), List.of(unusual));
        eq("pin names preserve Unicode and delimiters", unicode, FarLoomQuickApps.visible(reopened(context), "host-unicode", List.of(unusual)).get(0).getAppName());
        String serialized = FarLoomQuickApps.encodePins(List.of(new FarLoomQuickApps.Pin(-44, unicode)));
        eq("bound pin serialization keeps signed native ID", -44, FarLoomQuickApps.decodePins(serialized).get(0).id);
        eq("bound pin serialization keeps exact name", unicode, FarLoomQuickApps.decodePins(serialized).get(0).name);
        eq("invalid UTF8 cannot alias a stored identity", null, FarLoomQuickApps.decodePins("v2\n13\tc080\n"));
        eq("conflicting duplicate identities fail closed", null, FarLoomQuickApps.decodePins("v2\n13\t41\n13\t42\n"));
        eq("unknown identity format requires re-selection", null, FarLoomQuickApps.decodePins("v3\n13\t41\n"));
        context.getSharedPreferences("farloom_quick_apps", Context.MODE_PRIVATE).edit()
                .putString("host.host-corrupt", "v2\n13\tc080\n").apply();
        eq("corrupt identity storage cannot expose default apps", 0, FarLoomQuickApps.visible(context, "host-corrupt", catalog).size());
        eq("corrupt identity storage requests explicit review", true, FarLoomQuickApps.requiresReview(context, "host-corrupt", catalog));
        FarLoomQuickApps.save(context, "host-corrupt", List.of(), catalog);
        eq("explicit empty save repairs corrupt storage without defaults", 0, FarLoomQuickApps.visible(context, "host-corrupt", catalog).size());
        eq("repaired empty storage needs no review", false, FarLoomQuickApps.requiresReview(context, "host-corrupt", catalog));
    }

    public static void main(String[] ignored) {
        launchPolicy(); home(); touch(); pointerControls(); fingerOwnership(); gestures(); visibleVideoHit();
        recent(); history(); identityEpoch(); quickApps(); pinIdentity();
        System.out.println("PASS " + checks + " device, history, quick-app, launch, touch and viewport checks (JVM, simulated timers/event sink)");
    }
}
