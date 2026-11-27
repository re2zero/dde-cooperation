// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.deepin.assistant.debug

import android.os.Bundle
import android.util.Log
import androidx.appcompat.app.AppCompatActivity
import com.deepin.assistant.control.ControlSessionCoordinator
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
    private var controlRequested = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val pcIp = intent.getStringExtra(EXTRA_PC_IP) ?: "10.0.2.2"
        val pcPort = intent.getIntExtra(EXTRA_PC_PORT, DEFAULT_SESSION_PORT)
        val pin = intent.getStringExtra(EXTRA_PIN) ?: DEFAULT_PIN
        // The emulator reaches the host through QEMU's user network; the PC
        // sees the session source as 127.0.0.1. Advertise that as the local IP
        // so 205/206 and the tunnel peer agree with the PC's socket address.
        val selfIp = intent.getStringExtra(EXTRA_SELF_IP) ?: "127.0.0.1"

        ControlSessionCoordinator.init(this)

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
        controlRequested = true
        val deviceName = Utils.getDeviceName(this) ?: "phone"
        Log.i(TAG, "requestControl device=$deviceName")
        if (!ControlSessionCoordinator.requestControl(deviceName))
            Log.e(TAG, "requestControl was rejected locally")
    }

    companion object {
        private const val TAG = "ControlE2E"
        private const val EXTRA_PC_IP = "pc_ip"
        private const val EXTRA_PC_PORT = "pc_port"
        private const val EXTRA_PIN = "pin"
        private const val EXTRA_SELF_IP = "self_ip"
        private const val DEFAULT_SESSION_PORT = 51598
        private const val DEFAULT_PIN = "515616"
    }
}
