// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.deepin.assistant.widget

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Rect
import android.util.AttributeSet
import android.view.MotionEvent
import android.view.View
import kotlin.math.min

/**
 * Magnified view of the remote screen around the text caret, shown while the
 * soft keyboard is open.
 *
 * <p>The RDP session carries no caret coordinates, so the anchor is the point
 * where the user last tapped the remote screen - normally the click that
 * placed the caret. Taps on the magnifier are mapped back to framebuffer
 * coordinates and forwarded through [OnAnchorTapListener], so the caret can
 * also be placed on the zoomed text directly.</p>
 */
class CaretMagnifierView @JvmOverloads constructor(
    context: Context, attrs: AttributeSet? = null, defStyleAttr: Int = 0
) : View(context, attrs, defStyleAttr) {

    interface OnAnchorTapListener {
        fun onAnchorTapped(x: Int, y: Int)
    }

    var onAnchorTapListener: OnAnchorTapListener? = null

    private val zoom = 2f
    private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = resources.displayMetrics.density * 1.5f
        color = 0x59FFFFFF
    }
    private var frame: Bitmap? = null
    var anchorX = 0
        private set
    var anchorY = 0
        private set

    /** Latest remote framebuffer; the view only reads it, never copies it. */
    fun setFrame(bitmap: Bitmap?) {
        frame = bitmap
        if (isShown)
            invalidate()
    }

    fun setAnchor(x: Int, y: Int) {
        val bitmap = frame
        anchorX = if (bitmap != null) x.coerceIn(0, bitmap.width - 1) else x
        anchorY = if (bitmap != null) y.coerceIn(0, bitmap.height - 1) else y
        invalidate()
    }

    /**
     * Pans the viewport when the remote screen changes close to or just past
     * its edge. The RDP protocol reports no caret position, but the repaint
     * of the line being typed is the best available signal; following it
     * keeps the caret visible while text advances or wraps.
     */
    fun followUpdate(changed: Rect) {
        val source = sourceRect() ?: return
        // Only small dirty regions come from typing; a full-window repaint
        // (scroll, drag) must not yank the viewport around.
        if (changed.width() > source.width() || changed.height() > source.height())
            return

        val marginX = source.width() / 6
        val marginY = source.height() / 6
        var dx = 0
        var dy = 0
        if (changed.right > source.right - marginX && changed.left < source.right + marginX)
            dx = changed.right - (source.right - marginX)
        else if (changed.left < source.left + marginX && changed.right > source.left - marginX)
            dx = changed.left - (source.left + marginX)
        if (changed.bottom > source.bottom - marginY && changed.top < source.bottom + marginY)
            dy = changed.bottom - (source.bottom - marginY)
        else if (changed.top < source.top + marginY && changed.bottom > source.top - marginY)
            dy = changed.top - (source.top + marginY)
        if (dx != 0 || dy != 0)
            setAnchor(anchorX + dx, anchorY + dy)
    }

    /** Framebuffer region currently enlarged in the view. */
    private fun sourceRect(): Rect? {
        val bitmap = frame ?: return null
        if (width == 0 || height == 0 || bitmap.width == 0 || bitmap.height == 0)
            return null
        val sourceWidth = min((width / zoom).toInt(), bitmap.width).coerceAtLeast(1)
        val sourceHeight = min((height / zoom).toInt(), bitmap.height).coerceAtLeast(1)
        val left = (anchorX - sourceWidth / 2)
            .coerceIn(0, (bitmap.width - sourceWidth).coerceAtLeast(0))
        val top = (anchorY - sourceHeight / 2)
            .coerceIn(0, (bitmap.height - sourceHeight).coerceAtLeast(0))
        return Rect(left, top, left + sourceWidth, top + sourceHeight)
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val bitmap = frame ?: return
        val source = sourceRect() ?: return
        canvas.drawBitmap(bitmap, source, Rect(0, 0, width, height), null)
        canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), borderPaint)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (event.action == MotionEvent.ACTION_DOWN) {
            val source = sourceRect() ?: return false
            val x = source.left + (event.x / width * source.width()).toInt()
            val y = source.top + (event.y / height * source.height()).toInt()
            onAnchorTapListener?.onAnchorTapped(x, y)
        }
        // Consume the whole gesture: the magnifier is a precision touchpad,
        // not a window onto the remote screen.
        return true
    }
}
