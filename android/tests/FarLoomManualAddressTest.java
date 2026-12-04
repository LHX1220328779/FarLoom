package com.limelight.preferences;

import java.net.URI;

public final class FarLoomManualAddressTest {
    public static void main(String[] args) {
        for (String value : new String[] {"172.29.77.12", "desk.example", "172.29.77.12:47988", "desk:1",
                "[2001:db8::12]:65535", "2001:db8::12", "[::1]"}) {
            URI actual = FarLoomManualAddress.parse(value);
            if (actual == null || actual.getHost() == null) throw new AssertionError(value);
        }
        for (String value : new String[] {"", "host:", "host:0", "172.29.77.12:65536", "host:-2", "host:abc",
                "user@host", "https://host", "host/", "host/path", "host?name", "host#fragment", "host name",
                "[::x]", "[::1]:", "host:9999999999999999"}) {
            if (FarLoomManualAddress.parse(value) != null) throw new AssertionError(value);
        }
        if (FarLoomManualAddress.parse("172.29.77.12:47988").getPort() != 47988 ||
                FarLoomManualAddress.parse("desk.example").getPort() != -1) throw new AssertionError("port");
        System.out.println("Manual target address syntax: 22 cases passed; no DNS or endpoints.");
    }
}
