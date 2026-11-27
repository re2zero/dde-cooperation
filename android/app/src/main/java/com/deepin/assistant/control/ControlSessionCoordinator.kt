// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.deepin.assistant.control

import android.content.Context
import android.content.Intent
import android.net.ConnectivityManager
import android.net.Network
import android.os.Handler
import android.os.Looper
import android.util.Log
import com.deepin.assistant.services.MainService
import com.deepin.assistant.ui.activity.RdpActivity
import com.deepin.cooperation.JniCooperation
import com.google.gson.JsonObject
import com.google.gson.JsonParser
import java.lang.ref.WeakReference
import java.util.UUID

/**
 * Phone side of the 205-208 control protocol.
 *
 * <p>The state machine is intentionally split from Android so it can be
 * exercised by JVM unit tests: [ControlSessionController] takes JNI, capture,
 * launcher and scheduler seams; the [ControlSessionCoordinator] singleton wires
 * them to the real application.</p>
 */
enum class ControlState {
    IDLE,
    CAST,
    PENDING,
    STARTING,
    CONTROLLING,
    RECONNECT_WAIT,
    STOPPING,
    CAST_RESUMING,
}

object ControlError {
    const val OK = 0
    const val BUSY = 1
    const val REJECTED = 2
    const val DISABLED = 3
    const val UNSUPPORTED = 4
    const val INTERNAL = 5
    const val TIMEOUT = 6
    const val AUTH_FAILED = 7
    const val TLS_FAILED = 8
    const val TUNNEL_UNAVAILABLE = 9
    const val NO_DISPLAY = 10
    const val PROTOCOL_ERROR = 11
    const val SESSION_LOST = 12
    const val ALREADY_ACTIVE = 13
    const val RESOLUTION_UNSUPPORTED = 14
    const val CANCELED = 15
}

object ControlStage {
    const val APPLY = "apply"
    const val STARTING = "starting"
    const val CONNECTING = "connecting"
    const val ACTIVE = "active"
}

object ControlReason {
    const val SWITCH_BACK = "switch_back"
    const val SESSION_END = "session_end"
}

/** Parsed 206/207/208 payload. */
data class ControlMessage(
    val version: Int,
    val flag: Int,
    val controlId: String,
    val service: String,
    val username: String,
    val password: String,
    val certFingerprint: String,
    val width: Int,
    val height: Int,
    val fps: Int,
    val expiresAt: Long,
    val error: Int,
    val reason: String,
    val stage: String,
) {
    fun isAccepted(now: Long): Boolean {
        if (version != PROTOCOL_VERSION) return false
        if (flag != REPLY_ACCEPT || error != ControlError.OK) return false
        if (service != RDP_SERVICE) return false
        if (username.isEmpty() || password.isEmpty()) return false
        if (!ControlMessages.isValidFingerprint(certFingerprint)) return false
        if (width !in 1..MAX_WIDTH || height !in 1..MAX_HEIGHT) return false
        if (fps !in 1..MAX_FPS) return false
        return expiresAt > now
    }

    companion object {
        const val PROTOCOL_VERSION = 1
        const val RDP_SERVICE = "rdp"
        const val REPLY_ACCEPT = 30
        const val REPLY_REJECT = 32
        const val MAX_WIDTH = 2560
        const val MAX_HEIGHT = 1440
        const val MAX_FPS = 120
    }
}

data class RdpSessionInfo(
    val controlId: String,
    val host: String,
    val port: Int,
    val username: String,
    val password: String,
    val certFingerprint: String,
    val width: Int,
    val height: Int,
    val fps: Int,
)

object ControlMessages {
    private val controlIdPattern =
        Regex("^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$")
    private val fingerprintPattern = Regex("^sha256:[0-9a-f]{64}$")

    fun isValidControlId(id: String): Boolean = controlIdPattern.matches(id)

    fun isValidFingerprint(value: String): Boolean = fingerprintPattern.matches(value)

    fun isValidReason(reason: String): Boolean =
        reason == "switch_back" || reason == "user" || reason == "cast_resume" ||
            reason == "session_end" || reason == "timeout"

    fun isValidStage(stage: String): Boolean =
        stage == ControlStage.APPLY || stage == ControlStage.STARTING ||
            stage == ControlStage.CONNECTING || stage == ControlStage.ACTIVE

    fun isValidError(error: Int): Boolean = error in ControlError.OK..ControlError.CANCELED

    fun parse(json: String): ControlMessage? {
        if (json.isBlank() || json.toByteArray(Charsets.UTF_8).size > 16 * 1024) return null
        val obj = try {
            JsonParser.parseString(json) as? JsonObject
        } catch (e: Exception) {
            null
        } ?: return null

        fun str(name: String): String =
            if (obj.has(name) && obj.get(name).isJsonPrimitive) obj.get(name).asString else ""

        fun int(name: String, default: Int = 0): Int =
            if (obj.has(name) && obj.get(name).isJsonPrimitive) {
                try {
                    obj.get(name).asInt
                } catch (e: Exception) {
                    default
                }
            } else {
                default
            }

        fun long(name: String, default: Long = 0L): Long =
            if (obj.has(name) && obj.get(name).isJsonPrimitive) {
                try {
                    obj.get(name).asLong
                } catch (e: Exception) {
                    default
                }
            } else {
                default
            }

        return ControlMessage(
            version = int("v", -1),
            flag = int("flag", -1),
            controlId = str("controlId"),
            service = str("service"),
            username = str("username"),
            password = str("password"),
            certFingerprint = str("certFingerprint"),
            width = int("width"),
            height = int("height"),
            fps = int("fps", 30),
            expiresAt = long("expiresAt"),
            error = int("error", -1),
            reason = str("reason"),
            stage = str("stage"),
        )
    }
}

class ControlSessionController(
    private val jni: Jni,
    private val capture: Capture,
    private val launcher: Launcher,
    private val scheduler: Scheduler,
    private val tunnelPort: (String) -> Int = { 0 },
    // Whether the PC's VNC client is currently connected. After a control
    // session the window is closed, so switch-back waits for it to return.
    private val castClientActive: () -> Boolean = { false },
    // Number of VNC clients on the phone's cast server. An unrelated client
    // that was already connected must not be mistaken for the PC window
    // reopening, so switch-back compares against a baseline instead of using
    // the raw count.
    private val castClientCount: () -> Int = { if (castClientActive()) 1 else 0 },
    // expiresAt is Unix epoch milliseconds (see protocol.md).
    private val clock: () -> Long = { System.currentTimeMillis() },
    private val idGenerator: () -> String = { UUID.randomUUID().toString() },
) {
    interface Jni {
        fun requestControl(controlId: String, flag: Int): Boolean
        fun stopControl(controlId: String, reason: String)
        fun cancelControl(controlId: String, error: Int, stage: String)
        fun sendProjection(deviceName: String, vncPort: Int, flag: Int)
        fun startTunnelForward(service: String): Int
        fun stopTunnelForward(service: String)
        fun disconnectRemote()
    }

    interface Capture {
        fun pause()
        fun resume()
    }

    interface Launcher {
        fun launchRdp(info: RdpSessionInfo)
        fun finishRdp()
    }

    interface Scheduler {
        fun postDelayed(token: String, delayMs: Long, action: () -> Unit)
        fun cancel(token: String?)
    }

    interface Listener {
        fun onStateChanged(state: ControlState)
        fun onError(error: Int, stage: String)
        // Cast did not come back within the 10 s switch-back window.
        fun onCastResumeFailed() {}
    }

    var listener: Listener? = null

    var state: ControlState = ControlState.IDLE
        private set

    var controlId: String? = null
        private set

    private var deviceName: String? = null
    private var wasCasting = false
    private var capturePaused = false
    private var tunnelStarted = false
    // VNC clients connected when the PC's cast window closed, and whether a
    // new one arrived during the switch-back window.
    private var castClientBaseline = 0
    private var castClientReconnected = false
    // Set once the PC accepts a 206 in this session; later 205s use ASK_QUIET.
    private var controlGrantedInSession = false

    private companion object {
        const val TAG = "ControlSession"
        const val TIMER_RESULT = "result"
        const val TIMER_CONNECT = "connect"
        const val TIMER_RECONNECT = "reconnect"
        const val TIMER_CAST = "cast"
        const val RESULT_TIMEOUT_MS = 60_000L
        const val CONNECT_TIMEOUT_MS = 5_000L
        const val RECONNECT_WINDOW_MS = 10_000L
        const val CAST_RESUME_TIMEOUT_MS = 10_000L
        const val VNC_PORT = 5900
        const val ASK_NEEDCONFIRM = 10
        const val ASK_QUIET = 12

        // Wire masks; kept local so JVM unit tests never load the JNI class.
        const val RPC_APPLY_CONTROL = 205
        const val RPC_APPLY_CONTROL_RESULT = 206
        const val RPC_APPLY_CONTROL_STOP = 207
        const val RPC_APPLY_CONTROL_CANCELED = 208
    }

    fun setCasting(casting: Boolean) {
        if (state == ControlState.IDLE || state == ControlState.CAST) {
            state = if (casting) ControlState.CAST else ControlState.IDLE
            listener?.onStateChanged(state)
        }
    }

    fun requestControl(deviceName: String, wasCasting: Boolean): Boolean {
        if (state != ControlState.IDLE && state != ControlState.CAST) {
            Log.w(TAG, "requestControl ignored in state $state")
            return false
        }

        val id = idGenerator()
        this.controlId = id
        this.deviceName = deviceName
        this.wasCasting = wasCasting
        setState(ControlState.PENDING)

        // D9: the first control in a session asks for confirmation; after the
        // PC granted one, ASK_QUIET skips the dialog.
        val flag = if (controlGrantedInSession) ASK_QUIET else ASK_NEEDCONFIRM
        Log.i(TAG, "request 205 controlId=$id flag=$flag casting=$wasCasting")
        if (!jni.requestControl(id, flag)) {
            fail(ControlError.UNSUPPORTED, ControlStage.APPLY)
            return false
        }

        scheduler.postDelayed(TIMER_RESULT, RESULT_TIMEOUT_MS) {
            if (state == ControlState.PENDING) {
                fail(ControlError.TIMEOUT, ControlStage.APPLY)
            }
        }
        return true
    }

    fun onRpcResult(type: Int, response: String) {
        when (type) {
            RPC_APPLY_CONTROL -> onApplyResponse(response)
            RPC_APPLY_CONTROL_RESULT -> onControlResult(response)
            RPC_APPLY_CONTROL_STOP -> onPeerStop(response)
            RPC_APPLY_CONTROL_CANCELED -> onPeerCanceled(response)
            else -> Unit
        }
    }

    fun onRdpConnected(id: String) {
        if (controlId != id) return
        if (state != ControlState.STARTING && state != ControlState.RECONNECT_WAIT) return

        scheduler.cancel(TIMER_CONNECT)
        scheduler.cancel(TIMER_RECONNECT)
        // The PC closes its cast window now (RDP client up). Remember how many
        // VNC clients existed so only a later reconnection counts as the cast
        // window coming back.
        castClientBaseline = castClientCount()
        castClientReconnected = false
        setState(ControlState.CONTROLLING)
    }

    fun onRdpDisconnected(id: String, error: Int) {
        if (controlId != id) return

        when (state) {
            ControlState.CONTROLLING -> {
                setState(ControlState.RECONNECT_WAIT)
                scheduler.postDelayed(TIMER_RECONNECT, RECONNECT_WINDOW_MS) {
                    if (state == ControlState.RECONNECT_WAIT) {
                        fail(ControlError.SESSION_LOST, ControlStage.ACTIVE)
                    }
                }
            }

            ControlState.RECONNECT_WAIT -> {
                // The activity gave up reconnecting.
                fail(if (error != ControlError.OK) error else ControlError.SESSION_LOST,
                    ControlStage.ACTIVE)
            }

            ControlState.STARTING -> {
                fail(if (error != ControlError.OK) error else ControlError.AUTH_FAILED,
                    ControlStage.CONNECTING)
            }

            else -> Unit
        }
    }

    fun switchBackToCast() {
        val id = controlId ?: return
        if (state == ControlState.IDLE || state == ControlState.STOPPING ||
            state == ControlState.CAST_RESUMING
        ) {
            return
        }

        // The PC closes its cast window when the RDP client connects, so a
        // switch-back from Controlling/ReconnectWait must wait for the VNC
        // client to reconnect before declaring the cast resumed.
        val waitForCast = state == ControlState.CONTROLLING ||
            state == ControlState.RECONNECT_WAIT
        scheduler.cancel(TIMER_RESULT)
        scheduler.cancel(TIMER_CONNECT)
        scheduler.cancel(TIMER_RECONNECT)
        setState(ControlState.STOPPING)
        castClientReconnected = false

        jni.stopControl(id, ControlReason.SWITCH_BACK)
        launcher.finishRdp()
        stopTunnelIfNeeded()
        controlId = null
        finishStopping(waitForCast)
    }

    /**
     * The default network disappeared while a control session was active.
     * There is no session heartbeat on this path, so close the tunnel and let
     * the UI fall back instead of showing a frozen remote desktop.
     */
    fun onNetworkLost() {
        val stage = if (state == ControlState.PENDING) ControlStage.APPLY else ControlStage.ACTIVE
        when (state) {
            ControlState.PENDING, ControlState.STARTING, ControlState.CONTROLLING,
            ControlState.RECONNECT_WAIT ->
                // The session is gone, so no 201 can be delivered; resume
                // local capture and drop the control state.
                fail(ControlError.SESSION_LOST, stage, sendCancel = false, resumeCast = false)
            else -> return
        }
        jni.disconnectRemote()
    }

    fun onSessionDisconnected() {
        scheduler.cancel(TIMER_RESULT)
        scheduler.cancel(TIMER_CONNECT)
        scheduler.cancel(TIMER_RECONNECT)
        scheduler.cancel(TIMER_CAST)
        launcher.finishRdp()
        stopTunnelIfNeeded()
        resumeCaptureOnly()
        controlId = null
        controlGrantedInSession = false
        setState(ControlState.IDLE)
    }

    private fun onApplyResponse(response: String) {
        if (state != ControlState.PENDING) return
        if (response.isBlank()) {
            // Old PC: the session layer answers an unknown mask with an empty body.
            // The request was never queued, so no 208 is sent.
            fail(ControlError.UNSUPPORTED, ControlStage.APPLY, sendCancel = false)
            return
        }

        val flag: Int
        val error: Int
        try {
            val json = JsonParser.parseString(response) as JsonObject
            flag = json.get("flag").asInt
            error = json.get("error")?.asInt ?: 0
        } catch (e: Exception) {
            fail(ControlError.PROTOCOL_ERROR, ControlStage.APPLY, sendCancel = false)
            return
        }

        when (flag) {
            20 -> Unit // DO_WAIT: the PC is showing its confirmation dialog.
            14 -> fail(ControlError.CANCELED, ControlStage.APPLY, sendCancel = false) // ASK_CANCELED
            22 -> fail(
                // DO_DONE: the request was not queued; the body carries why.
                if (error != ControlError.OK && ControlMessages.isValidError(error)) {
                    error
                } else {
                    ControlError.PROTOCOL_ERROR
                },
                ControlStage.APPLY,
                sendCancel = false
            )
            else -> fail(ControlError.PROTOCOL_ERROR, ControlStage.APPLY, sendCancel = false)
        }
    }

    private fun onControlResult(response: String) {
        if (state != ControlState.PENDING) return

        val message = ControlMessages.parse(response)
        if (message == null || message.controlId != controlId ||
            message.version != ControlMessage.PROTOCOL_VERSION || !ControlMessages.isValidError(
                message.error
            )
        ) {
            fail(ControlError.PROTOCOL_ERROR, ControlStage.APPLY)
            return
        }

        if (message.flag == ControlMessage.REPLY_REJECT) {
            fail(
                if (message.error != ControlError.OK) message.error else ControlError.REJECTED,
                ControlStage.APPLY,
                sendCancel = false
            )
            return
        }

        if (!message.isAccepted(clock())) {
            fail(ControlError.PROTOCOL_ERROR, ControlStage.APPLY)
            return
        }

        // The PC granted control for this session: subsequent 205s may use
        // ASK_QUIET even if this attempt fails later.
        controlGrantedInSession = true
        scheduler.cancel(TIMER_RESULT)
        setState(ControlState.STARTING)
        capture.pause()
        capturePaused = true

        // The RDP server lives on the PC loopback; the phone reaches it through
        // the session tunnel, one local forward per accepted control session.
        val localPort = tunnelPort(ControlMessage.RDP_SERVICE)
        if (localPort <= 0) {
            fail(ControlError.TUNNEL_UNAVAILABLE, ControlStage.STARTING)
            return
        }
        tunnelStarted = true

        scheduler.postDelayed(TIMER_CONNECT, CONNECT_TIMEOUT_MS) {
            if (state == ControlState.STARTING) {
                fail(ControlError.TIMEOUT, ControlStage.CONNECTING)
            }
        }

        launcher.launchRdp(
            RdpSessionInfo(
                controlId = message.controlId,
                host = "127.0.0.1",
                port = localPort,
                username = message.username,
                password = message.password,
                certFingerprint = message.certFingerprint,
                width = message.width,
                height = message.height,
                fps = message.fps,
            )
        )
    }

    private fun onPeerStop(response: String) {
        val message = ControlMessages.parse(response) ?: return
        if (message.controlId != controlId || message.version != ControlMessage.PROTOCOL_VERSION) return
        if (message.flag != 12 || !ControlMessages.isValidReason(message.reason)) return
        if (state == ControlState.IDLE || state == ControlState.STOPPING) return

        // The PC ended the control session on its side; fall back to casting.
        val waitForCast = state == ControlState.CONTROLLING ||
            state == ControlState.RECONNECT_WAIT
        scheduler.cancel(TIMER_RESULT)
        scheduler.cancel(TIMER_CONNECT)
        scheduler.cancel(TIMER_RECONNECT)
        castClientReconnected = false
        launcher.finishRdp()
        stopTunnelIfNeeded()
        controlId = null
        finishStopping(waitForCast)
    }

    private fun onPeerCanceled(response: String) {
        val message = ControlMessages.parse(response) ?: return
        if (message.controlId != controlId || message.version != ControlMessage.PROTOCOL_VERSION) return
        if (message.flag != 12 || !ControlMessages.isValidError(message.error) ||
            !ControlMessages.isValidStage(message.stage)
        ) {
            return
        }

        fail(message.error, message.stage, sendCancel = false)
    }

    private fun fail(
        error: Int,
        stage: String,
        sendCancel: Boolean = true,
        resumeCast: Boolean = true,
    ) {
        val id = controlId
        if (state == ControlState.IDLE || state == ControlState.STOPPING) return

        val waitForCast = state == ControlState.CONTROLLING ||
            state == ControlState.RECONNECT_WAIT
        scheduler.cancel(TIMER_RESULT)
        scheduler.cancel(TIMER_CONNECT)
        scheduler.cancel(TIMER_RECONNECT)
        castClientReconnected = false

        if (sendCancel && id != null) {
            jni.cancelControl(id, error, stage)
        }

        launcher.finishRdp()
        stopTunnelIfNeeded()
        controlId = null
        if (resumeCast) {
            // Failure fallback: the PC keeps (or reopens) the cast window and
            // the phone returns to casting when it is back.
            finishStopping(waitForCast)
        } else {
            resumeCaptureOnly()
            setState(ControlState.IDLE)
        }
        listener?.onError(error, stage)
    }

    private fun stopTunnelIfNeeded() {
        if (!tunnelStarted) return
        tunnelStarted = false
        jni.stopTunnelForward(ControlMessage.RDP_SERVICE)
    }

    private fun resumeCaptureOnly() {
        if (!capturePaused) return
        capturePaused = false
        capture.resume()
    }

    private fun finishStopping(waitForCast: Boolean) {
        resumeCaptureOnly()
        if (!wasCasting) {
            setState(ControlState.IDLE)
            return
        }

        if (!waitForCast) {
            // The PC never closed its cast window (control failed before the
            // RDP client connected); resuming capture is enough.
            setState(ControlState.CAST)
            return
        }

        // Switch-back: the PC stopped control and must reopen the cast window.
        // 201 ASK_QUIET skips its confirmation dialog (D10).
        val name = deviceName
        if (!name.isNullOrEmpty()) {
            jni.sendProjection(name, VNC_PORT, ASK_QUIET)
        }
        if (castClientReconnected || castClientCount() > castClientBaseline) {
            setState(ControlState.CAST)
            return
        }

        setState(ControlState.CAST_RESUMING)
        scheduler.postDelayed(TIMER_CAST, CAST_RESUME_TIMEOUT_MS) {
            if (state == ControlState.CAST_RESUMING) {
                setState(ControlState.IDLE)
                listener?.onCastResumeFailed()
            }
        }
    }

    /** The PC's cast client reconnected; switch-back is complete. */
    fun onCastClientConnected() {
        if (state != ControlState.STOPPING && state != ControlState.CAST_RESUMING) return
        castClientReconnected = true
        if (state != ControlState.CAST_RESUMING) return
        scheduler.cancel(TIMER_CAST)
        setState(ControlState.CAST)
    }

    private fun setState(newState: ControlState) {
        if (state == newState) return
        state = newState
        Log.i(TAG, "state -> $newState")
        listener?.onStateChanged(newState)
    }
}

/**
 * The 206 payload carries no RDP port: the phone gets it from the session
 * tunnel by forwarding the `rdp` service to a loopback port (B4).
 */

object ControlSessionCoordinator {
    private const val TAG = "ControlSession"
    private const val VNC_PORT = 5900

    private val mainHandler = Handler(Looper.getMainLooper())
    private var appContext: Context? = null
    private var activityRef: WeakReference<RdpActivity>? = null
    private var externalListener: ControlSessionController.Listener? = null
    private var networkCallbackRegistered = false

    private val scheduler = object : ControlSessionController.Scheduler {
        private val runnables = HashMap<String, Runnable>()

        override fun postDelayed(token: String, delayMs: Long, action: () -> Unit) {
            cancel(token)
            val runnable = Runnable { runnables.remove(token); action() }
            runnables[token] = runnable
            mainHandler.postDelayed(runnable, delayMs)
        }

        override fun cancel(token: String?) {
            token ?: return
            runnables.remove(token)?.let { mainHandler.removeCallbacks(it) }
        }
    }

    private val jni = object : ControlSessionController.Jni {
        private val bridge = JniCooperation()

        override fun requestControl(controlId: String, flag: Int): Boolean =
            bridge.requestControl(controlId, flag)

        override fun stopControl(controlId: String, reason: String) =
            bridge.stopControl(controlId, reason)

        override fun cancelControl(controlId: String, error: Int, stage: String) =
            bridge.cancelControl(controlId, error, stage)

        override fun sendProjection(deviceName: String, vncPort: Int, flag: Int) =
            bridge.sendProjectionWithFlag(deviceName, vncPort, flag)

        override fun startTunnelForward(service: String): Int =
            bridge.startTunnelForward(service)

        override fun stopTunnelForward(service: String) =
            bridge.stopTunnelForward(service)

        override fun disconnectRemote() = bridge.disconnectRemote()
    }

    private val capture = object : ControlSessionController.Capture {
        override fun pause() {
            MainService.pauseCaptureForControl()
        }

        override fun resume() {
            MainService.resumeCaptureAfterControl()
        }
    }

    private val launcher = object : ControlSessionController.Launcher {
        override fun launchRdp(info: RdpSessionInfo) {
            val context = appContext ?: return
            val intent = Intent(context, RdpActivity::class.java).apply {
                addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                putExtra(RdpActivity.EXTRA_CONTROL_ID, info.controlId)
                putExtra(RdpActivity.EXTRA_RDP_HOST, info.host)
                putExtra(RdpActivity.EXTRA_RDP_PORT, info.port)
                putExtra(RdpActivity.EXTRA_RDP_USER, info.username)
                putExtra(RdpActivity.EXTRA_RDP_PASSWORD, info.password)
                putExtra(RdpActivity.EXTRA_RDP_CERT_FINGERPRINT, info.certFingerprint)
                putExtra(RdpActivity.EXTRA_RDP_WIDTH, info.width)
                putExtra(RdpActivity.EXTRA_RDP_HEIGHT, info.height)
                putExtra(RdpActivity.EXTRA_RDP_FPS, info.fps)
            }
            context.startActivity(intent)
        }

        override fun finishRdp() {
            activityRef?.get()?.let { activity ->
                if (!activity.isFinishing) {
                    activity.finish()
                }
            }
        }
    }

    private val controller =
        ControlSessionController(jni, capture, launcher, scheduler, tunnelPort = { service ->
            jni.startTunnelForward(service)
        }, castClientCount = { MainService.vncClientCount() }).apply {
        listener = object : ControlSessionController.Listener {
            override fun onStateChanged(state: ControlState) {
                externalListener?.onStateChanged(state)
            }

            override fun onError(error: Int, stage: String) {
                Log.w(TAG, "control error $error at $stage")
                externalListener?.onError(error, stage)
            }

            override fun onCastResumeFailed() {
                Log.w(TAG, "cast did not resume within the switch-back window")
                externalListener?.onCastResumeFailed()
            }
        }
    }

    fun init(context: Context, listener: ControlSessionController.Listener? = null) {
        appContext = context.applicationContext
        this.externalListener = listener
        registerNetworkCallback()
    }

    fun setListener(listener: ControlSessionController.Listener?) {
        this.externalListener = listener
    }

    // A lost default network never reaches the session socket promptly (no
    // heartbeat on this path), so react to the framework event and tear the
    // tunnel down before the UI looks frozen.
    private fun registerNetworkCallback() {
        val context = appContext ?: return
        if (networkCallbackRegistered) return
        val manager = context.getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager
            ?: return
        try {
            manager.registerDefaultNetworkCallback(object : ConnectivityManager.NetworkCallback() {
                override fun onLost(network: Network) {
                    mainHandler.post { controller.onNetworkLost() }
                }
            })
            networkCallbackRegistered = true
        } catch (e: Exception) {
            Log.w(TAG, "registerDefaultNetworkCallback failed", e)
        }
    }

    fun attachRdpActivity(activity: RdpActivity) {
        activityRef = WeakReference(activity)
    }

    fun detachRdpActivity(activity: RdpActivity) {
        if (activityRef?.get() === activity) {
            activityRef = null
        }
    }

    fun setCasting(casting: Boolean) = controller.setCasting(casting)

    fun requestControl(deviceName: String, wasCasting: Boolean = MainService.isServerActive()): Boolean {
        return controller.requestControl(deviceName, wasCasting)
    }

    fun onRpcResult(type: Int, response: String) {
        mainHandler.post { controller.onRpcResult(type, response) }
    }

    fun onRdpConnected(controlId: String) {
        mainHandler.post { controller.onRdpConnected(controlId) }
    }

    fun onRdpDisconnected(controlId: String, error: Int) {
        mainHandler.post { controller.onRdpDisconnected(controlId, error) }
    }

    fun switchBackToCast() {
        mainHandler.post { controller.switchBackToCast() }
    }

    // Called by MainService when the PC's cast client connects; only the
    // switch-back wait reacts to it.
    fun onCastClientConnected() {
        mainHandler.post { controller.onCastClientConnected() }
    }

    fun onSessionDisconnected() {
        mainHandler.post { controller.onSessionDisconnected() }
    }

    fun isControlling(): Boolean = controller.state == ControlState.CONTROLLING

    fun getState(): ControlState = controller.state

    fun getControlId(): String? = controller.controlId

    fun vncPort(): Int = VNC_PORT
}
