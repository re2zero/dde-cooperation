// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.deepin.assistant.debug

import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.Log
import androidx.appcompat.app.AppCompatActivity
import com.deepin.assistant.control.ControlSessionController
import com.deepin.assistant.control.ControlSessionCoordinator
import com.deepin.assistant.control.ControlState
import com.deepin.assistant.utils.Utils
import com.deepin.cooperation.CooperationListener
import com.deepin.cooperation.JniCooperation

/**
 * Debug-only driver for the B4 tunnel verification. It connects to a PC
 * session, requests control after login and leaves the rest to the normal
 * ControlSessionCoordinator/RdpActivity path. Not part of the release APK.
 */
class ControlE2EActivity : AppCompatActivity() {
    private val jni = JniCooperation()
    private val mainHandler = Handler(Looper.getMainLooper())
    private var controlRequested = false
    private var cyclesRequested = 0
    private var cyclesStarted = 0
    private var cyclesCompleted = 0
    private var cycleDelayMs = 800L

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val pcIp = intent.getStringExtra(EXTRA_PC_IP) ?: "10.0.2.2"
        val pcPort = intent.getIntExtra(EXTRA_PC_PORT, DEFAULT_SESSION_PORT)
        val pin = intent.getStringExtra(EXTRA_PIN) ?: DEFAULT_PIN
        cyclesRequested = intent.getIntExtra(EXTRA_CYCLES, 0)
        cycleDelayMs = intent.getIntExtra(EXTRA_DELAY_MS, 800).toLong()
        // The emulator reaches the host through QEMU's user network; the PC
        // sees the session source as 127.0.0.1. Advertise that as the local IP
        // so 205/206 and the tunnel peer agree with the PC's socket address.
        val selfIp = intent.getStringExtra(EXTRA_SELF_IP) ?: "127.0.0.1"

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
                        // The harness has no VNC client; emulate the PC
                        // reopening its cast window so the cycle can proceed.
                        mainHandler.postDelayed({
                            Log.i(TAG, "SIMULATED_CAST_CLIENT $cyclesStarted")
                            ControlSessionCoordinator.onCastClientConnected()
                        }, cycleDelayMs / 2)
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
                if (result == JniCooperation.CONNECT_STATUS_FALSE) {
                    runOnUiThread { ControlSessionCoordinator.onSessionDisconnected() }
                }
            }

            override fun onAsyncRpcResult(type: Int, response: String) {
                Log.i(TAG, "onAsyncRpcResult type=$type response=$response")
                runOnUiThread {
                    when (type) {
                        JniCooperation.RPC_APPLY_LOGIN -> {
                            if (!controlRequested && !response.isNullOrEmpty())
                                startControl()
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
        jni.initNative(selfIp)
        val result = jni.connectRemote(pcIp, pcPort, pin)
        Log.i(TAG, "connectRemote($pcIp:$pcPort) = $result")
        if (result < 0)
            finish()
    }

    private fun startControl() {
        if (!controlRequested) {
            cyclesStarted = 1
        } else {
            cyclesStarted++
        }
        controlRequested = true
        val deviceName = Utils.getDeviceName(this) ?: "phone"
        // There is no real VNC server in this debug driver, but the switch-back
        // path is exactly what B5 exercises, so pretend we were casting.
        Log.i(TAG, "requestControl cycle=$cyclesStarted device=$deviceName")
        if (!ControlSessionCoordinator.requestControl(deviceName, wasCasting = true)) {
            Log.e(TAG, "requestControl was rejected locally")
            return
        }
    }

    companion object {
        private const val TAG = "ControlE2E"
        private const val EXTRA_PC_IP = "pc_ip"
        private const val EXTRA_PC_PORT = "pc_port"
        private const val EXTRA_PIN = "pin"
        private const val EXTRA_SELF_IP = "self_ip"
        private const val EXTRA_CYCLES = "cycles"
        private const val EXTRA_DELAY_MS = "delay_ms"
        private const val DEFAULT_SESSION_PORT = 51598
        private const val DEFAULT_PIN = "515616"
    }
}
