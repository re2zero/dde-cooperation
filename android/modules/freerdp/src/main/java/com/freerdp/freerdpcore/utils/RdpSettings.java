// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.freerdp.freerdpcore.utils;

import android.content.Context;
import android.os.Build;

/**
 * Settings shim for the embedded aFreeRDP core.
 *
 * <p>The upstream Android client reads these values from its own preference
 * activities.  Phone-control-PC only needs a fixed, predictable client, so the
 * values are constants; B5 can replace them with real preferences when the
 * switch UI lands.</p>
 */
public final class RdpSettings {
    private RdpSettings() {
    }

    public static String getClientName(Context context) {
        String model = Build.MODEL;
        return (model == null || model.isEmpty()) ? "UOSAssistant" : model;
    }

    public static boolean getSwapMouseButtons(Context context) {
        return false;
    }

    public static boolean getInvertScrolling(Context context) {
        return false;
    }
}
