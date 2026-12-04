package com.limelight.nvstream.wol;

import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import com.limelight.nvstream.http.ComputerDetails;

public class WakeOnLanSender {
    // These ports will always be tried as-is.
    private static final int[] STATIC_PORTS_TO_TRY = new int[] {
        9, // Standard WOL port (privileged port)
        47009, // Port opened by Moonlight Internet Hosting Tool for WoL (non-privileged port)
    };

    // These ports will be offset by the base port number (47989) to support alternate ports.
    private static final int[] DYNAMIC_PORTS_TO_TRY = new int[] {
        47998, 47999, 48000, 48002, 48010, // Ports opened by GFE
    };

    static void sendPacketsForAddress(InetAddress address, int httpPort, DatagramSocket sock, byte[] payload) throws IOException {
        if (httpPort < 1 || httpPort > 65535) throw new IOException("Invalid Wake-on-LAN base port");
        IOException lastException = null;
        boolean sentWolPacket = false;

        // Try the static ports
        for (int port : STATIC_PORTS_TO_TRY) {
            try {
                DatagramPacket dp = new DatagramPacket(payload, payload.length);
                dp.setAddress(address);
                dp.setPort(port);
                sock.send(dp);
                sentWolPacket = true;
            } catch (IOException e) {
                lastException = e;
            }
        }

        // Try the dynamic ports
        for (int port : DYNAMIC_PORTS_TO_TRY) {
            int destination = (port - 47989) + httpPort;
            if (destination > 65535) continue;
            try {
                DatagramPacket dp = new DatagramPacket(payload, payload.length);
                dp.setAddress(address);
                dp.setPort(destination);
                sock.send(dp);
                sentWolPacket = true;
            } catch (IOException e) {
                lastException = e;
            }
        }

        if (!sentWolPacket) {
            throw lastException;
        }
    }
    
    public static void sendWolPacket(ComputerDetails computer) throws IOException {
        if (computer == null) throw new IOException("No Wake-on-LAN target");
        byte[] payload = createWolPayload(computer);
        IOException lastException = null;
        boolean sentWolPacket = false;
        ComputerDetails.AddressTuple[] addresses = {
                computer.localAddress, computer.remoteAddress, computer.manualAddress, computer.ipv6Address};
        boolean hasAddress = false;
        for (ComputerDetails.AddressTuple address : addresses) hasAddress |= usableAddress(address);
        if (!hasAddress) throw new IOException("No usable Wake-on-LAN address");

        try (final DatagramSocket sock = new DatagramSocket(0)) {
            // Try all resolved remote and local addresses and broadcast addresses.
            // The broadcast address is required to avoid stale ARP cache entries
            // making the sleeping machine unreachable.
            for (ComputerDetails.AddressTuple address : addresses) {
                if (!usableAddress(address)) {
                    continue;
                }

                try {
                    sendPacketsForAddress(InetAddress.getByName("255.255.255.255"), address.port, sock, payload);
                    sentWolPacket = true;
                } catch (IOException e) {
                    lastException = e;
                }

                try {
                    for (InetAddress resolvedAddress : InetAddress.getAllByName(address.address)) {
                        try {
                            sendPacketsForAddress(resolvedAddress, address.port, sock, payload);
                            sentWolPacket = true;
                        } catch (IOException e) {
                            lastException = e;
                        }
                    }
                } catch (IOException e) {
                    // We may have addresses that don't resolve on this subnet,
                    // but don't throw and exit the whole function if that happens.
                    // We'll throw it at the end if we didn't send a single packet.
                    lastException = e;
                }
            }
        }

        // Propagate the DNS resolution exception if we didn't
        // manage to get a single packet out to the host.
        if (!sentWolPacket) throw lastException == null ? new IOException("No Wake-on-LAN packet sent") : lastException;
    }
    
    private static boolean usableAddress(ComputerDetails.AddressTuple address) {
        return address != null && address.address != null && !address.address.trim().isEmpty() &&
                address.port > 0 && address.port <= 65535;
    }

    private static byte[] macStringToBytes(String macAddress) throws IOException {
        if (macAddress == null || !macAddress.matches("(?i)[0-9a-f]{1,2}(:[0-9a-f]{1,2}){5}")) {
            throw new IOException("Invalid Wake-on-LAN MAC address");
        }
        byte[] macBytes = new byte[6];
        String[] octets = macAddress.split(":");
        boolean nonzero = false;
        for (int i = 0; i < macBytes.length; i++) {
            macBytes[i] = (byte) Integer.parseInt(octets[i], 16);
            nonzero |= macBytes[i] != 0;
        }
        if (!nonzero) throw new IOException("Invalid Wake-on-LAN MAC address");
        return macBytes;
    }
    
    static byte[] createWolPayload(ComputerDetails computer) throws IOException {
        byte[] payload = new byte[102];
        byte[] macAddress = macStringToBytes(computer.macAddress);
        int i;
        
        // 6 bytes of FF
        for (i = 0; i < 6; i++) {
            payload[i] = (byte)0xFF;
        }
        
        // 16 repetitions of the MAC address
        for (int j = 0; j < 16; j++) {
            System.arraycopy(macAddress, 0, payload, i, macAddress.length);
            i += macAddress.length;
        }
        
        return payload;
    }
}
