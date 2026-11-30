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
import android.widget.ImageButton
import androidx.appcompat.app.AppCompatActivity
import com.deepin.assistant.R
import com.deepin.assistant.widget.CaretMagnifierView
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

        // Windows virtual-key codes of the US layout, matching KeyboardMapper.
        private const val VK_TAB = 0x09
        private const val VK_RETURN = 0x0D
        private const val VK_SPACE = 0x20
        private const val VK_0 = 0x30
        private const val VK_1 = 0x31
        private const val VK_2 = 0x32
        private const val VK_3 = 0x33
        private const val VK_4 = 0x34
        private const val VK_5 = 0x35
        private const val VK_6 = 0x36
        private const val VK_7 = 0x37
        private const val VK_8 = 0x38
        private const val VK_9 = 0x39
        private const val VK_A = 0x41
        private const val VK_LSHIFT = 0xA0
        private const val VK_OEM_1 = 0xBA
        private const val VK_OEM_PLUS = 0xBB
        private const val VK_OEM_COMMA = 0xBC
        private const val VK_OEM_MINUS = 0xBD
        private const val VK_OEM_PERIOD = 0xBE
        private const val VK_OEM_2 = 0xBF
        private const val VK_OEM_3 = 0xC0
        private const val VK_OEM_4 = 0xDB
        private const val VK_OEM_5 = 0xDC
        private const val VK_OEM_6 = 0xDD
        private const val VK_OEM_7 = 0xDE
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
    private lateinit var caretMagnifier: CaretMagnifierView
    private lateinit var keyboardButton: Button
    private lateinit var switchBackButton: Button
    private lateinit var backButton: ImageButton
    // Last tap on the remote screen: the closest thing to a caret position the
    // RDP protocol exposes. The magnifier keeps zooming around it.
    private var caretX = 0
    private var caretY = 0
    private var caretAnchorSet = false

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

        caretMagnifier = findViewById(R.id.rdp_caret_magnifier)
        caretMagnifier.onAnchorTapListener = object : CaretMagnifierView.OnAnchorTapListener {
            override fun onAnchorTapped(x: Int, y: Int) {
                // The zoomed text acts as a precision touchpad: move the
                // remote caret to the tapped spot.
                setCaretAnchor(x, y)
                val instance = session?.instance ?: return
                LibFreeRDP.sendCursorEvent(
                    instance, x, y, Mouse.getLeftButtonEvent(this@RdpActivity, true)
                )
                LibFreeRDP.sendCursorEvent(
                    instance, x, y, Mouse.getLeftButtonEvent(this@RdpActivity, false)
                )
            }
        }

        keyboardMapper = KeyboardMapper()
        keyboardMapper.init(this)
        keyboardMapper.reset(this)
        sessionView.setKeyProcessingListener(this)
        LibFreeRDP.setEventListener(this)

        keyboardButton = findViewById(R.id.btn_rdp_keyboard)
        switchBackButton = findViewById(R.id.btn_rdp_switch_back)
        backButton = findViewById(R.id.btn_rdp_back)
        keyboardButton.setOnClickListener { toggleKeyboard() }
        switchBackButton.setOnClickListener {
            ControlSessionCoordinator.switchBackToCast()
        }
        backButton.setOnClickListener { toggleKeyboard() }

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
            caretMagnifier.visibility = View.GONE
            // Leave the magnifier: the desktop buttons come back.
            backButton.visibility = View.GONE
            keyboardButton.visibility = View.VISIBLE
            switchBackButton.visibility = View.VISIBLE
        } else {
            // The toggle button may have taken focus; the IME only shows for
            // the focused view, so give it back to the session surface.
            sessionView.requestFocus()
            sessionView.post {
                imm.showSoftInput(sessionView, InputMethodManager.SHOW_FORCED)
            }
            keyboardVisible = true
            if (!caretAnchorSet) {
                val surface = bitmap
                setCaretAnchor(surface?.width?.div(2) ?: 0, surface?.height?.div(2) ?: 0)
            }
            caretMagnifier.setFrame(bitmap)
            setCaretAnchor(caretX, caretY)
            caretMagnifier.visibility = View.VISIBLE
            // While the magnifier owns the screen, the desktop actions are
            // meaningless; a single back icon returns from it.
            keyboardButton.visibility = View.GONE
            switchBackButton.visibility = View.GONE
            backButton.visibility = View.VISIBLE
        }
    }

    /** Moves the magnifier anchor; the caret follows the last tap. */
    private fun setCaretAnchor(x: Int, y: Int) {
        caretX = x
        caretY = y
        caretAnchorSet = true
        caretMagnifier.setAnchor(x, y)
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
        // The tap that places the caret is the best anchor the protocol gives
        // us; the magnifier zooms around it while the keyboard is open.
        if (down)
            setCaretAnchor(x, y)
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
        // FreeRDP 3.22's X11 shadow subsystem does not implement RDP unicode
        // keyboard events (x11_shadow_input_unicode_keyboard_event is a
        // "not implemented" stub), so text committed by the soft keyboard
        // must take the virtual-key path a hardware keyboard uses. The table
        // below is the US layout; characters without a key (CJK text) still
        // go out as unicode events for servers that implement them.
        val key = usLayoutKey(unicodeKey)
        if (key == null) {
            LibFreeRDP.sendUnicodeKeyEvent(instance, unicodeKey, true)
            LibFreeRDP.sendUnicodeKeyEvent(instance, unicodeKey, false)
            return
        }
        if (key.second)
            LibFreeRDP.sendKeyEvent(instance, VK_LSHIFT, true)
        LibFreeRDP.sendKeyEvent(instance, key.first, true)
        LibFreeRDP.sendKeyEvent(instance, key.first, false)
        if (key.second)
            LibFreeRDP.sendKeyEvent(instance, VK_LSHIFT, false)
    }

    /** Virtual-key code and shift state that produce [c] on a US keyboard. */
    private fun usLayoutKey(c: Int): Pair<Int, Boolean>? = when (c) {
        in 'a'.code..'z'.code -> (c - 'a'.code + VK_A) to false
        in 'A'.code..'Z'.code -> (c - 'A'.code + VK_A) to true
        in '0'.code..'9'.code -> (c - '0'.code + VK_0) to false
        ' '.code -> VK_SPACE to false
        '\t'.code -> VK_TAB to false
        '\n'.code -> VK_RETURN to false
        ';'.code -> VK_OEM_1 to false
        '='.code -> VK_OEM_PLUS to false
        ','.code -> VK_OEM_COMMA to false
        '-'.code -> VK_OEM_MINUS to false
        '.'.code -> VK_OEM_PERIOD to false
        '/'.code -> VK_OEM_2 to false
        '`'.code -> VK_OEM_3 to false
        '['.code -> VK_OEM_4 to false
        '\\'.code -> VK_OEM_5 to false
        ']'.code -> VK_OEM_6 to false
        '\''.code -> VK_OEM_7 to false
        '!'.code -> VK_1 to true
        '@'.code -> VK_2 to true
        '#'.code -> VK_3 to true
        '$'.code -> VK_4 to true
        '%'.code -> VK_5 to true
        '^'.code -> VK_6 to true
        '&'.code -> VK_7 to true
        '*'.code -> VK_8 to true
        '('.code -> VK_9 to true
        ')'.code -> VK_0 to true
        '_'.code -> VK_OEM_MINUS to true
        '+'.code -> VK_OEM_PLUS to true
        '{'.code -> VK_OEM_4 to true
        '}'.code -> VK_OEM_6 to true
        '|'.code -> VK_OEM_5 to true
        ':'.code -> VK_OEM_1 to true
        '"'.code -> VK_OEM_7 to true
        '<'.code -> VK_OEM_COMMA to true
        '>'.code -> VK_OEM_PERIOD to true
        '?'.code -> VK_OEM_2 to true
        '~'.code -> VK_OEM_3 to true
        else -> null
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
            // Without a tap the caret is unknown; start in the middle rather
            // than in a corner of the desktop.
            if (!caretAnchorSet)
                setCaretAnchor(width / 2, height / 2)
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
            // The magnifier reads the same surface, so it refreshes with the
            // remote frame and shows typed text as it appears on the PC; when
            // text advances past the viewport edge it pans along.
            if (keyboardVisible) {
                caretMagnifier.followUpdate(Rect(x, y, x + width, y + height))
                caretX = caretMagnifier.anchorX
                caretY = caretMagnifier.anchorY
                caretMagnifier.setFrame(surface)
            }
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
