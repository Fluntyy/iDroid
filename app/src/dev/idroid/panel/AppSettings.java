// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.ActivityManager;
import android.content.Context;
import android.content.SharedPreferences;

/**
 * User preferences configurable from {@link SettingsActivity}.
 */
final class AppSettings {
    private static final String PREFS = "settings";
    private static final String KEY_PIN_ON_STARTUP = "pin_on_startup";
    private static final String KEY_HIDE_GESTURE_LINE = "hide_gesture_line_v2";
    private static final String KEY_HW_VIDEO_DECODE = "hw_video_decode";
    private static final String KEY_LOCK_ANDROID_PORTRAIT = "lock_android_portrait_v2";

    private AppSettings() { }

    static boolean pinOnStartup(Context c) {
        return prefs(c).getBoolean(KEY_PIN_ON_STARTUP, false);
    }

    static void setPinOnStartup(Context c, boolean on) {
        prefs(c).edit().putBoolean(KEY_PIN_ON_STARTUP, on).apply();
    }

    static boolean hideGestureLine(Context c) {
        return prefs(c).getBoolean(KEY_HIDE_GESTURE_LINE, false);
    }

    static void setHideGestureLine(Context c, boolean on) {
        prefs(c).edit().putBoolean(KEY_HIDE_GESTURE_LINE, on).apply();
    }

    static boolean hwVideoDecode(Context c) {
        return prefs(c).getBoolean(KEY_HW_VIDEO_DECODE, true);
    }

    static void setHwVideoDecode(Context c, boolean on) {
        prefs(c).edit().putBoolean(KEY_HW_VIDEO_DECODE, on).apply();
    }

    static boolean lockAndroidPortrait(Context c) {
        return prefs(c).getBoolean(KEY_LOCK_ANDROID_PORTRAIT, true);
    }

    static void setLockAndroidPortrait(Context c, boolean on) {
        prefs(c).edit().putBoolean(KEY_LOCK_ANDROID_PORTRAIT, on).apply();
    }

    static boolean isPinned(Context c) {
        ActivityManager am = c.getSystemService(ActivityManager.class);
        return am != null && am.getLockTaskModeState() != ActivityManager.LOCK_TASK_MODE_NONE;
    }

    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }
}
