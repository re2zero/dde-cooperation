// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.deepin.assistant.ui.activity

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Rect
import android.graphics.drawable.BitmapDrawable
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import androidx.appcompat.app.AppCompatActivity
import com.deepin.assistant.R
import com.deepin.assistant.control.CertificatePinning
import com.deepin.assistant.control.ControlError
import com.deepin.assistant.control.ControlSessionCoordinator
import com.freerdp.freerdpcore.application.SessionState
import com.freerdp.freerdpcore.domain.BookmarkBase
import com.freerdp.freerdpcore.domain.ManualBookmark
import com.freerdp.freerdpcore.presentation.ScrollView2D
import com.freerdp.freerdpcore.presentation.SessionView
import com.freerdp.freerdpcore.services.LibFreeRDP
import com.freerdp.freerdpcore.utils.KeyboardMapper
import com.freerdp.freerdpcore.utils.Mouse

/**
 * RDP client activity for phone-control-PC.
 *
 * <p>Contract: the Intent extras are produced by
 * [ControlSessionCoordinator] from the 206 response. The password is kept in
 * memory only; it is never written to preferences or logs.</p>
 */
class RdpActivity : AppCompatActivity(), LibFreeRDP.UIEventListener, LibFreeRDP.EventListener,
    SessionView.SessionViewListener, KeyboardMapper.KeyProcessingListener {

    companion object {
        private const val TAG = "RdpActivity"

        const val EXTRA_CONTROL_ID = "control_id"
        const val EXTRA_RDP_HOST = "rdp_host"
        const val EXTRA_RDP_PORT = "rdp_port"
        const val EXTRA_RDP_USER = "rdp_user"
        const val EXTRA_RDP_PASSWORD = "rdp_password"
        const val EXTRA_RDP_CERT_FINGERPRINT = "rdp_cert_fingerprint"
        const val EXTRA_RDP_WIDTH = "rdp_width"
        const val EXTRA_RDP_HEIGHT = "rdp_height"
        const val EXTRA_RDP_FPS = "rdp_fps"

        private const val MAX_RECONNECT_ATTEMPTS = 3
        private const val RECONNECT_DELAY_MS = 500L
    }

    private lateinit var controlId: String
    private lateinit var rdpHost: String
    private var rdpPort: Int = 0
    private lateinit var rdpUser: String
    private lateinit var rdpPassword: String
    private lateinit var certFingerprint: String
    private var rdpWidth: Int = 0
    private var rdpHeight: Int = 0
    private var rdpFps: Int = 30

    private var session: SessionState? = null
    private var bitmap: Bitmap? = null
    private lateinit var sessionView: SessionView
    private lateinit var scrollView: ScrollView2D
    private lateinit var keyboardMapper: KeyboardMapper

    private val uiHandler = Handler(Looper.getMainLooper())
    private var closing = false
    private var tlsRejected = false
    private var reconnectAttempts = 0
    private var keyboardVisible = false
    // Graphics callbacks and the transport teardown run on different threads;
    // once the session is no longer live there is nothing safe to copy.
    @Volatile
    private var connected = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        if (!readIntent()) {
            Log.e(TAG, "missing RDP extras")
            finish()
            return
        }

        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        window.setFlags(
            WindowManager.LayoutParams.FLAG_FULLSCREEN,
            WindowManager.LayoutParams.FLAG_FULLSCREEN
        )
        setContentView(R.layout.activity_rdp)

        sessionView = findViewById(R.id.rdp_session_view)
        scrollView = findViewById(R.id.rdp_scroll_view)
        sessionView.setScaleGestureDetector(ScaleGestureDetector(this, PinchZoomListener()))
        sessionView.setSessionViewListener(this)
        sessionView.requestFocus()

        keyboardMapper = KeyboardMapper()
        keyboardMapper.init(this)
        keyboardMapper.reset(this)
        sessionView.setKeyProcessingListener(this)
        LibFreeRDP.setEventListener(this)

        findViewById<Button>(R.id.btn_rdp_keyboard).setOnClickListener { toggleKeyboard() }
        findViewById<Button>(R.id.btn_rdp_switch_back).setOnClickListener {
            ControlSessionCoordinator.switchBackToCast()
        }

        ControlSessionCoordinator.attachRdpActivity(this)
        hideSystemUi()
        connectSession()
    }

    private fun readIntent(): Boolean {
        val intent = intent ?: return false
        controlId = intent.getStringExtra(EXTRA_CONTROL_ID) ?: return false
        rdpHost = intent.getStringExtra(EXTRA_RDP_HOST) ?: return false
        rdpPort = intent.getIntExtra(EXTRA_RDP_PORT, 0)
        rdpUser = intent.getStringExtra(EXTRA_RDP_USER) ?: return false
        rdpPassword = intent.getStringExtra(EXTRA_RDP_PASSWORD) ?: return false
        certFingerprint = intent.getStringExtra(EXTRA_RDP_CERT_FINGERPRINT) ?: return false
        rdpWidth = intent.getIntExtra(EXTRA_RDP_WIDTH, 0)
        rdpHeight = intent.getIntExtra(EXTRA_RDP_HEIGHT, 0)
        rdpFps = intent.getIntExtra(EXTRA_RDP_FPS, 30)
        return rdpPort in 1..65535 && rdpWidth > 0 && rdpHeight > 0
    }

    private fun buildBookmark(): ManualBookmark {
        val bookmark = ManualBookmark()
        bookmark.hostname = rdpHost
        bookmark.port = rdpPort
        bookmark.username = rdpUser
        bookmark.password = rdpPassword
        bookmark.label = "phone-control"

        bookmark.screenSettings.setResolution(BookmarkBase.ScreenSettings.CUSTOM)
        bookmark.screenSettings.width = rdpWidth
        bookmark.screenSettings.height = rdpHeight
        bookmark.screenSettings.colors = 32

        // The PC shadow exposes TLS only; NLA/RDP security are disabled.
        bookmark.advancedSettings.security = 2
        bookmark.advancedSettings.redirectSound = 2
        bookmark.debugSettings.debugLevel = "ERROR"

        // B2 shadow runs RemoteFX; GFX/AVC444 stay off for 1080p/1440p.
        bookmark.performanceFlags.remoteFX = true
        bookmark.performanceFlags.gfx = false
        bookmark.performanceFlags.h264 = false
        bookmark.performanceFlags.wallpaper = false
        bookmark.performanceFlags.fullWindowDrag = false
        bookmark.performanceFlags.menuAnimations = false
        bookmark.performanceFlags.theming = false
        bookmark.performanceFlags.fontSmoothing = true
        bookmark.performanceFlags.desktopComposition = false
        return bookmark
    }

    private fun connectSession() {
        if (closing) return

        tlsRejected = false
        connected = false
        val instance = LibFreeRDP.newInstance(this)
        Log.i(TAG, "RDP connect: instance=$instance attempt=$reconnectAttempts")
        val newSession = SessionState(instance, buildBookmark())
        newSession.setUIEventListener(this)
        session = newSession
        LibFreeRDP.registerSession(newSession)

        Thread {
            try {
                if (!newSession.connect(applicationContext)) {
                    Log.e(TAG, "RDP session setup failed (instance=$instance)")
                    uiHandler.post { OnConnectionFailure(instance) }
                }
            } catch (e: Exception) {
                Log.e(TAG, "connect failed: ${e.javaClass.simpleName}")
                uiHandler.post {
                    ControlSessionCoordinator.onRdpDisconnected(
                        controlId,
                        ControlError.AUTH_FAILED
                    )
                }
            }
        }.start()
    }

    private fun releaseSession() {
        connected = false
        val current = session ?: return
        session = null
        LibFreeRDP.unregisterSession(current.instance)
        // freerdp_free() waits for the transport thread; keep it off the UI thread.
        Thread { LibFreeRDP.freeInstance(current.instance) }.start()
    }

    private fun scheduleReconnect() {
        if (closing || isFinishing) return
        if (reconnectAttempts >= MAX_RECONNECT_ATTEMPTS) {
            ControlSessionCoordinator.onRdpDisconnected(controlId, ControlError.SESSION_LOST)
            return
        }

        reconnectAttempts++
        Log.i(TAG, "RDP reconnect scheduled (attempt $reconnectAttempts)")
        uiHandler.postDelayed({
            if (closing || isFinishing) return@postDelayed
            releaseSession()
            connectSession()
        }, RECONNECT_DELAY_MS)
    }

    private fun hideSystemUi() {
        window.decorView.systemUiVisibility = (View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                or View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                or View.SYSTEM_UI_FLAG_FULLSCREEN)
    }

    private fun toggleKeyboard() {
        val imm = getSystemService(Context.INPUT_METHOD_SERVICE) as InputMethodManager
        if (keyboardVisible) {
            imm.hideSoftInputFromWindow(sessionView.windowToken, 0)
            keyboardVisible = false
        } else {
            // The toggle button may have taken focus; the IME only shows for
            // the focused view, so give it back to the session surface.
            sessionView.requestFocus()
            sessionView.post {
                imm.showSoftInput(sessionView, InputMethodManager.SHOW_FORCED)
            }
            keyboardVisible = true
        }
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) hideSystemUi()
    }

    override fun onDestroy() {
        closing = true
        uiHandler.removeCallbacksAndMessages(null)
        releaseSession()
        ControlSessionCoordinator.detachRdpActivity(this)
        LibFreeRDP.setEventListener(null)
        rdpPassword = ""
        super.onDestroy()
    }

    override fun onBackPressed() {
        ControlSessionCoordinator.switchBackToCast()
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean =
        keyboardMapper.processAndroidKeyEvent(event)

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean =
        keyboardMapper.processAndroidKeyEvent(event)

    override fun onKeyMultiple(keyCode: Int, repeatCount: Int, event: KeyEvent): Boolean =
        keyboardMapper.processAndroidKeyEvent(event)

    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        super.onGenericMotionEvent(event)
        if (event.action == MotionEvent.ACTION_SCROLL) {
            val instance = session?.instance ?: return true
            val vertical = event.getAxisValue(MotionEvent.AXIS_VSCROLL)
            if (vertical < 0) {
                LibFreeRDP.sendCursorEvent(instance, 0, 0, Mouse.getScrollEvent(this, false))
            } else if (vertical > 0) {
                LibFreeRDP.sendCursorEvent(instance, 0, 0, Mouse.getScrollEvent(this, true))
            }
        }
        return true
    }

    // ---------------------------------------------------------------------
    // SessionView.SessionViewListener

    override fun onSessionViewBeginTouch() = Unit

    override fun onSessionViewEndTouch() = Unit

    override fun onSessionViewLeftTouch(x: Int, y: Int, down: Boolean) {
        Log.d(TAG, "left touch $x,$y down=$down")
        val instance = session?.instance ?: return
        LibFreeRDP.sendCursorEvent(instance, x, y, Mouse.getLeftButtonEvent(this, down))
    }

    override fun onSessionViewRightTouch(x: Int, y: Int, down: Boolean) {
        val instance = session?.instance ?: return
        LibFreeRDP.sendCursorEvent(instance, x, y, Mouse.getRightButtonEvent(this, down))
    }

    override fun onSessionViewMove(x: Int, y: Int) {
        val instance = session?.instance ?: return
        LibFreeRDP.sendCursorEvent(instance, x, y, Mouse.getMoveEvent())
    }

    override fun onSessionViewScroll(down: Boolean) {
        val instance = session?.instance ?: return
        LibFreeRDP.sendCursorEvent(instance, 0, 0, Mouse.getScrollEvent(this, down))
    }

    override fun onSessionViewBackPressed() {
        ControlSessionCoordinator.switchBackToCast()
    }

    // ---------------------------------------------------------------------
    // KeyboardMapper.KeyProcessingListener

    override fun processVirtualKey(virtualKeyCode: Int, down: Boolean) {
        val instance = session?.instance ?: return
        LibFreeRDP.sendKeyEvent(instance, virtualKeyCode, down)
    }

    override fun processUnicodeKey(unicodeKey: Int) {
        val instance = session?.instance ?: return
        LibFreeRDP.sendUnicodeKeyEvent(instance, unicodeKey, true)
        LibFreeRDP.sendUnicodeKeyEvent(instance, unicodeKey, false)
    }

    override fun switchKeyboard(keyboardType: Int) = Unit

    override fun modifiersChanged() = Unit

    // ---------------------------------------------------------------------
    // LibFreeRDP.UIEventListener

    override fun OnSettingsChanged(width: Int, height: Int, bpp: Int) {
        Log.i(TAG, "RDP desktop ${width}x$height bpp=$bpp")
        uiHandler.post {
            val current = session ?: return@post
            val config = if (bpp > 16) Bitmap.Config.ARGB_8888 else Bitmap.Config.RGB_565
            val newBitmap = Bitmap.createBitmap(width, height, config)
            bitmap = newBitmap
            current.setSurface(BitmapDrawable(resources, newBitmap))
            sessionView.onSurfaceChange(current)
            scrollView.requestLayout()
        }
    }

    override fun OnGraphicsUpdate(x: Int, y: Int, width: Int, height: Int) {
        if (!connected) return
        // Capture the session now: the queued copy must not land in a later
        // session after a switch-back/reconnect replaced it.
        val current = session ?: return
        val surface = bitmap ?: return
        uiHandler.post {
            if (!connected || session !== current) return@post
            LibFreeRDP.updateGraphics(current.instance, surface, x, y, width, height)
            sessionView.addInvalidRegion(Rect(x, y, x + width, y + height))
            sessionView.invalidateRegion()
        }
    }

    override fun OnGraphicsResize(width: Int, height: Int, bpp: Int) {
        uiHandler.post {
            val current = session ?: return@post
            val config = if (bpp > 16) Bitmap.Config.ARGB_8888 else Bitmap.Config.RGB_565
            val newBitmap = Bitmap.createBitmap(width, height, config)
            bitmap = newBitmap
            current.setSurface(BitmapDrawable(resources, newBitmap))
            sessionView.onSurfaceChange(current)
            scrollView.requestLayout()
        }
    }

    override fun OnAuthenticate(
        username: StringBuilder,
        domain: StringBuilder,
        password: StringBuilder
    ): Boolean {
        username.setLength(0)
        username.append(rdpUser)
        domain.setLength(0)
        password.setLength(0)
        password.append(rdpPassword)
        return true
    }

    override fun OnGatewayAuthenticate(
        username: StringBuilder,
        domain: StringBuilder,
        password: StringBuilder
    ): Boolean = false

    override fun OnVerifiyCertificateEx(
        host: String,
        port: Long,
        commonName: String,
        subject: String,
        issuer: String,
        fingerprint: String,
        flags: Long
    ): Int {
        val matched = CertificatePinning.matches(certFingerprint, fingerprint, flags)
        if (!matched) {
            tlsRejected = true
            Log.w(TAG, "certificate pin mismatch for $host:$port")
        }
        return if (matched) 1 else 0
    }

    override fun OnVerifyChangedCertificateEx(
        host: String,
        port: Long,
        commonName: String,
        subject: String,
        issuer: String,
        fingerprint: String,
        oldSubject: String,
        oldIssuer: String,
        oldFingerprint: String,
        flags: Long
    ): Int = OnVerifiyCertificateEx(host, port, commonName, subject, issuer, fingerprint, flags)

    override fun OnRemoteClipboardChanged(data: String) = Unit

    override fun OnConnectionSuccess(instance: Long) {
        Log.i(TAG, "RDP connected")
        connected = true
        reconnectAttempts = 0
        uiHandler.post {
            ControlSessionCoordinator.onRdpConnected(controlId)
        }
    }

    override fun OnConnectionFailure(instance: Long) {
        connected = false
        val error = if (tlsRejected) ControlError.TLS_FAILED else ControlError.AUTH_FAILED
        Log.w(TAG, "RDP connect failed: $error")
        // Switch-back already finished this activity; reconnecting here would
        // only race the transport teardown with the next control session.
        if (closing || isFinishing) return
        if (reconnectAttempts < MAX_RECONNECT_ATTEMPTS) {
            scheduleReconnect()
            return
        }
        uiHandler.post {
            ControlSessionCoordinator.onRdpDisconnected(controlId, error)
        }
    }

    override fun OnDisconnected(instance: Long) {
        connected = false
        if (closing) return
        uiHandler.post {
            ControlSessionCoordinator.onRdpDisconnected(controlId, ControlError.SESSION_LOST)
            scheduleReconnect()
        }
    }

    override fun OnPreConnect(instance: Long) = Unit

    override fun OnDisconnecting(instance: Long) {
        connected = false
    }

    private inner class PinchZoomListener : ScaleGestureDetector.SimpleOnScaleGestureListener() {
        private var factor = 1.0f

        override fun onScaleBegin(detector: ScaleGestureDetector): Boolean {
            scrollView.setScrollEnabled(false)
            return true
        }

        override fun onScale(detector: ScaleGestureDetector): Boolean {
            factor *= detector.scaleFactor
            factor = factor.coerceIn(SessionView.MIN_SCALE_FACTOR, SessionView.MAX_SCALE_FACTOR)
            sessionView.setZoom(factor)
            return true
        }

        override fun onScaleEnd(detector: ScaleGestureDetector) {
            scrollView.setScrollEnabled(true)
        }
    }
}
