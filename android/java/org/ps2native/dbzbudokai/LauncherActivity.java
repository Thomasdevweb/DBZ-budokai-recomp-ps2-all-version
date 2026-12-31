// FR : Activité du lanceur Android (DEC-109) : dossiers donnés au code natif, accès aux fichiers, lancement du jeu.
package org.ps2native.dbzbudokai;

import android.Manifest;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.system.Os;
import android.util.Log;

import org.libsdl.app.SDLActivity;

/**
 * The launcher (libps2launcher.so, launcher/ps2_launcher.c). Before SDL
 * starts its main, the native code is told where the app's programs are
 * (PS2_ANDROID_LIBDIR: ps2-recomp, ps2-vurecomp and Zig packaged as lib*.so),
 * where the APK is (PS2_ANDROID_APK: engine headers and Zig's library in its
 * assets) and where the shared storage is (PS2_ANDROID_STORAGE: the picker's
 * first folder). The player is asked once for access to all files: the ISO
 * and the packs are read where the player put them.
 */
public class LauncherActivity extends SDLActivity {
    private static final String TAG = "ps2launcher";

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "ps2launcher"};
    }

    // DEC-118: the same values as arguments (an ARM translator hides Os.setenv
    // from the arm64 code)
    @Override
    protected String[] getArguments() {
        String[] own = {"--env=PS2_ANDROID_LIBDIR=" + getApplicationInfo().nativeLibraryDir,
                        "--env=PS2_ANDROID_APK=" + getApplicationInfo().sourceDir,
                        "--env=PS2_ANDROID_STORAGE=" + Environment.getExternalStorageDirectory().getAbsolutePath()};
        String[] test = testArguments();
        String[] all = new String[own.length + test.length];
        System.arraycopy(own, 0, all, 0, own.length);
        System.arraycopy(test, 0, all, own.length, test.length);
        return all;
    }

    /**
     * DEC-162: debuggable builds only (package_android_windows.py --debuggable):
     * "am start ... --esa test a,b" gives the launcher more arguments
     * (--env=NAME=value first, then --iso / --build). Always empty in a release.
     */
    private String[] testArguments() {
        if ((getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) == 0) return new String[0];
        String[] t = getIntent().getStringArrayExtra("test");
        if (t == null) return new String[0];
        for (int i = 0; i < t.length; ++i) t[i] = t[i].replace("\\,", ","); // am keeps the backslash of an escaped comma
        return t;
    }

    @Override
    protected void onCreate(Bundle state) {
        // SDL opens the file an intent names as if the player had chosen it:
        // another app must not pick the ISO
        if (getIntent() != null && getIntent().getData() != null) setIntent(new Intent(getIntent()).setData(null));
        try {
            Os.setenv("PS2_ANDROID_LIBDIR", getApplicationInfo().nativeLibraryDir, true);
            Os.setenv("PS2_ANDROID_APK", getApplicationInfo().sourceDir, true);
            Os.setenv("PS2_ANDROID_STORAGE", Environment.getExternalStorageDirectory().getAbsolutePath(), true);
        } catch (Exception e) {
            Log.e(TAG, "setenv: " + e);
        }
        super.onCreate(state);
        if (testArguments().length == 0) askForFiles();
    }

    private void askForFiles() {
        if (Build.VERSION.SDK_INT >= 30) {
            if (Environment.isExternalStorageManager()) return;
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                         Uri.parse("package:" + getPackageName())));
            } catch (Exception e) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        } else if (checkSelfPermission(Manifest.permission.READ_EXTERNAL_STORAGE) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[] {Manifest.permission.READ_EXTERNAL_STORAGE,
                                             Manifest.permission.WRITE_EXTERNAL_STORAGE}, 0x5053);
        }
    }

    /**
     * Called by the launcher's native code (SDL thread): starts the game in
     * GameActivity with its arguments and its PS2_* variables ("NAME=value").
     * DEC-167: the launcher then ends, process included: all the memory is for
     * the game, which opens the launcher again when the player leaves it.
     * FR : le lanceur se ferme pendant la partie, le jeu le rouvre a la fin.
     */
    public void startGame(String[] args, String[] env) {
        final Intent i = new Intent(this, GameActivity.class);
        i.putExtra("args", args);
        i.putExtra("env", env);
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                startActivity(i);
                closedForGame = true;
                finish();
            }
        });
    }

    private boolean closedForGame;

    @Override
    protected void onDestroy() {
        super.onDestroy(); // ends the native main and waits for it
        if (closedForGame) System.exit(0);
    }
}
