// SPDX-FileCopyrightText: 2024 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.deepin.cooperation

import android.util.Log

class JniCooperation {
    private val TAG = "JniCooperation"

    private var listener: CooperationListener? = null


    /**
     * Native methods that are implemented by the 'cooperation' native library,
     * which is packaged with this application.
     */
    external fun nativeVersion(): String
    external fun initNative(ip: String)
    external fun setStorageFolder(rootPath: String, dirName: String)
    // 应用私有目录，用于生成会话 TLS 证书；必须在连接前设置。
    external fun setCacheDir(path: String)
    external fun setDeviceName(nickName: String)
    external fun connectRemote(ip: String, port: Int, pin: String): Int
    external fun disconnectRemote()
    external fun scanConnect(width: Int, height: Int)
    external fun sendProjectionWithFlag(niceName: String, vncPort: Int, flag: Int)
    // 首次投屏保持 ASK_NEEDCONFIRM；控制切回投屏由协调器传 ASK_QUIET。
    fun sendProjection(niceName: String, vncPort: Int) =
        sendProjectionWithFlag(niceName, vncPort, ASK_NEEDCONFIRM)
    external fun stopProjection(niceName: String)
    external fun getStatus(): Int

    // 手机控制 PC（205-208）；隧道本地转发见 startTunnelForward。
    external fun requestControl(controlId: String, flag: Int): Boolean
    external fun stopControl(controlId: String, reason: String)
    external fun cancelControl(controlId: String, error: Int, stage: String)
    // 隧道本地端口；0 表示会话未连接或服务不允许。
    external fun startTunnelForward(service: String): Int
    external fun stopTunnelForward(service: String)

    companion object {
        // RPC 请求的类型，两端一致，不可随意变化
        const val RPC_APPLY_LOGIN = 1000 // 连接登录请求
        const val RPC_APPLY_SCAN_CONNECT = 200 // 扫码登录
        const val RPC_APPLY_PROJECTION = 201   // 投屏申请
        const val RPC_APPLY_PROJECTION_RESULT = 202   // 投屏申请的结果
        const val RPC_APPLY_PROJECTION_STOP = 203   // 收到停止投屏事件
        const val RPC_APPLY_PROJECTION_CANCELED = 204   // 投屏申请被取消

        // 手机控制 PC
        const val RPC_APPLY_CONTROL = 205
        const val RPC_APPLY_CONTROL_RESULT = 206
        const val RPC_APPLY_CONTROL_STOP = 207
        const val RPC_APPLY_CONTROL_CANCELED = 208

        // ApplyFlag；201 首次投屏/二次控制用 10，切回投屏用 12。
        const val ASK_NEEDCONFIRM = 10
        const val ASK_QUIET = 12

        // android 自定义动作
        const val ACTION_PROJECTION_START = 51
        const val ACTION_PROJECTION_STOP = 52
        const val ACTION_PROJECTION_DISCONNECT = 53

        // 连接状态
        const val CONNECT_STATUS_SUCCESS = 2
        const val CONNECT_STATUS_FALSE = -1

        // Used to load the 'cooperation' library on application startup.
        init {
            System.loadLibrary("cooperation")
        }
    }

    fun registerListener(listener: CooperationListener) {
        this.listener = listener
    }


    fun onConnectChanged(result: Int, reason: String) {
        Log.d(TAG, "onConnectChanged: result $result reason:$reason")

        try {
            listener?.onConnectChanged(result, reason)
        } catch (e: Exception) {
            // instance probably null
            Log.e(TAG, "onClientConnected: error: $e")
        }
    }


    fun onAsyncRpcResult(type: Int, response: String) {
        // Log.d(TAG, "onAsyncRpcResult: type $type response: $response")

        try {
            listener?.onAsyncRpcResult(type, response)
        } catch (e: Exception) {
            // instance probably null
            Log.e(TAG, "onAsyncRpcResult: error: $e")
        }
    }
}