import com.limelight.ui.FarLoomGestures;

public final class FarLoomZoomPanTest {
    private static int checks;
    private static void check(boolean ok, String message) {
        checks++;
        if (!ok) throw new AssertionError(message);
    }
    public static void main(String[] args) {
        FarLoomGestures.OneFingerDrag pan = new FarLoomGestures.OneFingerDrag();
        FarLoomGestures.Viewport viewport = new FarLoomGestures.Viewport();
        pan.begin(100, 200, 8, true);
        check(pan.active() && !pan.move(104, 204), "finger begins pending without remote movement");
        check(pan.finish(100, 500) && !pan.finish(100, 500), "stationary short release is exactly one tap");
        pan.begin(100, 200, 8, true);
        check(!pan.move(108, 200), "motion at slop remains pending");
        check(pan.move(109, 200) && pan.dx == 9 && pan.dy == 0, "crossing slop includes initial displacement");
        check(pan.move(113, 195) && pan.dx == 4 && pan.dy == -5, "pan delta follows physical pixels one-to-one");
        check(pan.move(100, 200) && !pan.finish(100, 500), "moving back cannot turn a pan into a click");
        pan.begin(100, 200, 8, true);
        check(!pan.finish(500, 500), "stationary long hold does not become an accidental tap");
        pan.begin(100, 200, 8, true);
        pan.cancel();
        check(!pan.active() && !pan.move(400, 500) && !pan.finish(100, 500), "cancel discards pending tap and later events");
        pan.begin(100, 200, 8, true);
        pan.move(120, 200);
        pan.cancel();
        check(!pan.finish(100, 500), "canceling an active pan cannot click");
        pan.begin(100, 200, 8, false);
        check(!pan.finish(100, 500), "remaining finger after pinch cannot synthesize a tap");
        pan.begin(100, 200, 8, false);
        check(pan.move(100, 240) && pan.dy == 40, "remaining finger can pan without lifting again");
        pan.cancel();
        pan.begin(50, 60, 8, true);
        check(pan.finish(120, 500), "fresh contact after canceled pinch can tap");

        viewport.pinch(2, 400, 300, 400, 300, 800, 600);
        check(viewport.scale == 2 && viewport.tx == -400 && viewport.ty == -300, "start with actual zoomed viewport");
        viewport.pan(75, -50, 800, 600);
        check(viewport.tx == -325 && viewport.ty == -350, "pan uses display pixels without zoom multiplication");
        viewport.pan(2000, 2000, 800, 600);
        check(viewport.tx == 0 && viewport.ty == 0, "positive movement clamps both leading edges");
        viewport.pan(-3000, -3000, 800, 600);
        check(viewport.tx == -800 && viewport.ty == -600, "negative movement clamps both trailing edges");
        viewport.pan(30, 40, 800, 600);
        check(viewport.tx == -770 && viewport.ty == -560, "drag reverses immediately from a clamped edge");
        viewport.reset();
        viewport.pan(-100, 100, 800, 600);
        check(viewport.scale == 1 && viewport.tx == 0 && viewport.ty == 0, "unzoomed viewport cannot pan");
        check(!pan.active() && !pan.finish(100, 500), "finished gesture never leaks to next contact");
        System.out.println("FarLoom zoomed one-finger pan checks passed: " + checks);
    }
}
