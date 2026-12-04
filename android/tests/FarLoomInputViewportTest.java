import com.limelight.ui.FarLoomGestures;
import com.limelight.ui.FarLoomInputViewport;

public final class FarLoomInputViewportTest {
    private static int checks;
    private static void check(boolean value, String message) {
        checks++;
        if (!value) throw new AssertionError(message);
    }
    private static boolean near(float first, float second) { return Math.abs(first - second) < .01f; }

    public static void main(String[] args) {
        FarLoomGestures.Viewport view = new FarLoomGestures.Viewport();
        FarLoomInputViewport input = new FarLoomInputViewport();
        input.recordTap(960, 1000, 1920, 1080);
        input.open(view, 1920, 1080, 0, 0, 1920, 1080);
        check(input.active() && view.scale == 1 && view.tx == 0 && view.ty == 0,
                "opening saves the exact view without resizing it");
        check(input.focus(view, 1920, 1080, 0, 0, 1920, 420), "visible dock applies local input focus");
        check(view.scale == 1.5f, "normal view becomes useful input scale");
        check(near(view.displayX(960), 960), "clicked target stays horizontally centered");
        check(view.displayY(1000) >= 0 && view.displayY(1000) <= 420,
                "near-bottom input moves above the keyboard");
        check(view.ty < 1080 * (1 - view.scale), "input focus can pan beyond the old full-height lower bound");
        check(near(view.localY(view.displayY(1000), 1080), 1000), "transformed direct input maps back to the same target");
        float focusedX = view.tx, focusedY = view.ty;
        check(!input.focus(view, 1920, 1080, 0, 0, 1920, 420) &&
                view.tx == focusedX && view.ty == focusedY, "duplicate layout does not compound zoom or drift");
        input.open(view, 1920, 1080, 0, 0, 1920, 420);
        input.focus(view, 1920, 1080, 0, 0, 1920, 360);
        check(input.close(view) && view.scale == 1 && view.tx == 0 && view.ty == 0,
                "mode changes do not overwrite the pre-input snapshot");
        check(!input.close(view), "final dismissal restores only once");

        view.scale = 2.25f; view.tx = -310.25f; view.ty = -517.5f;
        input.open(view, 1920, 1080, 0, 0, 1920, 1080);
        input.focus(view, 1920, 1080, 0, 0, 1920, 420);
        check(view.scale == 2.25f, "input opening never reduces existing zoom");
        input.pan(view, 50, -15, 1920, 1080, 0, 0, 1920, 420);
        check(view.ty <= 0 && view.ty >= 420 - 1080 * view.scale, "input pan uses visible-region bounds");
        float pinX = view.localX(900, 1920), pinY = view.localY(200, 1080);
        input.pinch(view, 1.1f, 900, 200, 900, 200, 1920, 1080, 0, 0, 1920, 420);
        check(near(view.localX(900, 1920), pinX) && near(view.localY(200, 1080), pinY),
                "pinch keeps its source point anchored while input is open");
        input.pinch(view, .1f, 900, 200, 900, 200, 1920, 1080, 0, 0, 1920, 420);
        check(view.scale == 2.25f, "input pinch preserves the pre-input scale floor");
        input.close(view);
        check(view.scale == 2.25f && view.tx == -310.25f && view.ty == -517.5f,
                "dismiss restores exact prior fractional scale and translation");

        view.reset();
        input.forgetTarget();
        input.beginTap(300, 200, 300, 200, 1920, 1080, 8, 1000);
        input.moveTap(305, 202);
        input.finishTap(1050, 500, true);
        input.open(view, 1920, 1080, 0, 0, 1920, 1080);
        input.focus(view, 1920, 1080, 0, 0, 1920, 420);
        check(view.displayY(200) >= 0 && view.displayY(200) < 420, "admitted short direct tap supplies a target");
        input.close(view);
        input.beginTap(1800, 1000, 1800, 1000, 1920, 1080, 8, 2000);
        input.moveTap(1830, 1000);
        input.moveTap(1800, 1000);
        input.finishTap(2050, 500, true);
        input.open(view, 1920, 1080, 0, 0, 1920, 1080);
        input.focus(view, 1920, 1080, 0, 0, 1920, 420);
        check(view.displayY(200) >= 0 && view.displayY(200) < 420, "drag returning to its start cannot replace the tap target");
        input.close(view);
        input.beginTap(1800, 1000, 1800, 1000, 1920, 1080, 8, 3000);
        input.cancelTap();
        input.finishTap(3050, 500, true);
        input.recordTap(-20, 100, 1920, 1080);
        input.open(view, 1920, 1080, 0, 0, 1920, 1080);
        input.focus(view, 1920, 1080, 0, 0, 1920, 420);
        check(view.displayY(200) >= 0 && view.displayY(200) < 420, "cancellation and letterbox taps preserve the last valid target");
        input.close(view);
        input.beginTap(1800, 1000, 1800, 1000, 1920, 1080, 8, 4000);
        input.finishTap(4700, 500, true);
        input.open(view, 1920, 1080, 0, 0, 1920, 1080);
        input.focus(view, 1920, 1080, 0, 0, 1920, 420);
        check(view.displayY(200) >= 0 && view.displayY(200) < 420, "long hold does not pretend to be a recent click");
        input.close(view);

        input.forgetTarget();
        view.scale = 2; view.tx = -500; view.ty = -400;
        float centerX = view.localX(960, 1920), centerY = view.localY(540, 1080);
        input.open(view, 1920, 1080, 0, 0, 1920, 1080);
        input.focus(view, 1920, 1080, 0, 0, 1920, 420);
        check(near(view.displayX(centerX), 960) && near(view.displayY(centerY), 420 * .42f),
                "unknown relative pointer target uses current visible center");
        input.close(view);
        view.reset();
        input.recordTap(960, 800, 1920, 1080);
        input.open(view, 1920, 1080, 0, 0, 1920, 1080);
        input.focus(view, 960, 540, 0, 0, 960, 220);
        check(view.displayY(400) >= 0 && view.displayY(400) < 220,
                "target is normalized to source rather than an old phone pixel");
        input.close(view);
        input.forgetTarget();
        input.open(view, 1080, 607, 0, -896, 1080, 1504);
        input.focus(view, 1080, 607, 0, -896, 1080, 304);
        check(view.displayY(303.5f) >= -896 && view.displayY(303.5f) <= 304,
                "portrait letterbox origin can be negative in view coordinates");
        input.close(view);
        input.open(view, 1920, 1080, 0, 0, 1920, 1080);
        check(!input.focus(view, 1920, 1080, 0, 0, 1920, 0) && view.scale == 1,
                "empty transitional visible area does not corrupt viewport");
        input.close(view);
        System.out.println("FarLoom input viewport checks passed: " + checks);
    }
}
