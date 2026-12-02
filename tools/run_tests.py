#!/usr/bin/env python3
# FR : Lance tous les tests et ouvre le rapport dans le navigateur.
"""Run every test and open the results in a browser window.

Usage: tools/run_tests.py [--build build/debug-asan] [--no-open]

Runs ps2-tests (unit + real-ISO tests when PS2_TEST_ISO_SLPS25174 is set),
the execution tests of recompiled code (ps2-recomp-exec), the disassembler
oracles and the real-game function probe, then writes <build>/test-report.html and opens
it with the desktop's default browser. Exit status is non-zero if any test
failed, so it can still be used from scripts.
"""
import argparse
import datetime
import html
import json
import os
import platform
import re
import subprocess
import sys
import tempfile
import webbrowser

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def run_unit(build, exe="ps2-tests"):
    proc = subprocess.run([os.path.join(build, exe)], capture_output=True, text=True)
    tests, pending = [], []
    for line in proc.stderr.splitlines():
        m = re.match(r"^\[( OK |FAIL)\] (.*)$", line)
        if m:
            skipped = any("SKIP" in p for p in pending)
            status = "skip" if (m.group(1) == " OK " and skipped) else ("pass" if m.group(1) == " OK " else "fail")
            tests.append({"name": m.group(2), "status": status, "details": [p.strip() for p in pending]})
            pending = []
        elif line.startswith("  "):
            pending.append(line)
    return tests, proc.returncode


def run_oracle(build):
    if not os.environ.get("PS2_TEST_ISO_SLPS25174"):
        return None, 77
    proc = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "oracle", "run_oracle.py"),
                           os.path.join(build, "ps2-disasm")], capture_output=True, text=True)
    return proc.stdout + proc.stderr, proc.returncode


def run_game_probe(build):
    if not os.environ.get("PS2_TEST_ISO_SLPS25174"):
        return None, 77
    cc = os.environ.get("CC", "cc")
    proc = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tests", "recomp", "run_game_probe.py"),
                           os.path.join(build, "ps2-recomp"), cc, ROOT], capture_output=True, text=True)
    return proc.stdout + proc.stderr, proc.returncode


def run_stats(build):
    iso = os.environ.get("PS2_TEST_ISO_SLPS25174")
    if not iso:
        return None
    with tempfile.TemporaryDirectory(prefix="ps2-report-") as tmp:
        out = os.path.join(tmp, "stats.json")
        subprocess.run([os.path.join(build, "ps2-disasm"), iso, "--stats", out], check=True, capture_output=True)
        return json.load(open(out))


def page(tests, unit_rc, oracle_text, oracle_rc, stats, probe_text=None, probe_rc=77):
    n_pass = sum(t["status"] == "pass" for t in tests)
    n_fail = sum(t["status"] == "fail" for t in tests)
    n_skip = sum(t["status"] == "skip" for t in tests)
    oracle_state = {0: "pass", 77: "skip"}.get(oracle_rc, "fail")
    probe_state = {0: "pass", 77: "skip"}.get(probe_rc, "fail")
    ok = unit_rc == 0 and oracle_state != "fail" and probe_state != "fail"
    rows = []
    for t in tests:
        details = "".join(f"<div class='d'>{html.escape(d)}</div>" for d in t["details"])
        rows.append(f"<tr class='{t['status']}'><td><span class='dot'></span>{html.escape(t['name'])}{details}</td>"
                    f"<td class='st'>{t['status'].upper()}</td></tr>")
    stat_html = ""
    if stats:
        wc = stats["word_classes"]
        items = [("Fonctions", stats["functions"]), ("Mots de code", wc["code"]),
                 ("Tables de saut", stats["jump_tables"]), ("Sauts indirects non résolus", stats["unresolved_indirect_jumps"]),
                 ("Candidats rejetés", stats["rejected_candidates"]), ("Tours de découverte", stats["discovery_rounds"])]
        stat_html = "<h2>Analyse de " + html.escape(stats["executable"]) + "</h2><div class='grid'>" + "".join(
            f"<div class='tile'><div class='v'>{v:,}</div><div class='k'>{html.escape(k)}</div></div>".replace(",", " ")
            for k, v in items) + "</div>"
    oracle_html = "<p class='muted'>Oracles non exécutés : PS2_TEST_ISO_SLPS25174 n'est pas défini.</p>"
    if oracle_text is not None:
        oracle_html = f"<pre>{html.escape(oracle_text)}</pre>"
    probe_html = "<p class='muted'>Non exécuté : PS2_TEST_ISO_SLPS25174 n'est pas défini.</p>"
    if probe_text is not None:
        probe_html = f"<pre>{html.escape(probe_text)}</pre>"
    now = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    verdict = "Tous les tests passent" if ok else "Des tests échouent"
    return f"""<!doctype html>
<html lang="fr"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Tests PS2 Native Engine</title>
<style>
:root {{ --bg:#f6f7f9; --fg:#1b1f24; --muted:#5b6470; --card:#fff; --line:#e3e6ea; --pass:#1a7f37; --fail:#cf222e; --skip:#9a6700; }}
@media (prefers-color-scheme: dark) {{ :root {{ --bg:#0f1115; --fg:#e6e9ee; --muted:#9aa4b2; --card:#171a20; --line:#2a2f37; --pass:#3fb950; --fail:#f85149; --skip:#d29922; }} }}
body {{ margin:0; background:var(--bg); color:var(--fg); font:15px/1.5 system-ui,sans-serif; }}
main {{ max-width:960px; margin:0 auto; padding:24px 16px 48px; }}
h1 {{ font-size:22px; margin:0 0 4px; }} h2 {{ font-size:17px; margin:28px 0 10px; }}
.muted {{ color:var(--muted); }}
.banner {{ padding:14px 16px; border-radius:10px; background:var(--card); border:1px solid var(--line); border-left:6px solid {"var(--pass)" if ok else "var(--fail)"}; margin:16px 0; }}
.banner b {{ font-size:18px; }}
.counts span {{ margin-right:16px; }}
table {{ width:100%; border-collapse:collapse; background:var(--card); border:1px solid var(--line); border-radius:10px; overflow:hidden; }}
td {{ padding:8px 12px; border-top:1px solid var(--line); vertical-align:top; }}
tr:first-child td {{ border-top:none; }}
.st {{ width:70px; font-weight:600; font-size:12px; text-align:right; }}
.dot {{ display:inline-block; width:9px; height:9px; border-radius:50%; margin-right:9px; }}
.pass .dot {{ background:var(--pass); }} .pass .st {{ color:var(--pass); }}
.fail .dot {{ background:var(--fail); }} .fail .st {{ color:var(--fail); }}
.skip .dot {{ background:var(--skip); }} .skip .st {{ color:var(--skip); }}
.d {{ font-family:ui-monospace,monospace; font-size:12px; color:var(--muted); margin-left:18px; overflow-wrap:anywhere; }}
.grid {{ display:grid; grid-template-columns:repeat(auto-fill,minmax(150px,1fr)); gap:10px; }}
.tile {{ background:var(--card); border:1px solid var(--line); border-radius:10px; padding:12px; }}
.tile .v {{ font-size:22px; font-weight:650; }} .tile .k {{ color:var(--muted); font-size:13px; }}
pre {{ background:var(--card); border:1px solid var(--line); border-radius:10px; padding:12px; overflow-x:auto; font-size:12px; }}
</style></head><body><main>
<h1>Tests — PS2 Native Reconstruction Engine</h1>
<div class="muted">{now} · {html.escape(platform.system())} {html.escape(platform.machine())}</div>
<div class="banner"><b>{verdict}</b><div class="counts muted">
<span>{n_pass} réussis</span><span>{n_fail} échoués</span><span>{n_skip} ignorés</span><span>oracles : {oracle_state}</span><span>fonctions du jeu : {probe_state}</span></div></div>
{stat_html}
<h2>Tests unitaires, d'intégration et d'exécution du code recompilé</h2>
<table>{"".join(rows)}</table>
<h2>Oracles de désassemblage (LLVM, GNU mips:5900)</h2>
{oracle_html}
<h2>Fonctions réelles de SLPS-25174 recompilées et identifiées par comportement</h2>
{probe_html}
</main></body></html>
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default=os.path.join(ROOT, "build", "debug-asan"))
    ap.add_argument("--no-open", action="store_true")
    args = ap.parse_args()
    print("tests unitaires...", flush=True)
    tests, unit_rc = run_unit(args.build)
    print("exécution du code recompilé...", flush=True)
    exec_tests, exec_rc = run_unit(args.build, "ps2-recomp-exec")
    tests += exec_tests
    unit_rc = unit_rc or exec_rc
    print("oracles...", flush=True)
    oracle_text, oracle_rc = run_oracle(args.build)
    print("fonctions du jeu (recompilation complète, ~1 min)...", flush=True)
    probe_text, probe_rc = run_game_probe(args.build)
    stats = run_stats(args.build)
    report = os.path.join(args.build, "test-report.html")
    with open(report, "w", encoding="utf-8") as f:
        f.write(page(tests, unit_rc, oracle_text, oracle_rc, stats, probe_text, probe_rc))
    print("rapport :", report)
    if not args.no_open:
        webbrowser.open("file://" + os.path.abspath(report))
    return 0 if unit_rc == 0 and oracle_rc in (0, 77) and probe_rc in (0, 77) else 1


if __name__ == "__main__":
    sys.exit(main())
