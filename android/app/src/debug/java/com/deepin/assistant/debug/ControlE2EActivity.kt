// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.deepin.assistant.debug

import android.content.Intent
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.Display
import androidx.appcompat.app.AppCompatActivity
import androidx.preference.PreferenceManager
import com.deepin.assistant.control.ControlSessionController
import com.deepin.assistant.control.ControlSessionCoordinator
import com.deepin.assistant.control.ControlState
import com.deepin.assistant.services.Constants
import com.deepin.assistant.services.Defaults
import com.deepin.assistant.services.MainService
import com.deepin.assistant.utils.Utils
import com.deepin.cooperation.CooperationListener
import com.deepin.cooperation.JniCooperation

/**
 * Debug-only driver for the phone-control end-to-end checks. It connects to a
 * PC session, optionally starts the real VNC server and cast window, then
 * requests control and switches back for N cycles. Not part of the release APK.
 *
 * Real-cast mode (`--ez real_cast true`) exercises the actual cast window:
 * the PC's ScreenMirroringWindow reconnects to the phone's VNC server after
 * every switch-back instead of the driver simulating onCastClientConnected.
 */
class ControlE2EActivity : AppCompatActivity() {
    private val jni = JniCooperation()
    private val mainHandler = Handler(Looper.getMainLooper())
    private var controlRequested = false
    private var cyclesRequested = 0
    private var cyclesStarted = 0
    private var cyclesCompleted = 0
    private var cycleDelayMs = 800L
    private var realCast = false
    private var castRequested = false
    private var controlStartPending = false
    private var sessionReady = false
    private var lastPcIp = "10.0.2.2"
    private var lastPcPort = DEFAULT_SESSION_PORT
    private var lastPin = DEFAULT_PIN

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        begin(intent)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        begin(intent)
    }

    private fun begin(source: Intent?) {
        val intent = source ?: return
        // A new run replaces the previous one; otherwise delayed switch-back or
        // startControl callbacks would keep driving the old cycle count.
        mainHandler.removeCallbacksAndMessages(null)

        val pcIp = intent.getStringExtra(EXTRA_PC_IP) ?: "10.0.2.2"
        val pcPort = intent.getIntExtra(EXTRA_PC_PORT, DEFAULT_SESSION_PORT)
        val pin = intent.getStringExtra(EXTRA_PIN) ?: DEFAULT_PIN
        lastPcIp = pcIp
        lastPcPort = pcPort
        lastPin = pin
        cyclesRequested = intent.getIntExtra(EXTRA_CYCLES, 0)
        cycleDelayMs = intent.getIntExtra(EXTRA_DELAY_MS, 800).toLong()
        realCast = intent.getBooleanExtra(EXTRA_REAL_CAST, false)
        // The emulator reaches the host through QEMU's user network; the PC
        // sees the session source as 127.0.0.1. Advertise that as the local IP
        // so 205/206 and the tunnel peer agree with the PC's socket address.
        val selfIp = intent.getStringExtra(EXTRA_SELF_IP) ?: "127.0.0.1"

        controlRequested = false
        castRequested = false
        controlStartPending = false
        cyclesStarted = 0
        cyclesCompleted = 0
        ControlSessionCoordinator.onSessionDisconnected()

        ControlSessionCoordinator.init(this, object : ControlSessionController.Listener {
            override fun onStateChanged(state: ControlState) {
                Log.i(TAG, "state=$state started=$cyclesStarted completed=$cyclesCompleted")
                when (state) {
                    ControlState.CONTROLLING -> {
                        if (cyclesRequested > 0 && cyclesStarted <= cyclesRequested) {
                            mainHandler.postDelayed({
                                Log.i(TAG, "CYCLE_SWITCH_BACK $cyclesStarted")
                                ControlSessionCoordinator.switchBackToCast()
                            }, cycleDelayMs)
                        }
                    }

                    ControlState.CAST_RESUMING -> {
                        if (!realCast) {
                            // The harness has no VNC client; emulate the PC
                            // reopening its cast window so the cycle can proceed.
                            mainHandler.postDelayed({
                                Log.i(TAG, "SIMULATED_CAST_CLIENT $cyclesStarted")
                                ControlSessionCoordinator.onCastClientConnected()
                            }, cycleDelayMs / 2)
                        }
                    }

                    ControlState.CAST -> {
                        cyclesCompleted = cyclesStarted
                        if (cyclesRequested > 0 && cyclesStarted < cyclesRequested) {
                            mainHandler.postDelayed({ startControl() }, cycleDelayMs)
                        } else if (cyclesStarted > 0) {
                            Log.i(TAG, "CYCLES_DONE $cyclesCompleted")
                        }
                    }

                    else -> Unit
                }
            }

            override fun onError(error: Int, stage: String) {
                Log.e(TAG, "control error $error at $stage")
            }

            override fun onCastResumeFailed() {
                Log.e(TAG, "cast resume timed out")
            }
        })

        jni.registerListener(object : CooperationListener {
            override fun onConnectChanged(result: Int, reason: String) {
                Log.i(TAG, "onConnectChanged result=$result reason=$reason")
                sessionReady = result == JniCooperation.CONNECT_STATUS_SUCCESS
                if (result == JniCooperation.CONNECT_STATUS_FALSE) {
                    sessionReady = false
                    runOnUiThread { ControlSessionCoordinator.onSessionDisconnected() }
                }
            }

            override fun onAsyncRpcResult(type: Int, response: String) {
                Log.i(TAG, "onAsyncRpcResult type=$type response=$response")
                if ((type == JniCooperation.RPC_APPLY_LOGIN
                            || type == JniCooperation.RPC_APPLY_SCAN_CONNECT
                            || type == JniCooperation.RPC_APPLY_PROJECTION)
                    && response.isNullOrEmpty()) {
                    // The PC restarted or the session was replaced; the native
                    // layer does not reconnect known hosts by itself.
                    if (sessionReady) {
                        sessionReady = false
                        Log.i(TAG, "empty RPC response, reconnecting")
                        mainHandler.post { jni.connectRemote(lastPcIp, lastPcPort, lastPin) }
                    }
                    return
                }
                runOnUiThread {
                    when (type) {
                        JniCooperation.RPC_APPLY_LOGIN -> {
                            if (!controlRequested && !response.isNullOrEmpty()) {
                                if (realCast)
                                    startRealCast()
                                else
                                    startControl()
                            }
                        }

                        JniCooperation.RPC_APPLY_CONTROL,
                        JniCooperation.RPC_APPLY_CONTROL_RESULT,
                        JniCooperation.RPC_APPLY_CONTROL_STOP,
                        JniCooperation.RPC_APPLY_CONTROL_CANCELED ->
                            ControlSessionCoordinator.onRpcResult(type, response ?: "")
                    }
                }
            }
        })

        jni.setCacheDir(cacheDir.absolutePath)
        if (sessionReady) {
            Log.i(TAG, "reusing connected session")
            if (realCast)
                startRealCast()
            else
                startControl()
            return
        }
        jni.initNative(selfIp)
        val result = jni.connectRemote(pcIp, pcPort, pin)
        Log.i(TAG, "connectRemote($pcIp:$pcPort) = $result")
        if (result < 0)
            finish()
    }

    /** Announce the phone to the PC and start the real VNC cast server. */
    private fun startRealCast() {
        val metrics = Utils.getDisplayMetrics(this, Display.DEFAULT_DISPLAY)
        jni.scanConnect(metrics.widthPixels, metrics.heightPixels)
        Log.i(TAG, "scanConnect ${metrics.widthPixels}x${metrics.heightPixels}")

        // After a force-stop the accessibility service needs a moment to bind
        // again; MainService would otherwise open its enable-accessibility UI.
        // OnBootReceiver may already have started the VNC server.
        if (!MainService.isServerActive()) {
            mainHandler.postDelayed({ startCastService() }, 2000)
        } else {
            Log.i(TAG, "cast server already active")
        }
        waitForCastServer(deadlineMs = System.currentTimeMillis() + 90_000)
    }

    private fun startCastService() {
        val prefs = PreferenceManager.getDefaultSharedPreferences(this)
        val defaults = Defaults(this)
        val intent = Intent(this, MainService::class.java)
        intent.putExtra(
            MainService.EXTRA_PORT,
            prefs.getInt(Constants.PREFS_KEY_SETTINGS_PORT, defaults.port)
        )
        intent.putExtra(
            MainService.EXTRA_PASSWORD,
            prefs.getString(Constants.PREFS_KEY_SETTINGS_PASSWORD, defaults.password)
        )
        intent.putExtra(MainService.EXTRA_FILE_TRANSFER, false)
        intent.putExtra(MainService.EXTRA_VIEW_ONLY, false)
        intent.putExtra(MainService.EXTRA_SHOW_POINTERS, false)
        intent.putExtra(
            MainService.EXTRA_SCALING,
            prefs.getFloat(Constants.PREFS_KEY_SETTINGS_SCALING, defaults.scaling)
        )
        intent.putExtra(
            MainService.EXTRA_ACCESS_KEY,
            prefs.getString(Constants.PREFS_KEY_SETTINGS_ACCESS_KEY, defaults.accessKey)
        )
        intent.setAction(MainService.ACTION_START)
        Log.i(TAG, "starting MainService")
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            startForegroundService(intent)
        else
            startService(intent)
    }

    private fun waitForCastServer(deadlineMs: Long) {
        if (System.currentTimeMillis() > deadlineMs) {
            Log.e(TAG, "CAST_SERVER_TIMEOUT")
            return
        }
        if (!MainService.isServerActive()) {
            mainHandler.postDelayed({ waitForCastServer(deadlineMs) }, 500)
            return
        }

        if (!castRequested) {
            castRequested = true
            val deviceName = Utils.getDeviceName(this) ?: "phone"
            Log.i(TAG, "CAST_REQUESTED device=$deviceName")
            // First cast asks the PC to confirm; switch-back uses ASK_QUIET.
            jni.sendProjection(deviceName, VNC_PORT)
        }
        waitForCastWindow(deadlineMs)
    }

    private fun waitForCastWindow(deadlineMs: Long) {
        if (System.currentTimeMillis() > deadlineMs) {
            Log.e(TAG, "CAST_WINDOW_TIMEOUT")
            return
        }
        if (!MainService.hasVncClient()) {
            mainHandler.postDelayed({ waitForCastWindow(deadlineMs) }, 500)
            return
        }
        Log.i(TAG, "CAST_WINDOW_CONNECTED")
        if (!controlStartPending) {
            controlStartPending = true
            mainHandler.postDelayed({ startControl() }, cycleDelayMs)
        }
    }

    private fun startControl() {
        controlStartPending = false
        if (!controlRequested) {
            cyclesStarted = 1
        } else {
            cyclesStarted++
        }
        controlRequested = true
        val deviceName = Utils.getDeviceName(this) ?: "phone"
        // Real-cast mode always returns to cast; the non-real harness fakes it.
        Log.i(TAG, "requestControl cycle=$cyclesStarted device=$deviceName realCast=$realCast")
        if (!ControlSessionCoordinator.requestControl(deviceName, wasCasting = true)) {
            Log.e(TAG, "requestControl was rejected locally")
            return
        }
    }

    companion object {
        private const val TAG = "ControlE2E"
        private const val VNC_PORT = 5900
        private const val EXTRA_PC_IP = "pc_ip"
        private const val EXTRA_PC_PORT = "pc_port"
        private const val EXTRA_PIN = "pin"
        private const val EXTRA_SELF_IP = "self_ip"
        private const val EXTRA_CYCLES = "cycles"
        private const val EXTRA_DELAY_MS = "delay_ms"
        private const val EXTRA_REAL_CAST = "real_cast"
        private const val DEFAULT_SESSION_PORT = 51598
        private const val DEFAULT_PIN = "515616"
    }
}
