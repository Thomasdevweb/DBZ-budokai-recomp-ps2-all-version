// FR : Activité du lanceur Android (DEC-109) : dossiers donnés au code natif, accès aux fichiers, lancement du jeu.
package org.ps2native.dbzbudokai;

import android.Manifest;
import android.content.Intent;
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
        return new String[] {"--env=PS2_ANDROID_LIBDIR=" + getApplicationInfo().nativeLibraryDir,
                             "--env=PS2_ANDROID_APK=" + getApplicationInfo().sourceDir,
                             "--env=PS2_ANDROID_STORAGE=" + Environment.getExternalStorageDirectory().getAbsolutePath()};
    }

    @Override
    protected void onCreate(Bundle state) {
        try {
            Os.setenv("PS2_ANDROID_LIBDIR", getApplicationInfo().nativeLibraryDir, true);
            Os.setenv("PS2_ANDROID_APK", getApplicationInfo().sourceDir, true);
            Os.setenv("PS2_ANDROID_STORAGE", Environment.getExternalStorageDirectory().getAbsolutePath(), true);
        } catch (Exception e) {
            Log.e(TAG, "setenv: " + e);
        }
        super.onCreate(state);
        askForFiles();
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
     */
    public void startGame(String[] args, String[] env) {
        Intent i = new Intent(this, GameActivity.class);
        i.putExtra("args", args);
        i.putExtra("env", env);
        startActivity(i);
    }
}
