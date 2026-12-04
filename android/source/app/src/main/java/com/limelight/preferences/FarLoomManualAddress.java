package com.limelight.preferences;

import java.net.URI;
import java.net.URISyntaxException;

public final class FarLoomManualAddress {
    private FarLoomManualAddress() {}

    public static URI parse(String input) {
        if (input == null || input.isEmpty() || input.length() > 260) return null;
        String authority = input;
        if (!input.startsWith("[") && input.indexOf(':') != input.lastIndexOf(':')) authority = "[" + input + "]";
        try {
            URI address = new URI("moonlight://" + authority).parseServerAuthority();
            if (address.getHost() == null || address.getRawUserInfo() != null || !address.getRawPath().isEmpty() ||
                    address.getRawQuery() != null || address.getRawFragment() != null || authority.endsWith(":") ||
                    address.getPort() == 0 || address.getPort() > 65535) return null;
            return address;
        } catch (URISyntaxException invalid) {
            return null;
        }
    }
}
