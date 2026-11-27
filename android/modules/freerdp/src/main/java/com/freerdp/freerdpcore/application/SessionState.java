// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.freerdp.freerdpcore.application;

import android.content.Context;
import android.graphics.drawable.BitmapDrawable;

import com.freerdp.freerdpcore.domain.BookmarkBase;
import com.freerdp.freerdpcore.services.LibFreeRDP;

/**
 * One RDP client instance and its current surface.
 *
 * <p>Derived from aFreeRDP's SessionState, reduced to the phone-control-PC
 * needs: a manual bookmark and the rendering surface.  No credentials are
 * persisted here.</p>
 */
public class SessionState {
    private final long instance;
    private final BookmarkBase bookmark;
    private BitmapDrawable surface;
    private LibFreeRDP.UIEventListener uiEventListener;

    public SessionState(long instance, BookmarkBase bookmark) {
        this.instance = instance;
        this.bookmark = bookmark;
        this.uiEventListener = null;
    }

    /**
     * Configures and starts the client thread.
     *
     * @return false when the session could not be started; the caller reports
     *         the connection failure.
     */
    public boolean connect(Context context) {
        if (instance == 0 || !LibFreeRDP.setConnectionInfo(context, instance, bookmark)) {
            return false;
        }
        return LibFreeRDP.connect(instance);
    }

    public long getInstance() {
        return instance;
    }

    public BookmarkBase getBookmark() {
        return bookmark;
    }

    public LibFreeRDP.UIEventListener getUIEventListener() {
        return uiEventListener;
    }

    public void setUIEventListener(LibFreeRDP.UIEventListener uiEventListener) {
        this.uiEventListener = uiEventListener;
    }

    public BitmapDrawable getSurface() {
        return surface;
    }

    public void setSurface(BitmapDrawable surface) {
        this.surface = surface;
    }
}
