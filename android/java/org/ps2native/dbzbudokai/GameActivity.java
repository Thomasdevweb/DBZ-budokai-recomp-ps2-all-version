// FR : Activité du jeu Android (DEC-109) : libps2game.so dans son propre processus.
package org.ps2native.dbzbudokai;

import android.content.Intent;
import android.os.Bundle;
import android.system.Os;
import android.util.Log;
import android.view.ViewGroup;

import org.libsdl.app.SDLActivity;

/**
 * The game (libps2game.so, engine/host/ps2_runner.c), in the process ":game":
 * the variables the launcher chose (PS2_RUNNER_*, PS2_ANDROID_LOG) are set
 * before the library starts, its arguments come with the intent. The runner
 * keeps its state in static memory: one game per process, ended with it.
 */
public class GameActivity extends SDLActivity {
    private static final String TAG = "ps2game";
    private DiagnosticsOverlay diagnostics; // DEC-148

    /** DEC-148: mode of the native diagnostic log (0 off, 1 light, 2 full). */
    static native void nativeSetDiagnostics(int mode);

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "ps2game"};
    }

    @Override
    protected String[] getArguments() {
        // DEC-118: the variables also as leading --env= arguments
        String[] a = getIntent().getStringArrayExtra("args");
        String[] env = getIntent().getStringArrayExtra("env");
        if (a == null) a = new String[0];
        if (env == null) env = new String[0];
        String[] all = new String[env.length + a.length];
        for (int i = 0; i < env.length; ++i) all[i] = "--env=" + env[i];
        System.arraycopy(a, 0, all, env.length, a.length);
        return all;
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
        // DEC-148: the diagnostic panel over the game, fed by PS2_DEBUG_DIR
        String diag = null;
        if (env != null)
            for (String kv : env)
                if (kv.startsWith("PS2_DEBUG_DIR=")) diag = kv.substring("PS2_DEBUG_DIR=".length());
        if (diag != null && mLayout != null) {
            diagnostics = new DiagnosticsOverlay(this, diag);
            mLayout.addView(diagnostics, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            diagnostics.start();
        }
    }

    /** DEC-167: the launcher closed itself when the game started: back to it (still in front here, so allowed to). */
    @Override
    public void finish() {
        if (!isFinishing()) startActivity(new Intent(this, OpendbzdcActivity.class));
        super.finish();
    }

    @Override
    protected void onDestroy() {
        if (diagnostics != null) diagnostics.stop();
        super.onDestroy();
        System.exit(0); // a new game starts in a new process (static state of the runner)
    }
}
