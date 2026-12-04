import com.limelight.nvstream.http.FarLoomDisplays;
import com.limelight.ui.FarLoomRailSwipe;

import java.io.IOException;

public final class FarLoomDisplaysTest {
    private static int checks;
    private static void check(boolean ok, String message) {
        checks++;
        if (!ok) throw new AssertionError(message);
    }
    private static String display(String id, int index, int width, int height, int current) {
        return "<Display><id>" + id + "</id><index>" + index + "</index><name>" + id +
                "</name><width>" + width + "</width><height>" + height + "</height><current>" + current + "</current></Display>";
    }
    private static String server(String content) {
        return "<root status_code=\"200\"><uniqueid>paired-host</uniqueid><PairStatus>1</PairStatus>" +
                "<state>SUNSHINE_SERVER_BUSY</state><currentgame>42</currentgame>" + content + "</root>";
    }
    private static String extension(String content) {
        return "<FarLoomDisplays version=\"1\" selector=\"stable-slot\">" + content + "</FarLoomDisplays>";
    }
    private static FarLoomDisplays parse(String xml) throws IOException { return FarLoomDisplays.parse(xml, "paired-host", 42); }
    private static void rejects(String xml, String message) {
        try { parse(xml); throw new AssertionError(message); }
        catch (IOException expected) { checks++; }
    }
    public static void main(String[] args) throws Exception {
        String two = display("DP-4", 0, 3840, 2160, 1) + display("eDP-1", 1, 1920, 1080, 0);
        String valid = server(extension(two));
        FarLoomDisplays list = parse(valid);
        check(list.supported && list.displays.size() == 2, "parse actual host inventory");
        check(list.current().id.equals("DP-4") && list.current().width == 3840, "current capture retains stable ID and actual size");
        check(list.adjacent(1).id.equals("eDP-1") && list.adjacent(-1).id.equals("eDP-1"), "two-monitor cycle works in both directions");
        check(list.find("missing") == null && list.adjacent(0) == null, "no invented target or direction");
        String old = valid.replace(" selector=\"stable-slot\"", "");
        FarLoomDisplays readOnly = parse(old);
        check(!readOnly.supported && readOnly.displays.size() == 2 && readOnly.current().id.equals("DP-4"),
                "old inventory remains readable without a switch capability");
        check(!parse(valid.replace("stable-slot", "STABLE-SLOT")).supported, "unknown selector cannot switch");
        check(!parse(valid.replace("version=\"1\"", "version=\"2\"")).supported, "selector requires a known version");
        check(FarLoomDisplays.selectSlotKey(0) == 0x4600 && FarLoomDisplays.selectSlotKey(11) == 0x460b &&
                FarLoomDisplays.SELECT_SLOT_FLAG == 0x40, "encode exact stable slots on the wire");
        check(FarLoomDisplays.selectSlotKey(-1) == 0 && FarLoomDisplays.selectSlotKey(12) == 0, "reject out-of-range switch slots");
        FarLoomDisplays swapped = parse(server(extension(display("eDP-1", 0, 1920, 1080, 0) + display("DP-4", 1, 3840, 2160, 1))));
        check(swapped.find("eDP-1").index == 0, "fresh stable ID lookup uses new shortcut index");
        check(!parse(server("")).supported, "ordinary hosts without extension remain unsupported");
        check(!parse(server("<FarLoomDisplays version=\"2\"><future /></FarLoomDisplays>")).supported, "unknown versions cannot control screens");
        list = parse(server(extension(display("DP-4", 0, 3840, 2160, 0))));
        check(list.current() == null && list.adjacent(1) == null, "unconfirmed capture cannot cycle");
        check(parse(server(extension(display("only", 11, 1, 32768, 1)))).adjacent(1) == null, "single valid display cannot cycle");
        rejects(valid.replace("paired-host", "replacement"), "reject changed host");
        rejects(valid.replace("<PairStatus>1", "<PairStatus>0"), "reject revoked pairing");
        rejects(valid.replace("<currentgame>42", "<currentgame>43"), "reject another app session");
        rejects(valid.replace("SERVER_BUSY", "SERVER_FREE"), "reject stopped stream");
        rejects(valid.replace("status_code=\"200\"", "status_code=\"401\""), "reject failed response");
        rejects(server(extension(two + display("DP-4", 2, 1920, 1080, 0))), "reject duplicate stable IDs");
        rejects(server(extension(two + display("third", 1, 1920, 1080, 0))), "reject duplicate shortcut indices");
        rejects(server(extension(two + display("third", 2, 1920, 1080, 1))), "reject multiple current screens");
        rejects(server(extension(display("bad", 12, 1920, 1080, 1))), "reject a slot outside the host range");
        rejects(server(extension(display("bad", -1, 1920, 1080, 1))), "reject negative index");
        rejects(server(extension(display("bad", 0, 0, 1080, 1))), "reject disabled zero-width output");
        rejects(server(extension(display("bad", 0, 32769, 1080, 1))), "reject excessive dimensions");
        rejects(server(extension(display("bad", 0, 1920, 1080, 2))), "current flag must be boolean");
        rejects(valid.replace("<index>0</index>", "<index>0</index><index>1</index>"), "reject repeated display fields");
        rejects(valid.replace("<name>DP-4</name>", ""), "reject incomplete display");
        rejects(valid.replace("<name>DP-4</name>", "<name><nested>DP-4</nested></name>"), "reject nested labels");
        rejects(valid.replace("<name>DP-4</name>", "<name>&#10;invalid&#10;label</name>"), "reject control characters in labels");
        rejects(server(extension(two) + extension(two)), "reject duplicate extension");
        rejects(valid.replace("<uniqueid>paired-host</uniqueid>", "<uniqueid>paired-host</uniqueid><uniqueid>other</uniqueid>"), "reject duplicate identity");
        rejects("<!DOCTYPE root [<!ENTITY data SYSTEM \"file:///etc/passwd\">]>" + valid, "reject external entities before parsing");
        rejects(valid.substring(0, valid.length() - 4), "reject truncated XML");
        rejects(valid + " ".repeat(FarLoomDisplays.MAX_RESPONSE), "bound total response length");
        StringBuilder many = new StringBuilder();
        for (int i = 0; i < 13; i++) many.append(display("display" + i, i % 12, 1920, 1080, i == 0 ? 1 : 0));
        rejects(server(extension(many.toString())), "bound display count");

        FarLoomRailSwipe swipe = new FarLoomRailSwipe();
        swipe.begin(10, 100);
        check(!swipe.move(12, 104, 8) && swipe.finish(38) == 0, "small tap movement does not switch");
        swipe.begin(10, 100);
        check(swipe.move(11, 85, 8) && swipe.offset(64) == -15, "vertical drag follows finger after threshold");
        check(swipe.finish(38) == 0, "short recognized drag snaps back without switching");
        swipe.begin(10, 100); swipe.move(11, 40, 8);
        check(swipe.finish(38) == 1 && swipe.finish(38) == 0, "up switches once to next");
        swipe.begin(10, 100); swipe.move(11, 160, 8);
        check(swipe.finish(38) == -1, "down switches to previous");
        swipe.begin(10, 100); swipe.move(11, -1000, 8);
        check(swipe.offset(64) == -64, "visual translation remains bounded");
        swipe.cancel();
        check(swipe.finish(38) == 0 && swipe.offset(64) == 0, "system cancel never switches");
        swipe.begin(10, 100);
        check(!swipe.move(80, 105, 8) && !swipe.move(80, 300, 8) && swipe.finish(38) == 0,
                "horizontal gesture cannot turn into a later vertical switch");
        swipe.begin(10, 100); swipe.move(10, 40, 8); swipe.move(10, 90, 8);
        check(swipe.finish(38) == 0, "drag back near origin cancels commit");
        System.out.println("FarLoom display inventory and swipe checks passed: " + checks);
    }
}
