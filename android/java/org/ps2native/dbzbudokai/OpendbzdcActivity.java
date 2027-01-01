// FR : Activité du lanceur Opendbzdc (Qt, DEC-203) : dossiers, accès aux fichiers, manette, lancement du jeu.
package org.ps2native.dbzbudokai;

import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.system.Os;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.DisplayCutout;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.WindowManager;

import org.qtproject.qt.android.bindings.QtActivity;

/**
 * The launcher (libopendbzdc_arm64-v8a.so, launcher-qt/), the app's first
 * screen. Its library finds the app's folders in the environment
 * (launcher-qt/core/AndroidHost.hpp). The game is GameActivity, in its own
 * process; the former SDL launcher is LauncherActivity.
 */
public class OpendbzdcActivity extends QtActivity {
    private static final String TAG = "opendbzdc";

    /** button 0 A, 1 B, 2 LB, 3 RB; -1: the held direction (launcher-qt/ui/main.cpp). */
    private static native void nativePad(int button, int dx, int dy);

    private int dx, dy;
    private boolean closedForGame;

    @Override
    public void onCreate(Bundle state) {
        setenv("PS2_ANDROID_LIBDIR", getApplicationInfo().nativeLibraryDir);
        setenv("PS2_ANDROID_APK", getApplicationInfo().sourceDir);
        setenv("PS2_ANDROID_STORAGE", Environment.getExternalStorageDirectory().getAbsolutePath());
        // what the launcher adapts to (launcher-qt/core/Device.cpp)
        DisplayMetrics m = new DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(m);
        setenv("PS2_ANDROID_SCREEN", Math.round(m.widthPixels / m.density) + "x" + Math.round(m.heightPixels / m.density));
        setenv("PS2_ANDROID_DEVICE", Build.MANUFACTURER + " " + Build.MODEL);
        setenv("DBZ_LAUNCHER_DATA", getFilesDir().getAbsolutePath()); // the SDL launcher's folder: same saves
        boolean test = false;
        // debuggable builds only (--debuggable): "--esa test NAME=value,..." for the launcher and the game
        if ((getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0) {
            String[] t = getIntent().getStringArrayExtra("test");
            for (int i = 0; t != null && i < t.length; ++i) {
                int eq = t[i].indexOf('=');
                if (eq > 0) setenv(t[i].substring(0, eq), t[i].substring(eq + 1).replace("\\,", ","));
                test = true;
            }
        }
        super.onCreate(state);
        // the decompilation takes minutes: the screen stays on while the launcher is in front
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (!test) StorageAccess.ask(this);
    }

    private static void setenv(String name, String value) {
        try {
            Os.setenv(name, value, true);
        } catch (Exception e) {
            Log.e(TAG, "setenv: " + e);
        }
    }

    private static void pad(int button, int x, int y) {
        try {
            nativePad(button, x, y);
        } catch (UnsatisfiedLinkError e) {
            Log.w(TAG, "launcher not loaded yet");
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        final int k = e.getKeyCode();
        int button = -1, x = dx, y = dy;
        final boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        final boolean gamepad = e.isFromSource(InputDevice.SOURCE_GAMEPAD) || e.isFromSource(InputDevice.SOURCE_JOYSTICK);
        switch (k) {
            case KeyEvent.KEYCODE_BUTTON_A: button = 0; break;
            case KeyEvent.KEYCODE_BUTTON_B:
            case KeyEvent.KEYCODE_BACK: button = 1; break;
            case KeyEvent.KEYCODE_BUTTON_L1: button = 2; break;
            case KeyEvent.KEYCODE_BUTTON_R1: button = 3; break;
            case KeyEvent.KEYCODE_DPAD_LEFT: x = down ? -1 : 0; break;
            case KeyEvent.KEYCODE_DPAD_RIGHT: x = down ? 1 : 0; break;
            case KeyEvent.KEYCODE_DPAD_UP: y = down ? -1 : 0; break;
            case KeyEvent.KEYCODE_DPAD_DOWN: y = down ? 1 : 0; break;
            default: return super.dispatchKeyEvent(e);
        }
        if (button >= 0) {
            if (down && e.getRepeatCount() == 0) pad(button, 0, 0);
            return true;
        }
        if (!gamepad) return super.dispatchKeyEvent(e); // a keyboard's arrows: Qt's own
        hold(x, y);
        return true;
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (!e.isFromSource(InputDevice.SOURCE_JOYSTICK) || e.getAction() != MotionEvent.ACTION_MOVE) return super.dispatchGenericMotionEvent(e);
        float x = e.getAxisValue(MotionEvent.AXIS_HAT_X), y = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
        if (x == 0 && y == 0) {
            x = e.getAxisValue(MotionEvent.AXIS_X);
            y = e.getAxisValue(MotionEvent.AXIS_Y);
            if (Math.abs(x) < 0.6f) x = 0;
            if (Math.abs(y) < 0.6f) y = 0;
        }
        if (Math.abs(x) >= Math.abs(y)) y = 0;
        else x = 0;
        hold((int) Math.signum(x), (int) Math.signum(y));
        return true;
    }

    private void hold(int x, int y) {
        if (x == dx && y == dy) return;
        dx = x;
        dy = y;
        pad(-1, x, y);
    }

    /** Pixels hidden by the camera at an end of the screen. */
    public int notch() {
        DisplayCutout c = getWindowManager().getDefaultDisplay().getCutout();
        return c == null ? 0 : Math.max(Math.max(c.getSafeInsetLeft(), c.getSafeInsetRight()), Math.max(c.getSafeInsetTop(), c.getSafeInsetBottom()));
    }

    /** Called by the launcher (core/AndroidHost.cpp): the game, with its arguments and its PS2_* variables. */
    public void startGame(final String[] args, final String[] env) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Intent i = new Intent(OpendbzdcActivity.this, GameActivity.class);
                i.putExtra("args", args);
                i.putExtra("env", env);
                startActivity(i);
                closedForGame = true; // DEC-167: all the memory for the game, which opens the launcher again
                finish();
            }
        });
    }

    public void startLegacyLauncher() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                startActivity(new Intent(OpendbzdcActivity.this, LauncherActivity.class));
            }
        });
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        if (closedForGame) System.exit(0);
    }
}
