package com.limelight.nvstream.http;

import java.security.cert.Certificate;
import java.security.cert.CertificateException;
import java.security.cert.X509Certificate;

/** The paired leaf certificate is the host identity, including when a CA trusts another leaf. */
final class FarLoomHostIdentity {
    private FarLoomHostIdentity() {}

    static boolean matches(X509Certificate expected, Certificate[] chain) {
        return expected != null && chain != null && chain.length != 0 && expected.equals(chain[0]);
    }

    static void verify(X509Certificate expected, Certificate[] chain) throws CertificateException {
        if (!matches(expected, chain)) throw new CertificateException("Host certificate changed or is not paired");
    }
}
