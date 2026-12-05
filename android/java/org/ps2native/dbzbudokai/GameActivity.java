// FR : Activité du jeu Android (DEC-109) : libps2game.so dans son propre processus.
package org.ps2native.dbzbudokai;

import android.os.Bundle;
import android.system.Os;
import android.util.Log;

import org.libsdl.app.SDLActivity;

/**
 * The game (libps2game.so, engine/host/ps2_runner.c), in the process ":game":
 * the variables the launcher chose (PS2_RUNNER_*, PS2_ANDROID_LOG) are set
 * before the library starts, its arguments come with the intent. The runner
 * keeps its state in static memory: one game per process, ended with it.
 */
public class GameActivity extends SDLActivity {
    private static final String TAG = "ps2game";

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "ps2game"};
    }

    @Override
    protected String[] getArguments() {
        String[] a = getIntent().getStringArrayExtra("args");
        return a != null ? a : new String[0];
    }

    @Override
    protected void onCreate(Bundle state) {
        String[] env = getIntent().getStringArrayExtra("env");
        if (env != null) {
            for (String kv : env) {
                int eq = kv.indexOf('=');
                if (eq <= 0) continue;
                try {
                    Os.setenv(kv.substring(0, eq), kv.substring(eq + 1), true);
                } catch (Exception e) {
                    Log.e(TAG, "setenv: " + e);
                }
            }
        }
        super.onCreate(state);
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        System.exit(0); // a new game starts in a new process (static state of the runner)
    }
}
