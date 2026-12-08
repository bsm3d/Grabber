# Grabber
# © Benoit Saint-Moulin - 2026
# Version du fichier : 1.5.0
# Fonction du fichier : On screen test script that records real test windows, only on request since it takes over the screen and the mouse.

# The checks e2e.ps1 cannot do: the capture of the real screen. It SHOWS windows, TAKES the focus and MOVES the mouse for about a minute,
# so it does nothing without its switch. Only pixels of the test windows are measured; keep the PC still while it runs.
#   powershell -File tests\e2e_screen.ps1 -TakeTheScreen [-Exe path\to\Grabber.exe]
# Needs Python with PySide6 (GRABBER_TEST_PYTHON, or python on the PATH), and ffmpeg/ffprobe on the PATH.
param([switch]$TakeTheScreen, [string]$Exe = (Join-Path (Split-Path -Parent $PSScriptRoot) 'Grabber.exe'))
$ErrorActionPreference = 'Stop'
if (-not $TakeTheScreen) {
    Write-Host 'This script shows windows, takes the focus and moves the mouse. Run it with -TakeTheScreen; e2e.ps1 is the quiet one.'
    exit 2
}
$py = if ($env:GRABBER_TEST_PYTHON) { $env:GRABBER_TEST_PYTHON } else { 'python' }
$work = Join-Path $env:TEMP 'grabber_e2e_screen'
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory -Force $work | Out-Null
$env:GRABBER_HOME = Join-Path $work 'home'
$env:GRABBER_TEST_QUIET = ''
$env:GRABBER_TEST_SOURCE = ''
$env:GRABBER_TEST_SCREEN = ''
$env:PYTHONDONTWRITEBYTECODE = '1'
# with two NVIDIA cards the encoding of the tests goes to the second one, the first one draws the desktop
if (@(Get-CimInstance Win32_VideoController | Where-Object Name -like '*NVIDIA*').Count -gt 1) {
    $env:CUDA_DEVICE_ORDER = 'PCI_BUS_ID'
    $env:CUDA_VISIBLE_DEVICES = '1'
}
$fail = 0
function Check($name, $ok, $info = '') { if ($ok) { Write-Host "ok    $name $info" } else { Write-Host "FAIL  $name $info"; $script:fail++ } }
function Pixel($file, $ss, $crop) {
    $tmp = Join-Path $work 'px.bin'
    & cmd /c "ffmpeg -v error -y -ss $ss -i `"$file`" -frames:v 1 -vf $crop -f rawvideo -pix_fmt rgb24 `"$tmp`""
    $b = [IO.File]::ReadAllBytes($tmp)
    return @([int]$b[0], [int]$b[1], [int]$b[2])
}
function Near($rgb, $r, $g, $b) { return ([Math]::Abs($rgb[0] - $r) -lt 40 -and [Math]::Abs($rgb[1] - $g) -lt 40 -and [Math]::Abs($rgb[2] - $b) -lt 40) }
function Run-Exe($args_, $seconds) {
    $p = Start-Process $Exe -ArgumentList $args_ -PassThru
    if (-not $p.WaitForExit($seconds * 1000)) { Stop-Process $p -Force; return -1 }
    return $p.ExitCode
}
$c = 'crop=2:2:iw/2:ih/2'

# 1. a zone over a red test window, as MP4 and as AVI
$red = Start-Process $py -ArgumentList (Join-Path $PSScriptRoot 'topwin.py'), 'GT_RED', '#d01010', '300', '200', '640', '360' -PassThru
Start-Sleep 4
$out = Join-Path $work 'zone'
$rc = Run-Exe @('--rec-test', $out, '3', '300', '200', '640', '360') 90
$av = Join-Path $work 'avi'
$rcA = Run-Exe @('--rec-test', $av, '2', '300', '200', '640', '360', 'avi') 90
Stop-Process $red -Force
$mp4 = Get-ChildItem $out -Filter *.mp4 -ErrorAction SilentlyContinue | Select-Object -First 1
Check 'zone recording of the screen' ($rc -eq 0 -and $mp4) "exit $rc"
if ($mp4) { Check 'zone colour red' (Near (Pixel $mp4.FullName 1.5 $c) 208 16 16) }
$avi = Get-ChildItem $av -Filter *.avi -ErrorAction SilentlyContinue | Select-Object -First 1
Check 'AVI recording of the screen' ($rcA -eq 0 -and $avi) "exit $rcA"
if ($avi) {
    $px = Pixel $avi.FullName 1.0 $c
    Check 'AVI colour exact' ($px[0] -eq 208 -and $px[1] -eq 16 -and $px[2] -eq 16) ($px -join ',')
}

# 2. several applications brought to the front one after the other: red, black (not ticked), blue, red
$procs = @()
foreach ($t in @(@('GT_A', '#d01010', 100, 100, 600, 400), @('GT_B', '#1030d0', 300, 200, 640, 420), @('GT_C', '#10a010', 1000, 300, 500, 300))) {
    $procs += Start-Process $py -ArgumentList (Join-Path $PSScriptRoot 'apps_win.py'), $t[0], $t[1], $t[2], $t[3], $t[4], $t[5] -PassThru
}
Start-Sleep 6
$out = Join-Path $work 'apps'
$rc = Run-Exe @('--apps-test', $out, 'GT_A', 'GT_B', 'GT_C') 120
$procs | ForEach-Object { Stop-Process $_ -Force }
$mp4 = Get-ChildItem $out -Filter *.mp4 -ErrorAction SilentlyContinue | Select-Object -First 1
Check 'applications recording of the screen' ($rc -eq 0 -and $mp4) "exit $rc"
if ($mp4) {
    $f = $mp4.FullName
    $len = [double]::Parse((& ffprobe -v error -show_entries format=duration -of csv=p=0 $f), [Globalization.CultureInfo]::InvariantCulture)
    $at = { param($back) ($len - $back).ToString('0.00', [Globalization.CultureInfo]::InvariantCulture) }
    Check 'A in front is red' (Near (Pixel $f (& $at 6.0) $c) 208 16 16)
    Check 'C in front is black' (Near (Pixel $f (& $at 4.0) $c) 0 0 0)
    Check 'B in front is blue' (Near (Pixel $f (& $at 2.0) $c) 16 48 208)
}

# 3. a window of Grabber turns white as a tone starts
$tone = Join-Path $work 'tone.wav'
& ffmpeg -v error -y -f lavfi -i 'sine=frequency=880:duration=0.6' -af volume=0.35 $tone
$out = Join-Path $work 'sync'
$rc = Run-Exe @('--sync-test', $out, $tone) 90
$mp4 = Get-ChildItem $out -Filter *.mp4 -ErrorAction SilentlyContinue | Select-Object -First 1
Check 'sync recording of the screen' ($rc -eq 0 -and $mp4) "exit $rc"
if ($mp4) {
    $f = $mp4.FullName
    $tw = $null
    for ($t = 1.0; $t -lt 8.0 -and -not $tw; $t += 0.1) { if ((Pixel $f $t $c)[0] -gt 200) { $tw = $t } }
    $log = (& cmd /c "ffmpeg -hide_banner -i ""$f"" -af silencedetect=noise=-45dB:d=0.15 -f null NUL 2>&1") | Out-String
    $m = [regex]::Match($log, 'silence_end: ([0-9.]+)')
    if ($tw -and $m.Success) {
        $ta = [double]::Parse($m.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture)
        Check 'sound and picture within 0.3 s' ([Math]::Abs($ta - $tw) -lt 0.3) ("picture {0:N2} s, sound {1:N2} s" -f $tw, $ta)
    } else {
        Check 'sound and picture within 0.3 s' $false "picture $tw, sound $($m.Success) (is something muting the PC?)"
    }
}

# 4. the zone picker answers a drag of the real mouse
$res = Join-Path $work 'picker.txt'
$rc = Run-Exe @('--picker-test', $res) 30
$txt = if (Test-Path $res) { (Get-Content $res -Raw).Trim() } else { '' }
Check 'zone picker with the mouse' ($txt -eq 'zone 500 400 300 250') $txt

Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
if ($fail) { Write-Host "$fail check(s) failed"; exit 1 }
Write-Host 'all checks passed'
