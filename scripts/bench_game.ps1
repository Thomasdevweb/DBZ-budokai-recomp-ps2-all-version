# FR : Banc de mesure du jeu installé (Windows) : intro sans manette, ou combat COM contre COM rejoué (-Fight).
<#
Runs the installed SLPS-25174 build the way the launcher does and samples the
process: CPU time, peak working set and private bytes, GPU memory and 3D
engine use (Windows counters, every 0.5 s). The player's save and display
settings are copied, never written.

  -Fight   scripted pad presses from the boot to a fight (docs/performance/FIGHT_BENCH.md):
           new game without memory card, Versus, COM vs COM, Son Goku against
           Krillin, first stage; the fight runs on its own from VBLANK 5 760
           to Krillin's win near 10 500. Stops at VBLANK 10 300 unless -VBlanks.
  -NoSave  no memory card: always the same run (fight_reference.ps1).
  -RenderScale  render_scale of display.ini for this run (auto or 25..400).
  default  the intro without input, 5 400 VBLANK (90 s of the game).

Example:
  scripts\bench_game.ps1 -Iso "D:\iso\Dragon Ball Z (Japan).iso" -Name fight1 -Fight -DisplayIni my.ini -Extra @{PS2_NATIVE_VU='0'}
Measure one run at a time (another running game is refused): two at once share
the GPU and the memory and slow each other down. Pictures asked for with
PS2_RUNNER_SNAP_DIR are read back through the CPU (DEC-151): compare pictures
in one run, measure times in another.
Results: <Out>\<Name>.log (the game's log, "runner: live period" lines every
10 s) and one "run=" line printed at the end.
#>
param(
    [Parameter(Mandatory = $true)][string]$Iso,
    [string]$Name = "bench",
    [string]$Game = "",
    [string]$Install = "$env:APPDATA\dbz-budokai-recomp\DBZ1\JAP",
    [int]$VBlanks = 0,
    [switch]$Fight,
    [switch]$NoSave,
    [hashtable]$Extra = @{},
    [string]$DisplayIni = "",
    [string]$RenderScale = "",
    [string]$Out = (Join-Path $env:TEMP "dbz-bench")
)
$ErrorActionPreference = 'Stop'
if (Get-Process ps2-game -ErrorAction SilentlyContinue) { throw "ps2-game is already running: close it first (the measures would be wrong)" }
$root = "$env:APPDATA\dbz-budokai-recomp"
if (-not $Game) { $Game = Join-Path (Split-Path $Install -Parent | Split-Path -Parent) "bin\ps2-game.exe" }
if (-not (Test-Path $Game)) { throw "ps2-game.exe not found: $Game (use -Game)" }
if (-not (Test-Path "$Install\image.bin")) { throw "no installed game in $Install (use -Install)" }
$fightPresses = "start@1300,start@1900,up@2200,circle@2260,circle@2400,right@3050,circle@3150," +
                "down@3700,down@3760,down@3820,circle@3900,circle@4200," +
                "circle@4460,circle@4600,circle@4720,circle@5000"
if ($VBlanks -le 0) { $VBlanks = if ($Fight) { 10300 } else { 5400 } }
New-Item -ItemType Directory -Force $Out | Out-Null
$save = Join-Path $Out "save-$Name"; $cfg = Join-Path $Out "cfg-$Name"
Remove-Item -Recurse -Force $save, $cfg -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $save, $cfg | Out-Null
$card = "$root\save\DBZ1\JAP\card0.ps2"
if (-not $NoSave -and (Test-Path $card)) { Copy-Item $card $save }
$ini = if ($DisplayIni) { $DisplayIni } else { "$root\config\DBZ1\JAP\display.ini" }
if (Test-Path $ini) { Copy-Item $ini "$cfg\display.ini" }
if ($RenderScale) {
    $lines = @(if (Test-Path "$cfg\display.ini") { Get-Content "$cfg\display.ini" | Where-Object { $_ -notmatch '^\s*render_scale\s*=' } })
    $lines + "render_scale = $RenderScale" | Set-Content -Encoding ascii "$cfg\display.ini"
}
$log = Join-Path $out "$Name.log"
$psi = New-Object Diagnostics.ProcessStartInfo $Game
$psi.Arguments = "`"$Install\image.bin`" 00100008 `"$Out\$Name.ppm`""
$psi.UseShellExecute = $false
$psi.RedirectStandardError = $true; $psi.RedirectStandardOutput = $true
$psi.WorkingDirectory = $Out
$e = $psi.EnvironmentVariables
$e['PS2_RUNNER_ISO'] = $Iso
$e['PS2_RUNNER_GAMELIB'] = "$Install\game.dll"
$e['PS2_RUNNER_MC_DIR'] = $save
$e['PS2_RUNNER_DISPLAY'] = "$cfg\display.ini"
$e['PS2_RUNNER_TITLE'] = "bench $Name"
$e['PS2_RUNNER_THREADS'] = '1'; $e['PS2_VK_HARDWARE'] = '1'; $e['PS2_RUNNER_HOLD'] = '0'
$e['PS2_RUNNER_GAME_ID'] = 'SLPS-25174'
$e['PS2_RUNNER_VBLANKS'] = "$VBlanks"; $e['PS2_RUNNER_BENCH'] = '1'; $e['PS2_RUNNER_STATS_EVERY'] = '600'
if ($Fight) { $e['PS2_RUNNER_PRESS'] = $fightPresses }
foreach ($k in $Extra.Keys) { $e[$k] = $Extra[$k] }
$p = [Diagnostics.Process]::Start($psi)
$errTask = $p.StandardError.ReadToEndAsync(); $outTask = $p.StandardOutput.ReadToEndAsync()
$peakWs = 0; $peakPriv = 0; $peakShared = 0; $gpuBusy = @()
$sw = [Diagnostics.Stopwatch]::StartNew()
while (-not $p.HasExited) {
    try { $p.Refresh(); if ($p.WorkingSet64 -gt $peakWs) { $peakWs = $p.WorkingSet64 }; if ($p.PrivateMemorySize64 -gt $peakPriv) { $peakPriv = $p.PrivateMemorySize64 } } catch {}
    try {
        $gm = @(Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory | Where-Object { $_.Name -like "pid_$($p.Id)_*" })
        $sh = ($gm | Measure-Object SharedUsage -Sum).Sum
        if ($sh -gt $peakShared) { $peakShared = $sh }
        $ge = @(Get-CimInstance Win32_PerfFormattedData_GPUPerformanceCounters_GPUEngine | Where-Object { $_.Name -like "pid_$($p.Id)_*engtype_3D" })
        $gpuBusy += ($ge | Measure-Object UtilizationPercentage -Sum).Sum
    } catch {}
    if ($sw.Elapsed.TotalSeconds -gt 900) { $p.Kill(); "timeout" }
    Start-Sleep -Milliseconds 500
}
$p.WaitForExit()
($outTask.Result + $errTask.Result) | Set-Content -Encoding utf8 $log
$gpuAvg = if ($gpuBusy.Count) { ($gpuBusy | Measure-Object -Average).Average } else { -1 }
"run={0} exit={1} wall_s={2:N1} cpu_s={3:N1} peak_ws_mib={4} peak_private_mib={5} gpu_shared_peak_mib={6} gpu3d_avg_pct={7:N1}" -f $Name, $p.ExitCode, $sw.Elapsed.TotalSeconds, $p.TotalProcessorTime.TotalSeconds, [int]($peakWs / 1MB), [int]($peakPriv / 1MB), [int]($peakShared / 1MB), $gpuAvg
