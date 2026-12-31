# FR : Référence image et son du combat rejoué : empreintes enregistrées (-Save), puis comparées après une modification.
<#
Plays the scripted fight of bench_game.ps1 (SLPS-25174, no memory card, fixed
picture settings) and takes the SHA-256 of one picture per second of the
game and of all the sound it produced (DEC-181). Only the hashes are kept:
no picture nor sound of the game goes into the reference.

  -Save     writes the hashes to -Reference
  default   compares with -Reference: exit code 0 when all are the same, 1
            otherwise (the pictures that differ stay in <Out>\<Name>-snap)

The sound does not depend on the machine. The pictures depend on the GPU, its
driver and the renderer: compare on the machine that made the reference. A
different GPU, renderer or scale is refused, not reported as a regression.

Example:
  scripts\fight_reference.ps1 -Iso "D:\iso\Dragon Ball Z (Japan).iso" -Reference ref.json -Save
  scripts\fight_reference.ps1 -Iso "D:\iso\Dragon Ball Z (Japan).iso" -Reference ref.json
#>
param(
    [Parameter(Mandatory = $true)][string]$Iso,
    [Parameter(Mandatory = $true)][string]$Reference,
    [switch]$Save,
    [string]$Name = "reference",
    [string]$Game = "",
    [string]$Install = "$env:APPDATA\dbz-budokai-recomp\DBZ1\JAP",
    [ValidateSet("vulkan", "opengl", "direct3d11", "cpu")][string]$Renderer = "vulkan",
    [int]$RenderScale = 100,
    [int]$VBlanks = 6300,
    [string]$Out = (Join-Path $env:TEMP "dbz-bench")
)
$ErrorActionPreference = 'Stop'
if (-not $Save -and -not (Test-Path $Reference)) { throw "no reference in $Reference (make one with -Save)" }
New-Item -ItemType Directory -Force $Out | Out-Null
$snap = Join-Path $Out "$Name-snap"; $wav = Join-Path $Out "$Name.wav"; $ini = Join-Path $Out "$Name-display.ini"
if (Test-Path $snap) { Remove-Item (Join-Path $snap "f*.ppm") }
New-Item -ItemType Directory -Force $snap | Out-Null
@("window = 1280x720", "fullscreen = 0", "filter = sharp", "integer_scale = 0", "internal_scale = auto", "aspect = 16:9", "fps = auto",
  "renderer = $Renderer", "vsync = 0", "hdr = 0", "dynamic_scale = 0", "render_scale = $RenderScale") | Set-Content -Encoding ascii $ini
$extra = @{ PS2_RUNNER_RENDERER = $Renderer; PS2_RUNNER_SNAP_DIR = $snap; PS2_RUNNER_SNAP_EVERY = '60'; PS2_RUNNER_SNAP_FROM = '1200'
            PS2_RUNNER_WAV = $wav; PS2_RUNNER_INPUT = '0'; SDL_AUDIO_DRIVER = 'dummy' }
$bench = @{ Iso = $Iso; Name = $Name; Install = $Install; VBlanks = $VBlanks; Fight = $true; NoSave = $true; DisplayIni = $ini; Out = $Out; Extra = $extra }
if ($Game) { $bench.Game = $Game }
& (Join-Path $PSScriptRoot "bench_game.ps1") @bench | Out-Host
$status = Select-String -Path (Join-Path $Out "$Name.log") -Pattern 'runner: status renderer=(\S+) .*device=(.*)$' | Select-Object -First 1
if (-not $status) { throw "the game did not start: see $Out\$Name.log" }
$now = [ordered]@{
    game = 'SLPS-25174'; vblanks = $VBlanks; scale = $RenderScale
    renderer = $status.Matches[0].Groups[1].Value; device = $status.Matches[0].Groups[2].Value.Trim()
    sound = (Get-FileHash -Algorithm SHA256 $wav).Hash.ToLower(); pictures = [ordered]@{}
}
foreach ($f in Get-ChildItem $snap -Filter "f*.ppm" | Sort-Object Name) { $now.pictures[$f.BaseName] = (Get-FileHash -Algorithm SHA256 $f.FullName).Hash.ToLower() }
if ($now.pictures.Count -eq 0) { throw "no picture was taken: see $Out\$Name.log" }
if ($Save) {
    [IO.File]::WriteAllText($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Reference), ($now | ConvertTo-Json) + "`n")
    "reference saved: $($now.pictures.Count) pictures and the sound, $($now.renderer) on $($now.device)"
    exit 0
}
$ref = Get-Content -Raw $Reference | ConvertFrom-Json
foreach ($k in 'game', 'vblanks', 'scale', 'renderer', 'device') {
    if ("$($ref.$k)" -ne "$($now[$k])") { throw "the reference was made with $k = $($ref.$k), this run has $($now[$k]): not comparable" }
}
$names = @($ref.pictures.PSObject.Properties.Name)
$bad = @($names | Where-Object { $ref.pictures.$_ -ne $now.pictures[$_] })
$bad += @($now.pictures.Keys | Where-Object { $names -notcontains $_ })
$sound = $ref.sound -eq $now.sound
"pictures: $($names.Count - $bad.Count) of $($names.Count) identical; sound: $(if ($sound) { 'identical' } else { 'DIFFERENT' })"
if ($bad.Count) { "different: $($bad -join ', ') (in $snap)" }
if ($bad.Count -or -not $sound) { exit 1 }
exit 0
