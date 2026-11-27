// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.deepin.assistant.control

import java.io.ByteArrayInputStream
import java.security.MessageDigest
import java.security.cert.CertificateFactory

/**
 * Certificate pinning for the RDP session.
 *
 * <p>206 delivers `sha256:&lt;64 lowercase hex&gt;` computed over the DER
 * certificate. FreeRDP reports either the same digest as colon-separated hex
 * or, when VERIFY_CERT_FLAG_FP_IS_PEM is set, the PEM itself; both are
 * normalised here.  The local [LibFreeRDP] class is intentionally not
 * referenced so this code runs in plain JVM unit tests.</p>
 */
object CertificatePinning {
    /** LibFreeRDP.VERIFY_CERT_FLAG_FP_IS_PEM */
    private const val VERIFY_CERT_FLAG_FP_IS_PEM = 0x200L

    private val expectedPattern = Regex("^sha256:[0-9a-f]{64}$")
    private val hexPattern = Regex("^[0-9a-f]{64}$")

    fun matches(expectedFingerprint: String, freeRdpFingerprint: String, flags: Long): Boolean {
        val expected = expectedFingerprint.trim().lowercase()
        if (!expectedPattern.matches(expected)) {
            return false
        }

        val actual = if ((flags and VERIFY_CERT_FLAG_FP_IS_PEM) != 0L) {
            sha256OfPem(freeRdpFingerprint)
        } else {
            normalizeHex(freeRdpFingerprint)
        }

        return actual != null && actual == expected
    }

    fun normalizeHex(fingerprint: String): String? {
        val hex = fingerprint
            .trim()
            .removePrefix("sha256:")
            .replace(":", "")
            .replace(" ", "")
            .lowercase()
        return if (hexPattern.matches(hex)) "sha256:$hex" else null
    }

    private fun sha256OfPem(pem: String): String? = try {
        val factory = CertificateFactory.getInstance("X.509")
        val certificate =
            factory.generateCertificate(ByteArrayInputStream(pem.toByteArray(Charsets.UTF_8)))
        val digest = MessageDigest.getInstance("SHA-256").digest(certificate.encoded)
        "sha256:" + digest.joinToString(separator = "") { "%02x".format(it) }
    } catch (e: Exception) {
        null
    }
}
