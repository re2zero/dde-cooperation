// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.deepin.assistant.control

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test

class ControlSessionControllerTest {

    private companion object {
        // expiresAt is Unix epoch milliseconds (protocol.md §3).
        const val NOW_MS = 1_700_000_000_000L
    }

    private class FakeJni : ControlSessionController.Jni {
        var requestResult = true
        val requests = mutableListOf<Pair<String, Int>>()
        val stops = mutableListOf<Pair<String, String>>()
        val cancels = mutableListOf<Triple<String, Int, String>>()
        val tunnelStops = mutableListOf<String>()
        var disconnects = 0
        val projections = mutableListOf<Pair<Int, Int>>()

        override fun requestControl(controlId: String, flag: Int): Boolean {
            requests.add(controlId to flag)
            return requestResult
        }

        override fun stopControl(controlId: String, reason: String) {
            stops.add(controlId to reason)
        }

        override fun cancelControl(controlId: String, error: Int, stage: String) {
            cancels.add(Triple(controlId, error, stage))
        }

        override fun sendProjection(deviceName: String, vncPort: Int, flag: Int) {
            projections.add(vncPort to flag)
        }

        override fun startTunnelForward(service: String): Int = 0

        override fun stopTunnelForward(service: String) {
            tunnelStops.add(service)
        }

        override fun disconnectRemote() {
            disconnects++
        }
    }

    private class FakeCapture : ControlSessionController.Capture {
        var pauses = 0
        var resumes = 0

        override fun pause() {
            pauses++
        }

        override fun resume() {
            resumes++
        }
    }

    private class FakeLauncher : ControlSessionController.Launcher {
        var launched: RdpSessionInfo? = null
        var finished = 0

        override fun launchRdp(info: RdpSessionInfo) {
            launched = info
        }

        override fun finishRdp() {
            finished++
        }
    }

    private class FakeScheduler : ControlSessionController.Scheduler {
        private data class Task(val token: String, val action: () -> Unit)
        private val tasks = mutableListOf<Task>()

        override fun postDelayed(token: String, delayMs: Long, action: () -> Unit) {
            tasks.removeAll { it.token == token }
            tasks.add(Task(token, action))
        }

        override fun cancel(token: String?) {
            tasks.removeAll { it.token == token }
        }

        fun has(token: String): Boolean = tasks.any { it.token == token }

        fun fire(token: String) {
            val task = tasks.first { it.token == token }
            tasks.remove(task)
            task.action()
        }
    }

    private lateinit var jni: FakeJni
    private lateinit var capture: FakeCapture
    private lateinit var launcher: FakeLauncher
    private lateinit var scheduler: FakeScheduler
    private lateinit var controller: ControlSessionController
    private var lastStageError: Pair<Int, String>? = null
    private var castResumeFailures = 0

    private val controlId = "12345678-1234-1234-1234-123456789abc"
    private val fingerprint = "sha256:" + "a".repeat(64)

    @Before
    fun setUp() {
        jni = FakeJni()
        capture = FakeCapture()
        launcher = FakeLauncher()
        scheduler = FakeScheduler()
        lastStageError = null
        castResumeFailures = 0
        controller = newController(clock = { NOW_MS })
    }

    private fun newController(
        clock: () -> Long,
        tunnelPort: (String) -> Int = { 33900 },
        castClientActive: () -> Boolean = { false },
        castClientCount: () -> Int = { if (castClientActive()) 1 else 0 },
    ): ControlSessionController =
        ControlSessionController(
            jni = jni,
            capture = capture,
            launcher = launcher,
            scheduler = scheduler,
            tunnelPort = tunnelPort,
            castClientActive = castClientActive,
            castClientCount = castClientCount,
            clock = clock,
            idGenerator = { controlId },
        ).also { controller ->
            controller.listener = object : ControlSessionController.Listener {
                override fun onStateChanged(state: ControlState) = Unit
                override fun onError(error: Int, stage: String) {
                    lastStageError = error to stage
                }

                override fun onCastResumeFailed() {
                    castResumeFailures++
                }
            }
        }

    private fun acceptResult(overrides: String = ""): String =
        """{"v":1,"flag":30,"controlId":"$controlId","service":"rdp","username":"u",""" +
            """"password":"p","certFingerprint":"$fingerprint","width":1920,"height":1080,""" +
            """"fps":30,"expiresAt":${NOW_MS + 600_000},"error":0$overrides}"""

    private fun startPending() {
        assertTrue(controller.requestControl("phone", wasCasting = true))
        controller.onRpcResult(205, """{"flag":20}""")
        assertEquals(ControlState.PENDING, controller.state)
    }

    @Test
    fun requestControl_sends205AndWaitsForResult() {
        assertTrue(controller.requestControl("phone", wasCasting = false))

        assertEquals(ControlState.PENDING, controller.state)
        assertEquals(listOf(controlId to 10), jni.requests)
        assertTrue(scheduler.has("result"))
    }

    @Test
    fun requestControl_rejectedWhenAlreadyActive() {
        startPending()
        controller.onRpcResult(206, acceptResult())

        assertFalse(controller.requestControl("phone", wasCasting = false))
    }

    @Test
    fun oldPcEmptyResponse_fallsBackUnsupported() {
        assertTrue(controller.requestControl("phone", wasCasting = true))
        controller.onRpcResult(205, "")

        assertEquals(ControlState.CAST, controller.state)
        assertEquals(ControlError.UNSUPPORTED, lastError())
        assertEquals(0, capture.pauses)
        assertEquals(0, jni.cancels.size)
    }

    @Test
    fun doWaitKeepsPending() {
        assertTrue(controller.requestControl("phone", wasCasting = false))
        controller.onRpcResult(205, """{"flag":20}""")

        assertEquals(ControlState.PENDING, controller.state)
        assertEquals(0, jni.cancels.size)
    }

    @Test
    fun doDoneReportsPcError() {
        assertTrue(controller.requestControl("phone", wasCasting = false))
        controller.onRpcResult(205, """{"flag":22,"error":4}""")

        assertEquals(ControlState.IDLE, controller.state)
        assertEquals(ControlError.UNSUPPORTED, lastError())
        assertEquals(0, jni.cancels.size)
    }

    @Test
    fun accepted206_startsRdpAndPausesCapture() {
        startPending()
        controller.onRpcResult(206, acceptResult())

        assertEquals(ControlState.STARTING, controller.state)
        assertEquals(1, capture.pauses)
        assertEquals("127.0.0.1", launcher.launched?.host)
        assertEquals(33900, launcher.launched?.port)
        assertEquals("u", launcher.launched?.username)
        assertTrue(scheduler.has("connect"))
    }

    @Test
    fun rejected206_fallsBackWithout208() {
        startPending()
        controller.onRpcResult(
            206,
            """{"v":1,"flag":32,"controlId":"$controlId","error":2,"service":"","username":"",""" +
                """"password":"","certFingerprint":"","width":0,"height":0,"expiresAt":0}"""
        )

        assertEquals(ControlState.CAST, controller.state)
        assertEquals(ControlError.REJECTED, lastError())
        assertEquals(0, jni.cancels.size)
        assertEquals(0, capture.pauses)
    }

    @Test
    fun invalidFingerprint_rejectsAndSends208() {
        startPending()
        controller.onRpcResult(206, acceptResult().replace(fingerprint, "sha256:deadbeef"))

        assertEquals(ControlState.CAST, controller.state)
        assertEquals(ControlError.PROTOCOL_ERROR, lastError())
        assertEquals(1, jni.cancels.size)
        assertEquals("apply", jni.cancels.first().third)
    }

    @Test
    fun expiredCredentials_reject() {
        controller = newController(clock = { NOW_MS + 600_001L })
        startPending()
        controller.onRpcResult(206, acceptResult())

        assertEquals(ControlState.CAST, controller.state)
        assertEquals(ControlError.PROTOCOL_ERROR, lastError())
    }

    @Test
    fun rdpConnected_movesToControlling() {
        startPending()
        controller.onRpcResult(206, acceptResult())
        controller.onRdpConnected(controlId)

        assertEquals(ControlState.CONTROLLING, controller.state)
        assertFalse(scheduler.has("connect"))
    }

    @Test
    fun switchBack_sends207AndWaitsForCastClient() {
        startPending()
        controller.onRpcResult(206, acceptResult())
        controller.onRdpConnected(controlId)

        controller.switchBackToCast()

        assertEquals(controlId to "switch_back", jni.stops.first())
        assertEquals(1, capture.resumes)
        assertEquals(listOf(5900 to 12), jni.projections)
        assertEquals(listOf("rdp"), jni.tunnelStops)
        assertEquals(ControlState.CAST_RESUMING, controller.state)
        assertTrue(scheduler.has("cast"))
        assertNull(controller.controlId)

        controller.onCastClientConnected()
        assertEquals(ControlState.CAST, controller.state)
        assertFalse(scheduler.has("cast"))
        assertEquals(0, castResumeFailures)
    }

    @Test
    fun switchBack_completesWhenCastClientReconnects() {
        var clients = 1
        controller = newController(clock = { NOW_MS }, castClientCount = { clients })
        startPending()
        controller.onRpcResult(206, acceptResult())
        controller.onRdpConnected(controlId)

        // The PC cast window was replaced by a new VNC connection.
        clients = 2
        controller.switchBackToCast()

        assertEquals(ControlState.CAST, controller.state)
        assertEquals(listOf(5900 to 12), jni.projections)
        assertFalse(scheduler.has("cast"))
    }

    @Test
    fun switchBack_ignoresClientThatWasAlreadyConnected() {
        var clients = 1
        controller = newController(clock = { NOW_MS }, castClientCount = { clients })
        startPending()
        controller.onRpcResult(206, acceptResult())
        controller.onRdpConnected(controlId)

        // An unrelated VNC client was connected the whole time; it must not be
        // mistaken for the PC reopening its cast window.
        controller.switchBackToCast()

        assertEquals(ControlState.CAST_RESUMING, controller.state)
        assertTrue(scheduler.has("cast"))
        clients = 2
        controller.onCastClientConnected()
        assertEquals(ControlState.CAST, controller.state)
    }

    @Test
    fun switchBack_reportsFailureWhenCastDoesNotReturn() {
        startPending()
        controller.onRpcResult(206, acceptResult())
        controller.onRdpConnected(controlId)

        controller.switchBackToCast()
        assertEquals(ControlState.CAST_RESUMING, controller.state)

        scheduler.fire("cast")

        assertEquals(ControlState.IDLE, controller.state)
        assertEquals(1, castResumeFailures)
    }

    @Test
    fun secondControlUsesAskQuietAfterFirstGrant() {
        var clients = 0
        controller = newController(clock = { NOW_MS }, castClientCount = { clients })
        startPending()
        controller.onRpcResult(206, acceptResult())
        controller.onRdpConnected(controlId)
        clients = 1
        controller.switchBackToCast()
        assertEquals(ControlState.CAST, controller.state)

        assertTrue(controller.requestControl("phone", wasCasting = true))
        assertEquals(listOf(controlId to 10, controlId to 12), jni.requests)
    }

    @Test
    fun twentySwitchesKeepAuthorizationAndStateConsistent() {
        var clients = 0
        controller = newController(clock = { NOW_MS }, castClientCount = { clients })
        repeat(20) {
            assertTrue(controller.requestControl("phone", wasCasting = true))
            controller.onRpcResult(205, """{"flag":20}""")
            controller.onRpcResult(206, acceptResult())
            controller.onRdpConnected(controlId)
            assertEquals(ControlState.CONTROLLING, controller.state)

            clients++
            controller.switchBackToCast()
            assertEquals(ControlState.CAST, controller.state)
        }

        // Capture is paused/resumed, never stopped/re-authorized; the PC grants
        // control once and later 205s use ASK_QUIET.
        assertEquals(20, capture.pauses)
        assertEquals(20, capture.resumes)
        assertEquals(20, jni.stops.size)
        assertEquals(20, jni.projections.size)
        assertTrue(jni.projections.all { it.second == 12 })
        assertEquals(10, jni.requests.first().second)
        assertTrue(jni.requests.drop(1).all { it.second == 12 })
    }

    @Test
    fun unexpectedDisconnect_waitsThenReportsSessionLost() {
        startPending()
        controller.onRpcResult(206, acceptResult())
        controller.onRdpConnected(controlId)

        controller.onRdpDisconnected(controlId, ControlError.SESSION_LOST)
        assertEquals(ControlState.RECONNECT_WAIT, controller.state)
        assertTrue(scheduler.has("reconnect"))

        scheduler.fire("reconnect")

        assertEquals(ControlState.CAST_RESUMING, controller.state)
        assertEquals(ControlError.SESSION_LOST, lastError())
        assertEquals("active", jni.cancels.last().third)
        assertEquals(1, capture.resumes)
        assertEquals(listOf("rdp"), jni.tunnelStops)
        assertEquals(listOf(5900 to 12), jni.projections)

        controller.onCastClientConnected()
        assertEquals(ControlState.CAST, controller.state)
    }

    @Test
    fun networkLost_whileControllingStopsTunnelAndDisconnects() {
        startPending()
        controller.onRpcResult(206, acceptResult())
        controller.onRdpConnected(controlId)

        controller.onNetworkLost()

        assertEquals(ControlState.IDLE, controller.state)
        assertEquals(ControlError.SESSION_LOST, lastError())
        assertEquals("active", lastStageError?.second)
        assertEquals(listOf("rdp"), jni.tunnelStops)
        assertEquals(1, jni.disconnects)
        assertEquals(1, capture.resumes)
        assertEquals(1, launcher.finished)
    }

    @Test
    fun networkLost_whilePendingDoesNotSend208() {
        assertTrue(controller.requestControl("phone", wasCasting = false))

        controller.onNetworkLost()

        assertEquals(ControlState.IDLE, controller.state)
        assertEquals(ControlError.SESSION_LOST, lastError())
        assertEquals("apply", lastStageError?.second)
        assertEquals(0, jni.cancels.size)
        assertEquals(1, jni.disconnects)
        assertEquals(0, jni.tunnelStops.size)
    }

    @Test
    fun tunnelUnavailable_failsWithoutStartingForward() {
        controller = newController(clock = { NOW_MS }, tunnelPort = { 0 })
        startPending()
        controller.onRpcResult(206, acceptResult())

        assertEquals(ControlState.CAST, controller.state)
        assertEquals(ControlError.TUNNEL_UNAVAILABLE, lastError())
        assertTrue(jni.tunnelStops.isEmpty())
        assertNull(launcher.launched)
    }

    @Test
    fun peerStop_returnsToCast() {
        startPending()
        controller.onRpcResult(206, acceptResult())
        controller.onRdpConnected(controlId)

        controller.onRpcResult(
            207,
            """{"v":1,"flag":12,"controlId":"$controlId","reason":"switch_back"}"""
        )

        assertEquals(ControlState.CAST_RESUMING, controller.state)
        assertEquals(1, capture.resumes)
        assertEquals(1, launcher.finished)
        assertEquals(listOf(5900 to 12), jni.projections)

        controller.onCastClientConnected()
        assertEquals(ControlState.CAST, controller.state)
    }

    @Test
    fun peerCancel_fallsBack() {
        startPending()
        controller.onRpcResult(206, acceptResult())

        controller.onRpcResult(
            208,
            """{"v":1,"flag":12,"controlId":"$controlId","error":12,"stage":"connecting"}"""
        )

        // The RDP client never connected, so the PC kept its cast window and
        // the phone can return to cast without a 201.
        assertEquals(ControlState.CAST, controller.state)
        assertEquals(ControlError.SESSION_LOST, lastError())
        assertEquals(1, capture.resumes)
        assertTrue(jni.projections.isEmpty())
    }

    private fun lastError(): Int = lastStageError?.first ?: -1

    @Test
    fun certificatePinning_normalizesColonHex() {
        val expected = "sha256:" + "ab".repeat(32)
        val freeRdp = "AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:" +
            "AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB:AB"

        assertTrue(CertificatePinning.matches(expected, freeRdp, 0L))
        assertEquals(expected, CertificatePinning.normalizeHex(freeRdp))
        assertNull(CertificatePinning.normalizeHex("garbage"))
    }

    @Test
    fun certificatePinning_rejectsMismatchAndMalformedExpected() {
        val expected = "sha256:" + "ab".repeat(32)
        val other = "sha256:" + "cd".repeat(32)

        assertFalse(CertificatePinning.matches(expected, other, 0L))
        assertFalse(CertificatePinning.matches("sha256:xyz", other, 0L))
    }

    @Test
    fun certificatePinning_acceptsPemFingerprint() {
        // Self-signed CN=rq2-test certificate; DER SHA-256 below.
        val expected = "sha256:ed3145ac9909bc5cd031dbe0ed777bbd3cc8bfe2261e119e8046f9ac10b67edd"
        val pem = """
            -----BEGIN CERTIFICATE-----
            MIIDBzCCAe+gAwIBAgIUJENYQfB2IkI453a1oY4PTNQqWbYwDQYJKoZIhvcNAQEL
            BQAwEzERMA8GA1UEAwwIcnEyLXRlc3QwHhcNMjYxMTI3MTAwOTMwWhcNMzYxMTI0
            MTAwOTMwWjATMREwDwYDVQQDDAhycTItdGVzdDCCASIwDQYJKoZIhvcNAQEBBQAD
            ggEPADCCAQoCggEBALM5khdYcnDqCDORWJwV4lllGaLMcj6rRwZcs0PnROUwYs10
            MQC1Vrl2fVHwvzbnxjs44peTmrFE5+WoTtIErxtXI5uWWphupEbKi4cnZpMZe7Id
            9qEP4hy34LMmvbks0J/zYY+1K1RuIl3IUY+SGEXRlkDNAznyHwhjfxx3Ucq4xMs2
            IY3BRebJq33VMaaXIn2esO7q/pRLHXDYAPwLxzlQ1XtmPJzJ5bJU9Hv8QVKdT4cc
            x2F1ViuJC5Lidq+51qTfPLSClErUN2CwIP4++s2dqzljxL7KuJx9AcUxQ0I3MwzD
            qHGN0dFrJtABcLiEmFr5LycZBwIOdB8tk7LGn4ECAwEAAaNTMFEwHQYDVR0OBBYE
            FPLhmm76NbBUnQGXl/HsNFeN8qCuMB8GA1UdIwQYMBaAFPLhmm76NbBUnQGXl/Hs
            NFeN8qCuMA8GA1UdEwEB/wQFMAMBAf8wDQYJKoZIhvcNAQELBQADggEBAAOmxGNA
            azI7Fksa2aXLs13FyZuXARpm3isPCmf27ZjGb4rmH0WPwTBcMiWX3t2x7vkoAyrh
            coE8/N16ZDgE1OO7YuyRIygxbvvvI9QxwPZuom18XpvntNC357rSxf/q2++nJ17G
            TdcJbSsRLoVZPLaBHQREYYfVxfF4DoIQ7CJ710TeKd4BdakoeUf9Ctj0TMu9RxCb
            5AVay1fdnjEOUutlwLoVOwR+w9ebET9DbkoECoNUMh3+17uva8vY0O6jl3b8Ejap
            5WtuFQ9FUNq+s/lQHWzOG+c17ILIvOvCoKbbxp23sC1WkYft5Rjqag+T5KKGAjHJ
            PS7kRyKuiWXNaJs=
            -----END CERTIFICATE-----
        """.trimIndent()

        assertTrue(CertificatePinning.matches(expected, pem, 0x200L))
        assertFalse(CertificatePinning.matches("sha256:" + "0".repeat(64), pem, 0x200L))
    }
}
