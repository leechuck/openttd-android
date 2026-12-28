/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

package org.openttd.android;

import android.content.Context;
import android.content.SharedPreferences;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

/**
 * Settings for the touch controls: how touching works, and the on-screen
 * controls of older versions of the app. The latter are only read to create the
 * first ControlLayout, which replaces them.
 */
final class Controls {
    private static final String PREFS = "controls";
    /** Old setting: OFF, LEFT or RIGHT; replaced by KEY_SIDE and KEY_JOYSTICK_SHOWN. */
    private static final String KEY_JOYSTICK = "joystick";
    private static final String KEY_SIDE = "side";
    private static final String KEY_JOYSTICK_SHOWN = "joystick_shown";
    private static final String KEY_CLICK_BUTTONS = "click_buttons";

    /** Which bottom corner the on-screen controls are in, e.g. for left or right handed play. */
    enum Side { LEFT, RIGHT }

    private static final String KEY_DIRECT_TOUCH = "direct_touch";
    private static final String KEY_HELP_SHOWN = "touch_help_shown";

    private Controls() {}

    private static native void nativeSetDirectTouch(boolean direct);

    /** Whether things are touched directly, instead of using the screen as a trackpad to move a cursor. */
    static boolean getDirectTouch(Context context) {
        return prefs(context).getBoolean(KEY_DIRECT_TOUCH, true);
    }

    /** Change the way of touching; applies to the running game immediately. */
    static void setDirectTouch(Context context, boolean direct, boolean game_running) {
        prefs(context).edit().putBoolean(KEY_DIRECT_TOUCH, direct).apply();
        if (game_running) nativeSetDirectTouch(direct);
    }

    /** Tell the native code about the way of touching; must be called before it starts. */
    static void applyForNative(Context context) {
        try {
            Os.setenv("OPENTTD_DIRECT_TOUCH", getDirectTouch(context) ? "1" : "0", true);
        } catch (ErrnoException e) {
            Log.e("OpenTTD", "Cannot pass on the touch setting", e);
        }
    }

    /** Whether the explanation of the gestures still has to be shown; true only once. */
    static boolean takeShowHelp(Context context) {
        if (prefs(context).getBoolean(KEY_HELP_SHOWN, false)) return false;
        prefs(context).edit().putBoolean(KEY_HELP_SHOWN, true).apply();
        return true;
    }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }

    static Side getSide(Context context) {
        String old = prefs(context).getString(KEY_JOYSTICK, null);
        String fallback = "RIGHT".equals(old) ? Side.RIGHT.name() : Side.LEFT.name();
        try {
            return Side.valueOf(prefs(context).getString(KEY_SIDE, fallback));
        } catch (IllegalArgumentException e) {
            return Side.LEFT;
        }
    }

    /** Whether to show the on-screen joystick to scroll the map. */
    static boolean getJoystick(Context context) {
        String old = prefs(context).getString(KEY_JOYSTICK, null);
        return prefs(context).getBoolean(KEY_JOYSTICK_SHOWN, old != null && !"OFF".equals(old));
    }

    /** Whether to show on-screen left and right mouse buttons. */
    static boolean getClickButtons(Context context) {
        return prefs(context).getBoolean(KEY_CLICK_BUTTONS, false);
    }
}
