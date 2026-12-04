package com.limelight.nvstream.http;

import java.security.KeyStore;
import java.security.cert.Certificate;
import java.security.cert.CertificateException;
import java.security.cert.X509Certificate;
import javax.net.ssl.TrustManagerFactory;
import javax.net.ssl.X509TrustManager;

public final class FarLoomHostIdentityTest {
    public static void main(String[] args) throws Exception {
        TrustManagerFactory factory = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm());
        factory.init((KeyStore) null);
        X509Certificate[] trusted = ((X509TrustManager) factory.getTrustManagers()[0]).getAcceptedIssuers();
        assert trusted.length > 1;
        X509Certificate paired = trusted[0], other = trusted[1];

        FarLoomHostIdentity.verify(paired, new Certificate[]{paired});
        FarLoomHostIdentity.verify(paired, new Certificate[]{paired, other});
        assert FarLoomHostIdentity.matches(paired, new Certificate[]{paired});
        // A certificate trusted by the platform still cannot replace the paired leaf.
        rejects(paired, new Certificate[]{other});
        rejects(paired, new Certificate[]{other, paired});
        rejects(null, new Certificate[]{paired});
        rejects(paired, new Certificate[0]);
        rejects(paired, null);
        System.out.println("Paired host leaf, CA replacement, chain order and missing identity checks passed");
    }

    private static void rejects(X509Certificate paired, Certificate[] chain) throws Exception {
        assert !FarLoomHostIdentity.matches(paired, chain);
        try {
            FarLoomHostIdentity.verify(paired, chain);
            throw new AssertionError("Unpaired host certificate accepted");
        } catch (CertificateException expected) {}
    }
}
