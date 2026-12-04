package com.limelight.computers;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.ComputerDetails.AddressTuple;
import com.limelight.nvstream.mdns.MdnsComputer;

import java.net.Inet6Address;
import java.net.InetAddress;
import java.security.KeyStore;
import java.security.cert.X509Certificate;
import javax.net.ssl.TrustManagerFactory;
import javax.net.ssl.X509TrustManager;

public class PeerDetailsTest {
    public static void main(String[] args) throws Exception {
        InetAddress privatePeer = InetAddress.getByAddress(new byte[]{10, 14, 0, 2});
        byte[] ipv6Bytes = new byte[16];
        ipv6Bytes[0] = (byte) 0xfd;
        ipv6Bytes[15] = 2;
        Inet6Address peerV6 = Inet6Address.getByAddress(null, ipv6Bytes, -1);
        ComputerDetails discovered = PeerDetails.fromDiscovery(new MdnsComputer("B", privatePeer, peerV6, 48989));
        assert discovered.localAddress.equals(new AddressTuple(privatePeer.getHostAddress(), 48989));
        assert discovered.ipv6Address.equals(new AddressTuple(peerV6.getHostAddress(), 48989));
        assert discovered.remoteAddress == null && discovered.manualAddress == null;
        ComputerDetails v6Only = PeerDetails.fromDiscovery(new MdnsComputer("B", null, peerV6, 48990));
        assert v6Only.localAddress == null && v6Only.remoteAddress == null;
        assert v6Only.ipv6Address.port == 48990;

        ComputerDetails polled = new ComputerDetails();
        polled.uuid = "B";
        polled.activeAddress = new AddressTuple("172.29.77.12", 47989);
        polled.manualAddress = polled.activeAddress;
        polled.externalPort = 51989;
        ComputerDetails first = PeerDetails.forStorage(null, polled);
        assert first.remoteAddress == null;
        assert first.manualAddress.equals(new AddressTuple("172.29.77.12", 47989));

        TrustManagerFactory factory = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm());
        factory.init((KeyStore) null);
        X509Certificate savedCertificate = ((X509TrustManager) factory.getTrustManagers()[0]).getAcceptedIssuers()[0];
        first.serverCert = savedCertificate;
        first.remoteAddress = new AddressTuple("203.0.113.22", 50989);
        ComputerDetails refresh = new ComputerDetails();
        refresh.uuid = "B";
        refresh.localAddress = new AddressTuple("10.14.0.2", 47989);
        refresh.externalPort = 52989;
        ComputerDetails saved = PeerDetails.forStorage(first, refresh);
        assert saved.serverCert == savedCertificate && saved.uuid.equals("B");
        assert saved.activeAddress.equals(new AddressTuple("172.29.77.12", 47989));
        assert saved.manualAddress.equals(new AddressTuple("172.29.77.12", 47989));
        assert saved.remoteAddress.equals(new AddressTuple("203.0.113.22", 52989));
        refresh.remoteAddress = new AddressTuple("198.51.100.2", 53989);
        assert PeerDetails.forStorage(null, refresh).remoteAddress.equals(refresh.remoteAddress);
        assert PeerDetails.forStorage(saved, refresh).remoteAddress.equals(refresh.remoteAddress);
        assert saved.serverCert == savedCertificate && saved.manualAddress != null;
        System.out.println("Peer discovery, first poll, reported WAN address and saved pairing checks passed");
    }
}
