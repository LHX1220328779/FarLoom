import com.limelight.binding.input.FarLoomRemoteKeys;
import com.limelight.nvstream.FarLoomConnectionGate;
import com.limelight.nvstream.FarLoomVideoContract;
import com.limelight.preferences.FarLoomVideoMode;
import com.limelight.preferences.FarLoomStreamDraft;

import java.util.ArrayList;
import java.util.List;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Semaphore;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/** Checks cancellation and held-input ownership without loading JNI or opening a host. */
public final class FarLoomSessionTest {
    private static int checks;
    private static void check(boolean value, String message) {
        checks++;
        if (!value) throw new AssertionError(message);
    }

    public static void main(String[] args) throws Exception {
        List<String> events = new ArrayList<>();
        FarLoomRemoteKeys keys = new FarLoomRemoteKeys((key, down, modifiers, flags) ->
                events.add(key + ":" + down + ":" + modifiers + ":" + flags));
        keys.event((short)162, true, (byte)2, (byte)1);
        keys.event((short)65, true, (byte)2, (byte)0);
        keys.event((short)65, true, (byte)2, (byte)0);
        check(events.size() == 2, "host-side repetition must not duplicate held-key ownership");
        check(!keys.tap((short)65, new short[]{162}, (byte)2, (byte)0), "soft tap must not release a physically held key");
        check(events.size() == 2, "refused tap must send no events");
        keys.releaseAll();
        check(events.get(2).equals("65:false:0:0") && events.get(3).equals("162:false:0:1"), "focus loss releases chord keys and keeps original mapping flags");
        keys.event((short)162, false, (byte)0, (byte)0);
        keys.releaseAll();
        check(events.size() == 4 && keys.isEmpty(), "late physical release must not recreate remote modifier state");

        events.clear();
        keys.event((short)162, true, (byte)2, (byte)0);
        check(keys.tap((short)67, new short[]{162,164}, (byte)6, (byte)0), "soft shortcut may reuse a physical modifier");
        check(events.equals(List.of("162:true:2:0", "164:true:6:0", "67:true:6:0", "67:false:6:0", "164:false:0:0")), "soft shortcut only releases modifiers it added");
        check(!keys.isEmpty(), "physical Ctrl remains down until its physical release");
        keys.event((short)162, false, (byte)0, (byte)0);
        check(keys.isEmpty(), "physical modifier must finish cleanly");

        events.clear();
        long firstKeyboard = 0x100000041L, otherKeyboard = 0x200000041L;
        check(keys.tapForPhysicalKey(firstKeyboard, (short)65, new short[]{162}, (byte)2, (byte)1), "armed physical key sends a chord");
        check(events.equals(List.of("162:true:2:0", "65:true:2:1", "65:false:2:1", "162:false:0:0")), "chord uses the physical mapping flags and releases atomically");
        check(keys.consumeTappedPhysicalKey(firstKeyboard, true) && !keys.consumeTappedPhysicalKey(otherKeyboard, true), "only the original physical source has its repeat swallowed");
        keys.event((short)65, true, (byte)0, (byte)1);
        check(keys.consumeTappedPhysicalKey(firstKeyboard, false), "physical up for the synthetic chord is swallowed");
        check(!keys.consumeTappedPhysicalKey(firstKeyboard, false) && !keys.isEmpty(), "a late up does not release a different held key");
        int beforeRefusal = events.size();
        check(!keys.tapForPhysicalKey(otherKeyboard, (short)65, new short[]{162}, (byte)2, (byte)1), "refuse to tap an already held target");
        check(events.size() == beforeRefusal && keys.consumeTappedPhysicalKey(otherKeyboard, false), "a refused physical chord cannot disturb the original owner on up");
        keys.releaseAll();
        check(keys.tapForPhysicalKey(firstKeyboard, (short)65, new short[]{162}, (byte)2, (byte)1), "source can arm again");
        keys.releaseAll();
        check(keys.isEmpty() && !keys.consumeTappedPhysicalKey(firstKeyboard, true), "focus loss clears the physical chord owner");

        events.clear();
        keys.event((short)162, true, (byte)2, (byte)1);
        keys.imeModifier((short)162, true, (byte)2, (byte)2);
        keys.imeModifier((short)164, true, (byte)4, (byte)2);
        check(keys.imeModifierFlags() == 6, "independent IME modifiers may be combined");
        keys.releaseImeModifiers((byte)2);
        check(!keys.isEmpty() && keys.imeModifierFlags() == 0, "editor closes without releasing physical Ctrl");
        keys.imeModifier((short)162, false, (byte)2, (byte)2);
        keys.event((short)162, false, (byte)0, (byte)1);
        check(events.equals(List.of("162:true:2:1", "164:true:6:0", "164:false:2:0", "162:false:0:1")), "IME dismissal releases only its Alt and preserves physical mapping flags");
        events.clear();
        keys.imeModifier((short)162, true, (byte)2, (byte)0);
        keys.event((short)162, true, (byte)2, (byte)1);
        keys.event((short)162, false, (byte)0, (byte)1);
        check(keys.imeModifierFlags() == 2 && events.size() == 1, "physical up cannot release IME-owned Ctrl");
        check(keys.tap((short)65, new short[]{162}, (byte)2, (byte)0) && keys.tap((short)67, new short[]{162}, (byte)2, (byte)0), "IME-held Ctrl remains usable across multiple desktop shortcuts");
        keys.releaseAll();
        keys.releaseImeModifiers((byte)0);
        check(events.equals(List.of("162:true:2:0", "65:true:2:0", "65:false:2:0", "67:true:2:0", "67:false:2:0", "162:false:0:0")), "focus loss releases physical/IME aggregate exactly once");
        check(keys.isEmpty() && keys.imeModifierFlags() == 0, "focus loss clears IME ownership and mask");

        Set<Short> remoteHeld = new HashSet<>();
        FarLoomRemoteKeys concurrent = new FarLoomRemoteKeys((key, down, modifiers, flags) -> {
            if (down ? !remoteHeld.add(key) : !remoteHeld.remove(key)) throw new AssertionError("interleaved chord ownership");
        });
        AtomicReference<Throwable> failure = new AtomicReference<>();
        List<Thread> threads = new ArrayList<>();
        for (int i = 0; i < 3; i++) {
            final short key = (short)(65 + i);
            Thread thread = new Thread(() -> {
                try { for (int n = 0; n < 200; n++) concurrent.tap(key, new short[]{162,164}, (byte)6, (byte)0); }
                catch (Throwable error) { failure.set(error); }
            });
            threads.add(thread); thread.start();
        }
        for (Thread thread : threads) { thread.join(5000); check(!thread.isAlive(), "key worker must terminate"); }
        check(failure.get() == null && concurrent.isEmpty() && remoteHeld.isEmpty(), "concurrent soft chords must be indivisible and leave no held input");

        Semaphore permit = new Semaphore(1);
        FarLoomConnectionGate cancelled = new FarLoomConnectionGate(permit);
        cancelled.cancel(); cancelled.release();
        check(!cancelled.acquire() && permit.availablePermits() == 1, "cancelling before native acquisition must not release an unowned permit");
        FarLoomConnectionGate active = new FarLoomConnectionGate(permit);
        check(active.acquire() && permit.availablePermits() == 0, "one native connection owns the process permit");
        FarLoomConnectionGate waiting = new FarLoomConnectionGate(permit);
        CountDownLatch attempting = new CountDownLatch(1), finished = new CountDownLatch(1);
        Thread waiter = new Thread(() -> {
            attempting.countDown();
            try { if (waiting.acquire()) failure.set(new AssertionError("cancelled waiter entered native")); }
            catch (InterruptedException expected) {}
            finally { waiting.release(); finished.countDown(); }
        });
        waiter.start();
        check(attempting.await(2, TimeUnit.SECONDS), "waiter must start");
        waiting.cancel(); waiter.interrupt();
        check(finished.await(2, TimeUnit.SECONDS) && permit.availablePermits() == 0, "cancelled pending attempt cannot release the active session's permit");
        active.release(); active.release();
        check(permit.availablePermits() == 1 && failure.get() == null, "native teardown releases its permit exactly once");

        new FarLoomStreamDraft(2560, 1440, 480, 50000, "auto").validate();
        check(FarLoomVideoMode.values().length == 3, "only three product resolution tiers");
        check(FarLoomVideoMode.match(1280, 720) == null, "legacy low resolution is never a selectable tier");
        check(FarLoomVideoMode.match(1920, 1080) == FarLoomVideoMode.FULL_HD, "1080P uses 1920x1080");
        check(FarLoomVideoMode.match(2560, 1440) == FarLoomVideoMode.QHD, "2K uses 2560x1440");
        check(FarLoomVideoMode.match(3840, 2160) == FarLoomVideoMode.UHD, "4K uses 3840x2160");
        for (FarLoomVideoMode mode : FarLoomVideoMode.values()) {
            FarLoomStreamDraft draft = new FarLoomStreamDraft(2560, 1440, 90, 28500, "forceh265");
            mode.select(draft);
            draft.validate();
            check(FarLoomVideoMode.match(draft.width, draft.height) == mode, "reopening the picker matches the selected resolution");
            check(draft.fps == 90 && draft.bitrate == 28500 && draft.codec.equals("forceh265"),
                    "resolution selection preserves frame rate, exact legacy bitrate and codec");
        }
        check(FarLoomVideoMode.match(2560, 1080) == null, "ultrawide remains an exact legacy request");
        check(FarLoomVideoMode.match(1920, 1200) == null, "16:10 remains an exact legacy request");
        check(FarLoomVideoMode.nameOf(1920, 1200).equals("1920 × 1200"), "legacy dimensions are displayed without relabeling");
        int[] rates = FarLoomVideoMode.rates(), bitrates = FarLoomVideoMode.bitrates();
        rates[0] = 1; bitrates[0] = 1;
        check(FarLoomVideoMode.rates()[0] == 30 && FarLoomVideoMode.bitrates()[0] == 4000, "picker callers cannot mutate shared choices");
        for (FarLoomStreamDraft invalid : List.of(new FarLoomStreamDraft(1280,720,60,10000,"auto"),
                new FarLoomStreamDraft(1920,1200,60,10000,"auto"), new FarLoomStreamDraft(0,1080,60,18000,"auto"),
                new FarLoomStreamDraft(1920,1080,0,18000,"auto"), new FarLoomStreamDraft(1920,1080,60,499,"auto"),
                new FarLoomStreamDraft(1920,1080,60,18000,"unknown"))) {
            boolean rejected = false;
            try { invalid.validate(); } catch (IllegalArgumentException expected) { rejected = true; }
            check(rejected, "invalid native stream request must be rejected before saving");
        }
        check(FarLoomVideoContract.canNegotiate(0x0100, 0, false), "old hosts without codec declarations remain unknown until RTSP");
        check(!FarLoomVideoContract.canNegotiate(0x0100, 0, true), "an explicit empty declaration is not inferred HEVC support");
        check(!FarLoomVideoContract.canNegotiate(0x1000, 0x101, true), "forced AV1 must not become HEVC or H264");
        check(FarLoomVideoContract.canNegotiate(0x101, 1, true), "automatic codec selection may use H264");
        check(FarLoomVideoContract.canNegotiate(0x1000, 0x10000, true), "AV1 server mode differs from the client format bit");
        check(!FarLoomVideoContract.canUseHdr(0x0200, 0x20100, true), "HEVC HDR cannot borrow AV1 HDR support");
        check(FarLoomVideoContract.canUseHdr(0x0200, 0x200, true), "matching HEVC Main10 is accepted");
        check(FarLoomVideoContract.canUseHdr(0x2000, 0x20000, true), "matching AV1 Main10 is accepted");
        check(!FarLoomVideoContract.canUseHdr(0x2000, 0x200, true), "AV1 HDR cannot borrow HEVC HDR support");
        check(FarLoomVideoContract.canUseHdr(0x0200, 0, false), "unknown HDR capabilities must be decided by the actual RTSP profile");
        check(!FarLoomVideoContract.canNegotiate(0, 0x101, false), "an empty decoder capability set must fail before host requests");
        System.out.println("FarLoom session ownership and quality checks passed: " + checks);
    }
}
