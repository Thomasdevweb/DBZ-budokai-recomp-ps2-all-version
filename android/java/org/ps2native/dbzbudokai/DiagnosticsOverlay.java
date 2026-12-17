// FR : Panneau de diagnostic par-dessus le jeu (DEC-148) : courbes, journaux, export, sans arrêter le jeu.
package org.ps2native.dbzbudokai;

import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Environment;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.os.PowerManager;
import android.text.Editable;
import android.text.TextWatcher;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;

/**
 * The game's diagnostic panel (DEC-148), drawn over the SDL surface of
 * GameActivity. It only reads the files the native diagnostic log writes in
 * PS2_DEBUG_DIR (engine/platform/ps2_debug.c): live.csv (one line per second),
 * debug.log and the channel logs. Reading happens on a thread of its own once
 * a second; the game is never paused or waited for. What Android does not
 * give an app (GPU memory, GPU temperature) is shown as unavailable, never
 * guessed. The debug switch calls the native log (GameActivity.nativeSetDiagnostics).
 */
public class DiagnosticsOverlay extends FrameLayout {
    private static final String TAG = "ps2diag";
    private static final int HISTORY = 120;      // seconds of curves
    private static final int MAX_LOG_LINES = 1500;
    private static final String[] TABS = {"Overview", "Graphics", "Audio", "Memory", "CPU", "Logs", "Errors", "Performance"};

    private final File dir;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private HandlerThread worker;
    private Handler work;

    // data (written by the worker, read on the UI thread under this lock)
    private final Object lock = new Object();
    private final float[][] series = new float[9][HISTORY]; // columns of live.csv
    private int samples;
    private long liveOffset, logOffset;
    private float lastT; // t_s of the previous reading: counts become rates per second
    // files older than the panel are the last run's: the game recreates them
    // after the panel starts (read before, their offset skipped new lines)
    private final long startMs = System.currentTimeMillis();
    private final ArrayDeque<String> logLines = new ArrayDeque<>();
    private int warnings, errors;
    private String renderer = "?";
    private float batteryC = Float.NaN;
    private int thermal = -1;
    private long devAvail, devTotal;

    // state
    private boolean paused, open;
    private int tab, mode = 1; // 0 off, 1 light, 2 full
    private String filter = "";
    private int minLevel; // 0 all, 1 warning+, 2 error+

    // views
    private final Button toggle;
    private final LinearLayout panel;
    private final FrameLayout content;
    private final TextView status;
    private final Button modeButton, pauseButton;
    private final List<Button> tabButtons = new ArrayList<>();

    public DiagnosticsOverlay(Context ctx, String diagnosticDir) {
        super(ctx);
        dir = diagnosticDir != null ? new File(diagnosticDir) : null;
        setClickable(false); // touches outside the panel reach the game

        toggle = button("DIAG", new View.OnClickListener() { @Override public void onClick(View v) { setOpen(!open); } });
        toggle.setAlpha(0.55f);
        LayoutParams tp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        tp.setMargins(0, 0, 0, dp(6)); // bottom centre: the touch controls leave it free (L1 is top left)
        addView(toggle, tp);

        panel = new LinearLayout(ctx);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(0xE0101418);
        panel.setPadding(dp(8), dp(8), dp(8), dp(8));
        panel.setClickable(true); // the panel keeps its touches
        panel.setVisibility(GONE);

        LinearLayout head = row();
        TextView title = text("Diagnostic", 16, Color.WHITE);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        head.addView(title);
        status = text("", 12, 0xFFB0BEC5);
        status.setPadding(dp(10), 0, dp(10), 0);
        head.addView(status, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        modeButton = button(modeName(), new View.OnClickListener() { @Override public void onClick(View v) { cycleMode(); } });
        pauseButton = button("Pause", new View.OnClickListener() { @Override public void onClick(View v) {
            paused = !paused;
            ((Button) v).setText(paused ? "Reprendre" : "Pause");
        } });
        head.addView(modeButton);
        head.addView(pauseButton);
        head.addView(button("Effacer", new View.OnClickListener() { @Override public void onClick(View v) { clearDisplay(); } }));
        head.addView(button("Exporter", new View.OnClickListener() { @Override public void onClick(View v) { export(); } }));
        head.addView(button("Fermer", new View.OnClickListener() { @Override public void onClick(View v) { setOpen(false); } }));
        HorizontalScrollView headScroll = new HorizontalScrollView(ctx);
        headScroll.addView(head);
        panel.addView(headScroll);

        LinearLayout tabs = row();
        for (int i = 0; i < TABS.length; ++i) {
            final int t = i;
            Button b = button(TABS[i], new View.OnClickListener() { @Override public void onClick(View v) { showTab(t); } });
            tabButtons.add(b);
            tabs.addView(b);
        }
        HorizontalScrollView tabScroll = new HorizontalScrollView(ctx);
        tabScroll.addView(tabs);
        panel.addView(tabScroll);

        content = new FrameLayout(ctx);
        panel.addView(content, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));

        LayoutParams pp = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT);
        pp.setMargins(dp(4), dp(4), dp(4), dp(4));
        addView(panel, pp);
        showTab(0);
    }

    // ---- lifecycle ----------------------------------------------------------
    public void start() {
        if (worker != null) return;
        worker = new HandlerThread("ps2diag");
        worker.start();
        work = new Handler(worker.getLooper());
        work.post(poll);
    }

    public void stop() {
        if (worker == null) return;
        worker.quitSafely();
        worker = null;
        work = null;
    }

    private final Runnable refreshTask = new Runnable() {
        @Override
        public void run() {
            refresh();
        }
    };

    private final Runnable poll = new Runnable() {
        @Override
        public void run() {
            if (!paused) {
                readFiles();
                readDevice();
                ui.post(refreshTask);
            }
            Handler h = work;
            if (h != null) h.postDelayed(this, 1000);
        }
    };

    // ---- reading (worker thread) ------------------------------------------
    private String readNew(File f, long[] offset) {
        if (f == null || !f.isFile() || f.lastModified() < startMs) return "";
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            long len = r.length();
            if (len < offset[0]) offset[0] = 0; // file restarted
            long n = Math.min(len - offset[0], 1 << 20);
            if (n <= 0) return "";
            byte[] b = new byte[(int) n];
            r.seek(offset[0]);
            r.readFully(b);
            int end = b.length;
            while (end > 0 && b[end - 1] != '\n') --end; // whole lines only
            offset[0] += end;
            return new String(b, 0, end, StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        }
    }

    private void readFiles() {
        if (dir == null) return;
        long[] lo = {liveOffset}, go = {logOffset};
        String live = readNew(new File(dir, "live.csv"), lo);
        String log = readNew(new File(dir, "debug.log"), go);
        synchronized (lock) {
            liveOffset = lo[0];
            logOffset = go[0];
            for (String line : live.split("\n")) {
                if (line.isEmpty() || line.startsWith("t_s")) continue;
                String[] c = line.split(",");
                if (c.length < 9) continue;
                int at = samples % HISTORY;
                for (int i = 0; i < 9; ++i) {
                    try {
                        series[i][at] = Float.parseFloat(c[i]);
                    } catch (NumberFormatException e) {
                        series[i][at] = Float.NaN;
                    }
                }
                // late, stalls, sound gaps are counts since the previous reading
                // (60 game frames: 1 s at full speed, longer when the game is slow)
                float t = series[0][at], dt = t - lastT;
                for (int i = 2; i <= 4; ++i) series[i][at] = dt > 0 ? series[i][at] / dt : Float.NaN;
                if (!Float.isNaN(t)) lastT = t;
                ++samples;
            }
            for (String line : log.split("\n")) {
                if (line.isEmpty()) continue;
                if (line.contains("[WARNING]")) ++warnings;
                if (line.contains("[ERROR]") || line.contains("[CRITICAL]")) ++errors;
                int r = line.indexOf("renderer ");
                if (r >= 0 && line.contains("[graphics]") && line.contains(" on ")) renderer = line.substring(r + 9);
                logLines.addLast(line);
                while (logLines.size() > MAX_LOG_LINES) logLines.removeFirst();
            }
        }
    }

    private void readDevice() {
        Context ctx = getContext();
        float temp = Float.NaN;
        Intent battery = ctx.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (battery != null) {
            int t = battery.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE);
            if (t != Integer.MIN_VALUE) temp = t / 10f;
        }
        int th = -1;
        PowerManager pm = (PowerManager) ctx.getSystemService(Context.POWER_SERVICE);
        if (pm != null && Build.VERSION.SDK_INT >= 29) th = pm.getCurrentThermalStatus();
        ActivityManager am = (ActivityManager) ctx.getSystemService(Context.ACTIVITY_SERVICE);
        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        if (am != null) am.getMemoryInfo(mi);
        synchronized (lock) {
            batteryC = temp;
            thermal = th;
            devAvail = mi.availMem;
            devTotal = mi.totalMem;
        }
    }

    // ---- display (UI thread) ---------------------------------------------
    private float last(int col) {
        synchronized (lock) {
            return samples == 0 ? Float.NaN : series[col][(samples - 1) % HISTORY];
        }
    }

    private float[] column(int col) {
        synchronized (lock) {
            int n = Math.min(samples, HISTORY);
            float[] out = new float[n];
            for (int i = 0; i < n; ++i) out[i] = series[col][(samples - n + i) % HISTORY];
            return out;
        }
    }

    private static String whole(float v, String unit) {
        return Float.isNaN(v) || v < 0 ? "non disponible" : String.format(Locale.ROOT, "%.0f %s", v, unit).trim();
    }

    private static String num(float v, String unit) {
        return Float.isNaN(v) || v < 0 ? "non disponible" : String.format(Locale.ROOT, "%.1f %s", v, unit).trim();
    }

    private static String thermalName(int s) {
        switch (s) {
            case 0: return "normal";
            case 1: return "léger";
            case 2: return "modéré";
            case 3: return "sévère";
            case 4: return "critique";
            case 5: return "urgence";
            case 6: return "arrêt";
            default: return "non disponible";
        }
    }

    private void refresh() {
        if (!open) return;
        int w, e;
        synchronized (lock) {
            w = warnings;
            e = errors;
        }
        float fps = last(1);
        status.setText(dir == null ? "aucun dossier de diagnostic (PS2_DEBUG_DIR)"
                : String.format(Locale.ROOT, "%s  |  %s  |  %d avert.  %d erreurs%s", num(fps, "images/s"), modeName(), w, e,
                                paused ? "  |  en pause" : ""));
        showTab(tab);
    }

    private void showTab(int t) {
        tab = t;
        for (int i = 0; i < tabButtons.size(); ++i) tabButtons.get(i).setAlpha(i == t ? 1f : 0.55f);
        content.removeAllViews();
        LinearLayout box = new LinearLayout(getContext());
        box.setOrientation(LinearLayout.VERTICAL);
        switch (t) {
            case 0: overview(box); break;
            case 1:
                chart(box, "Images par seconde", column(1), 0xFF4FC3F7, 60);
                chart(box, "Images en retard par seconde", column(2), 0xFFFFB74D, 0);
                logs(box, "[graphics]", 0);
                break;
            case 2:
                chart(box, "Coupures du son par seconde", column(4), 0xFFE57373, 0);
                box.addView(text("Latence audio, fréquence : pas encore mesurées par le moteur.", 12, 0xFFB0BEC5));
                logs(box, "[audio]", 0);
                break;
            case 3:
                chart(box, "Mémoire résidente du jeu (Mio)", column(5), 0xFF81C784, 0);
                chart(box, "Mémoire privée du jeu (Mio)", column(6), 0xFFAED581, 0);
                box.addView(text(deviceMemory(), 12, Color.WHITE));
                logs(box, "[memory]", 0);
                break;
            case 4:
                chart(box, "CPU du jeu (% d'un cœur)", column(7), 0xFFBA68C8, 0);
                box.addView(text("Fils du jeu : " + whole(last(8), "") + "    Cœurs : " + Runtime.getRuntime().availableProcessors(), 12, Color.WHITE));
                break;
            case 5: logFilter(box); logs(box, null, minLevel); break;
            case 6: logs(box, null, 1); break;
            default:
                chart(box, "Images par seconde", column(1), 0xFF4FC3F7, 60);
                chart(box, "Temps par image (ms)", frameTimes(), 0xFF4DB6AC, 0);
                logs(box, "[performance]", 0);
                break;
        }
        ScrollView sv = new ScrollView(getContext());
        sv.addView(box);
        content.addView(sv);
    }

    private float[] frameTimes() {
        float[] f = column(1);
        for (int i = 0; i < f.length; ++i) f[i] = f[i] > 0 ? 1000f / f[i] : Float.NaN;
        return f;
    }

    private String deviceMemory() {
        synchronized (lock) {
            return String.format(Locale.ROOT, "Appareil : %.0f Mio libres sur %.0f Mio", devAvail / 1048576.0, devTotal / 1048576.0);
        }
    }

    private void overview(LinearLayout box) {
        float fps = last(1);
        String[][] rows;
        synchronized (lock) {
            rows = new String[][] {
                {"État du moteur", samples == 0 ? "en attente de données" : "en cours (" + num(last(0), "s") + ")"},
                {"Images par seconde", num(fps, "")},
                {"Temps par image", fps > 0 ? String.format(Locale.ROOT, "%.1f ms", 1000f / fps) : "non disponible"},
                {"Images en retard par seconde", num(last(2), "")},
                {"Coupures du son par seconde", num(last(4), "")},
                {"Mémoire du jeu", num(last(5), "Mio") + " résidente, " + num(last(6), "Mio") + " privée"},
                {"Mémoire de l'appareil", String.format(Locale.ROOT, "%.0f / %.0f Mio libres", devAvail / 1048576.0, devTotal / 1048576.0)},
                {"Mémoire GPU", "non disponible (Android ne la donne pas aux applications)"},
                {"CPU du jeu", whole(last(7), "% d'un cœur")},
                {"Fils actifs", whole(last(8), "")},
                {"Température de la batterie", num(batteryC, "°C")},
                {"État thermique", thermalName(thermal)},
                {"Moteur de rendu", renderer},
                {"Avertissements / erreurs", warnings + " / " + errors},
                {"Diagnostic", modeName()},
            };
        }
        for (String[] r : rows) {
            LinearLayout l = row();
            TextView k = text(r[0], 13, 0xFFB0BEC5);
            l.addView(k, new LinearLayout.LayoutParams(dp(230), ViewGroup.LayoutParams.WRAP_CONTENT));
            l.addView(text(r[1], 13, Color.WHITE));
            box.addView(l);
        }
    }

    private void logFilter(LinearLayout box) {
        LinearLayout l = row();
        EditText search = new EditText(getContext());
        search.setHint("Rechercher");
        search.setText(filter);
        search.setTextColor(Color.WHITE);
        search.setHintTextColor(0xFF78909C);
        search.setSingleLine(true);
        search.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int c) {}
            @Override public void afterTextChanged(Editable s) {
                filter = s.toString();
            }
        });
        l.addView(search, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        String[] names = {"Tout", "Avert.+", "Erreurs"};
        for (int i = 0; i < 3; ++i) {
            final int lv = i;
            Button b = button(names[i], new View.OnClickListener() { @Override public void onClick(View v) {
                minLevel = lv;
                showTab(5);
            } });
            b.setAlpha(i == minLevel ? 1f : 0.55f);
            l.addView(b);
        }
        box.addView(l);
    }

    private static int level(String line) {
        if (line.contains("[ERROR]") || line.contains("[CRITICAL]")) return 2;
        if (line.contains("[WARNING]")) return 1;
        return 0;
    }

    private void logs(LinearLayout box, String channel, int min) {
        StringBuilder sb = new StringBuilder();
        int shown = 0;
        synchronized (lock) {
            java.util.Iterator<String> it = logLines.descendingIterator(); // newest first
            while (it.hasNext() && shown < 300) {
                String line = it.next();
                if (channel != null && !line.contains(channel)) continue;
                if (level(line) < min) continue;
                if (!filter.isEmpty() && !line.toLowerCase(Locale.ROOT).contains(filter.toLowerCase(Locale.ROOT))) continue;
                sb.append(line).append('\n');
                ++shown;
            }
        }
        TextView tv = text(shown == 0 ? "(aucune ligne)" : sb.toString(), 11, 0xFFE0E0E0);
        tv.setTypeface(Typeface.MONOSPACE);
        tv.setTextIsSelectable(true);
        box.addView(tv);
    }

    private void chart(LinearLayout box, String title, float[] values, int color, float reference) {
        box.addView(text(title, 12, 0xFFB0BEC5));
        Chart c = new Chart(getContext(), values, color, reference);
        box.addView(c, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(90)));
    }

    // ---- actions ----------------------------------------------------------
    private void setOpen(boolean o) {
        open = o;
        panel.setVisibility(o ? VISIBLE : GONE);
        toggle.setVisibility(o ? GONE : VISIBLE);
        if (o) refresh();
    }

    private String modeName() {
        return mode == 0 ? "Debug : désactivé" : mode == 1 ? "Debug : léger" : "Debug : complet";
    }

    private void cycleMode() {
        mode = (mode + 1) % 3;
        try {
            GameActivity.nativeSetDiagnostics(mode);
        } catch (UnsatisfiedLinkError e) {
            Log.w(TAG, "nativeSetDiagnostics: " + e);
        }
        modeButton.setText(modeName());
        refresh();
    }

    private void clearDisplay() {
        synchronized (lock) {
            logLines.clear();
            samples = 0;
            warnings = 0;
            errors = 0;
        }
        refresh();
    }

    private void export() {
        Handler h = work;
        if (h == null || dir == null) return;
        h.post(new Runnable() {
            @Override
            public void run() {
            String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date());
            File out = new File(new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "DBZ-Budokai"),
                                "diagnostic-" + stamp);
            int copied = 0;
            String err = null;
            File[] files = dir.listFiles();
            if (!out.mkdirs()) err = "dossier non créé : " + out;
            if (err == null && files != null) {
                for (File f : files) {
                    if (!f.isFile()) continue;
                    try (InputStream in = new FileInputStream(f); OutputStream o = new FileOutputStream(new File(out, f.getName()))) {
                        byte[] b = new byte[65536];
                        for (int n; (n = in.read(b)) > 0;) o.write(b, 0, n);
                        ++copied;
                    } catch (IOException e) {
                        err = f.getName() + " : " + e.getMessage();
                    }
                }
            }
            final String msg = err != null ? "Export incomplet : " + err : copied + " fichiers copiés dans " + out;
            Log.i(TAG, msg);
            ui.post(new Runnable() {
                @Override
                public void run() {
                    Toast.makeText(getContext(), msg, Toast.LENGTH_LONG).show();
                }
            });
            }
        });
    }

    // ---- small views ------------------------------------------------------
    private int dp(int v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private LinearLayout row() {
        LinearLayout l = new LinearLayout(getContext());
        l.setOrientation(LinearLayout.HORIZONTAL);
        l.setGravity(Gravity.CENTER_VERTICAL);
        return l;
    }

    private TextView text(String s, int sp, int color) {
        TextView t = new TextView(getContext());
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        return t;
    }

    private Button button(String s, View.OnClickListener l) {
        Button b = new Button(getContext());
        b.setText(s);
        b.setAllCaps(false);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        b.setMinHeight(0);
        b.setMinimumHeight(0);
        b.setPadding(dp(10), dp(4), dp(10), dp(4));
        b.setOnClickListener(l);
        return b;
    }

    /** A line of values over time, scaled to its maximum (and the reference line, e.g. 60 images/s). */
    private static final class Chart extends View {
        private final float[] v;
        private final float reference;
        private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG), grid = new Paint(), label = new Paint(Paint.ANTI_ALIAS_FLAG);

        Chart(Context ctx, float[] values, int color, float reference) {
            super(ctx);
            v = values;
            this.reference = reference;
            line.setColor(color);
            line.setStrokeWidth(3f);
            grid.setColor(0x40FFFFFF);
            label.setColor(0xFFB0BEC5);
            label.setTextSize(24f);
        }

        @Override
        protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight();
            c.drawColor(0x30000000);
            float max = reference;
            for (float x : v) if (!Float.isNaN(x) && x > max) max = x;
            if (max <= 0) max = 1;
            if (reference > 0) {
                float y = h - h * reference / max * 0.9f;
                c.drawLine(0, y, w, y, grid);
            }
            c.drawText(String.format(Locale.ROOT, "max %.1f", max), 6, 26, label);
            if (v.length < 2) {
                c.drawText("en attente de données", 6, h / 2, label);
                return;
            }
            float step = w / (v.length - 1), x0 = 0; // the readings kept, over the whole width
            for (int i = 1; i < v.length; ++i) {
                if (Float.isNaN(v[i - 1]) || Float.isNaN(v[i]) || v[i - 1] < 0 || v[i] < 0) continue;
                c.drawLine(x0 + step * (i - 1), h - h * v[i - 1] / max * 0.9f, x0 + step * i, h - h * v[i] / max * 0.9f, line);
            }
        }
    }
}
