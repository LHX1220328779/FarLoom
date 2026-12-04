package com.limelight.nvstream.wol;

import com.limelight.nvstream.http.ComputerDetails;
import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.net.SocketAddress;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

public final class FarLoomWakeOnLanTest {
    private static final class Capture extends DatagramSocket {
        final List<Integer> ports = new ArrayList<>();
        boolean fail;
        Capture() throws IOException { super((SocketAddress) null); }
        @Override public void send(DatagramPacket packet) throws IOException {
            if (fail) throw new IOException("Synthetic send failure");
            ports.add(packet.getPort());
        }
    }
    private interface Attempt { void run() throws IOException; }
    private static void rejects(Attempt attempt) throws Exception {
        try { attempt.run(); throw new AssertionError("Invalid wake accepted"); }
        catch (IOException expected) {}
    }
    public static void main(String[] args) throws Exception {
        ComputerDetails target = new ComputerDetails();
        target.macAddress = "01:23:45:67:89:ab";
        byte[] payload = WakeOnLanSender.createWolPayload(target);
        assert payload.length == 102;
        for (int i=0;i<6;i++) assert payload[i] == (byte) 255;
        byte[] mac = {1,35,69,103,(byte)137,(byte)171};
        for (int i=6;i<payload.length;i+=6) assert Arrays.equals(mac, Arrays.copyOfRange(payload,i,i+6));
        target.macAddress = "1:2:3:4:5:6";
        assert WakeOnLanSender.createWolPayload(target)[6] == 1;
        for (String invalid : new String[]{null,"","00:00:00:00:00:00","1:2:3","1:2:3:4:5:6:7","100:2:3:4:5:6","-1:2:3:4:5:6","gg:2:3:4:5:6"}) {
            target.macAddress = invalid;
            rejects(() -> WakeOnLanSender.sendWolPacket(target));
        }
        target.macAddress = "01:23:45:67:89:ab";
        rejects(() -> WakeOnLanSender.sendWolPacket(null));
        rejects(() -> WakeOnLanSender.sendWolPacket(target));
        target.manualAddress = new ComputerDetails.AddressTuple("",47989);
        rejects(() -> WakeOnLanSender.sendWolPacket(target));
        target.manualAddress = new ComputerDetails.AddressTuple("192.0.2.1",65536);
        rejects(() -> WakeOnLanSender.sendWolPacket(target));
        InetAddress address = InetAddress.getByAddress(new byte[]{(byte)192,0,2,1});
        try (Capture capture = new Capture()) {
            WakeOnLanSender.sendPacketsForAddress(address,47989,capture,payload);
            assert capture.ports.equals(List.of(9,47009,47998,47999,48000,48002,48010));
            capture.ports.clear();
            WakeOnLanSender.sendPacketsForAddress(address,65535,capture,payload);
            assert capture.ports.equals(List.of(9,47009));
            capture.ports.clear();
            WakeOnLanSender.sendPacketsForAddress(address,65514,capture,payload);
            assert capture.ports.equals(List.of(9,47009,65523,65524,65525,65527,65535));
            capture.ports.clear();
            rejects(() -> WakeOnLanSender.sendPacketsForAddress(address,0,capture,payload));
            rejects(() -> WakeOnLanSender.sendPacketsForAddress(address,65536,capture,payload));
            assert capture.ports.isEmpty();
            capture.fail = true;
            rejects(() -> WakeOnLanSender.sendPacketsForAddress(address,47989,capture,payload));
        }
        System.out.println("Wake-on-LAN magic bytes, invalid targets, port boundaries and send failure checks passed; no packets sent");
    }
}
