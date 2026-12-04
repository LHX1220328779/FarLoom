package com.limelight.computers;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.mdns.MdnsComputer;

final class PeerDetails {
    private PeerDetails() {}

    static ComputerDetails fromDiscovery(MdnsComputer peer) {
        ComputerDetails details = new ComputerDetails();
        if (peer.getLocalAddress() != null) {
            details.localAddress = new ComputerDetails.AddressTuple(peer.getLocalAddress().getHostAddress(), peer.getPort());
        }
        if (peer.getIpv6Address() != null) {
            details.ipv6Address = new ComputerDetails.AddressTuple(peer.getIpv6Address().getHostAddress(), peer.getPort());
        }
        return details;
    }

    static ComputerDetails forStorage(ComputerDetails saved, ComputerDetails polled) {
        if (saved == null) {
            return polled;
        }
        saved.update(polled);
        return saved;
    }
}
