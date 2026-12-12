# Grabber
# © Benoit Saint-Moulin - 2026
# Version du fichier : 1.6.0
# Fonction du fichier : Quiet end to end test script that runs Grabber.exe on picture files and checks pixels, recordings and screenshots.

# End to end checks of Grabber.exe, quiet: no window is shown, the focus and the mouse are left alone. Picture files stand for the screen
# (GRABBER_TEST_SOURCE, GRABBER_TEST_SCREEN), so the capture of the real screen is not checked here: that is e2e_screen.ps1, on request only.
# Three short tones are played (the sound of the PC is recorded for real). The processor encodes: no graphics card is loaded.
#   powershell -File tests\e2e.ps1 [-Exe path\to\Grabber.exe]
# Needs Python with PySide6 (GRABBER_TEST_PYTHON, or python on the PATH), and ffmpeg/ffprobe on the PATH.
param([string]$Exe = (Join-Path (Split-Path -Parent $PSScriptRoot) 'Grabber.exe'))
$ErrorActionPreference = 'Stop'
$py = if ($env:GRABBER_TEST_PYTHON) { $env:GRABBER_TEST_PYTHON } else { 'python' }
$work = Join-Path $env:TEMP 'grabber_e2e'
if (Test-Path $work) { Remove-Item $work -Recurse -Force }
New-Item -ItemType Directory -Force $work | Out-Null
$env:GRABBER_HOME = Join-Path $work 'home'
$env:GRABBER_TEST_QUIET = '1'
$env:GRABBER_TEST_SOURCE = ''
$env:GRABBER_TEST_SCREEN = ''
$env:PYTHONDONTWRITEBYTECODE = '1'
$src = Join-Path $work 'pictures'
& $py (Join-Path $PSScriptRoot 'testkit.py') pictures $src
if ($LASTEXITCODE -ne 0) { Write-Host 'FAIL  the test pictures'; exit 1 }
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

# 1. the window draws (a picture of it, then it quits)
$shot = Join-Path $work 'window.png'
$rc = Run-Exe @('--shot', $shot) 30
Check 'window picture' ($rc -eq 0 -and (Test-Path $shot)) "exit $rc"

# 1b. mouse messages sent to the hidden window: a radio button and two boxes change state
$res = Join-Path $work 'click.txt'
$rc = Run-Exe @('--shot', "click:$res") 30
$txt = if (Test-Path $res) { (Get-Content $res -Raw).Trim() } else { '' }
Check 'mouse clicks' ($txt -eq 'ok') $txt

# 2. a zone: a red picture stands for it
$env:GRABBER_TEST_SOURCE = Join-Path $src 'red.bmp'
$out = Join-Path $work 'zone'
$rc = Run-Exe @('--rec-test', $out, '3', '300', '200', '640', '360') 90
$mp4 = Get-ChildItem $out -Filter *.mp4 -ErrorAction SilentlyContinue | Select-Object -First 1
Check 'zone recording' ($rc -eq 0 -and $mp4) "exit $rc"
if ($mp4) {
    $wh = & ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 $mp4.FullName
    Check 'zone size 640x360' ($wh -eq '640,360') $wh
    Check 'zone colour red' (Near (Pixel $mp4.FullName 1.5 'crop=2:2:iw/2:ih/2') 208 16 16)
    $fr = & ffprobe -v error -select_streams v:0 -show_entries stream=r_frame_rate -of csv=p=0 $mp4.FullName
    Check 'zone at 30 fps by default' ($fr -eq '30/1') $fr
}

# 2a. the same zone at 60 fps with a compression set by hand (Advanced...): 60 pictures a second kept, the sound at its bitrate
$out = Join-Path $work 'zone60'
$rc = Run-Exe @('--rec-test', $out, '3', '300', '200', '640', '360', 'sound', 'fps:60', 'crf:30', 'abr:192') 90
$mp4 = Get-ChildItem $out -Filter *.mp4 -ErrorAction SilentlyContinue | Select-Object -First 1
Check '60 fps recording' ($rc -eq 0 -and $mp4) "exit $rc"
if ($mp4) {
    $fr = & ffprobe -v error -select_streams v:0 -show_entries stream=r_frame_rate -of csv=p=0 $mp4.FullName
    $n = [int](& ffprobe -v error -count_frames -select_streams v:0 -show_entries stream=nb_read_frames -of csv=p=0 $mp4.FullName)
    Check '60 fps kept' ($fr -eq '60/1' -and $n -ge 120) "$fr, $n pictures"
    $ab = [int](& ffprobe -v error -select_streams a:0 -show_entries stream=bit_rate -of csv=p=0 $mp4.FullName)
    Check 'sound at 192 kb/s' ($ab -gt 150000 -and $ab -lt 230000) "$ab"
}

# 2b. AVI and PNG sequence of the same zone: full size, and the very colour of the picture (nothing is compressed away)
$av = Join-Path $work 'avi'
$rcA = Run-Exe @('--rec-test', $av, '2', '300', '200', '640', '360', 'avi') 90
$pn = Join-Path $work 'png'
$rcP = Run-Exe @('--rec-test', $pn, '2', '300', '200', '640', '360', 'png') 90
$env:GRABBER_TEST_SOURCE = ''
$avi = Get-ChildItem $av -Filter *.avi -ErrorAction SilentlyContinue | Select-Object -First 1
Check 'AVI recording' ($rcA -eq 0 -and $avi) "exit $rcA"
if ($avi) {
    $info = & ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height,pix_fmt -of csv=p=0 $avi.FullName
    Check 'AVI is not compressed' ($info -eq 'rawvideo,640,360,bgr24') $info
    $px = Pixel $avi.FullName 1.0 'crop=2:2:iw/2:ih/2'
    Check 'AVI colour exact' ($px[0] -eq 208 -and $px[1] -eq 16 -and $px[2] -eq 16) ($px -join ',')
}
$seq = Get-ChildItem $pn -Directory -Filter Capture-* -ErrorAction SilentlyContinue | Select-Object -First 1
$pics = if ($seq) { @(Get-ChildItem $seq.FullName -Filter frame_*.png) } else { @() }
Check 'PNG sequence' ($rcP -eq 0 -and $pics.Count -ge 40 -and $pics.Count -le 140) "exit $rcP, $($pics.Count) pictures"
if ($pics.Count -gt 10) {
    $info = & ffprobe -v error -show_entries stream=codec_name,width,height,pix_fmt -of csv=p=0 $pics[10].FullName
    $px = Pixel $pics[10].FullName 0 'crop=2:2:iw/2:ih/2'
    Check 'PNG pictures exact' ($info -eq 'png,640,360,rgb24' -and $px[0] -eq 208 -and $px[1] -eq 16 -and $px[2] -eq 16) "$info $($px -join ',')"
}

# 2c. screenshots: a zone several in a row and during a recording, a screen, a window, one of each ticked application
$sh = Join-Path $work 'shots'
New-Item -ItemType Directory -Force $sh | Out-Null
& $py (Join-Path $PSScriptRoot 'shot_win.py') $Exe $sh
Check 'screenshots' ($LASTEXITCODE -eq 0) "exit $LASTEXITCODE"

# 3. several applications: red, then black (an application that is not ticked in front), blue, red; the camera in the corner; an intro first
$env:GRABBER_TEST_SOURCE = Join-Path $src 'apps\source.bmp'
$out = Join-Path $work 'apps'
$rc = Run-Exe @('--apps-test', $out, 'GT_A', 'GT_B', 'GT_C') 120
$mp4 = Get-ChildItem $out -Filter *.mp4 -ErrorAction SilentlyContinue | Select-Object -First 1
Check 'applications recording' ($rc -eq 0 -and $mp4) "exit $rc"
if ($mp4) {
    $f = $mp4.FullName
    $c = 'crop=2:2:iw/2:ih/2'
    Check 'intro is black' (Near (Pixel $f 0.5 $c) 0 0 0)
    # counted from the end: the last A lasts 1 s, B and C 2 s each before it; how long the capture took to start does not matter
    $len = [double]::Parse((& ffprobe -v error -show_entries format=duration -of csv=p=0 $f), [Globalization.CultureInfo]::InvariantCulture)
    $at = { param($back) ($len - $back).ToString('0.00', [Globalization.CultureInfo]::InvariantCulture) }
    Check 'A in front is red' (Near (Pixel $f (& $at 6.0) $c) 208 16 16)
    Check 'C in front is black' (Near (Pixel $f (& $at 4.0) $c) 0 0 0)
    Check 'B in front is blue' (Near (Pixel $f (& $at 2.0) $c) 16 48 208)
    Check 'webcam in the corner' ((Pixel $f (& $at 4.0) 'crop=2:2:iw-60:30')[1] -gt 150)
}


# 3b. the sound and the picture are together: the picture turns white and a tone starts at the same moment
$tone = Join-Path $work 'tone.wav'
& ffmpeg -v error -y -f lavfi -i 'sine=frequency=880:duration=0.6' -af volume=0.35 $tone
$env:GRABBER_TEST_SOURCE = Join-Path $src 'black.bmp'
$out = Join-Path $work 'sync'
$rc = Run-Exe @('--sync-test', $out, $tone, (Join-Path $src 'white.bmp')) 90
$env:GRABBER_TEST_SOURCE = ''
$mp4 = Get-ChildItem $out -Filter *.mp4 -ErrorAction SilentlyContinue | Select-Object -First 1
Check 'sync recording' ($rc -eq 0 -and $mp4) "exit $rc"
if ($mp4) {
    $f = $mp4.FullName
    $tw = $null
    for ($t = 1.0; $t -lt 8.0 -and -not $tw; $t += 0.1) { if ((Pixel $f $t 'crop=2:2:iw/2:ih/2')[0] -gt 200) { $tw = $t } }
    $log = (& cmd /c "ffmpeg -hide_banner -i ""$f"" -af silencedetect=noise=-45dB:d=0.15 -f null NUL 2>&1") | Out-String
    $m = [regex]::Match($log, 'silence_end: ([0-9.]+)')
    if ($tw -and $m.Success) {
        $ta = [double]::Parse($m.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture)
        Check 'sound and picture within 0.3 s' ([Math]::Abs($ta - $tw) -lt 0.3) ("picture {0:N2} s, sound {1:N2} s" -f $tw, $ta)
    } else {
        Check 'sound and picture within 0.3 s' $false "picture $tw, sound $($m.Success) (is something muting the PC?)"
    }
}
# 3b2. cancel: the recording is thrown away (no video, no temporary folder) and a new one can be made and saved at once
$cw = Join-Path $work 'cancel'
New-Item -ItemType Directory -Force $cw | Out-Null
& $py (Join-Path $PSScriptRoot 'cancel_win.py') $Exe $cw
Check 'cancel then record again' ($LASTEXITCODE -eq 0) "exit $LASTEXITCODE"
# 3c. pause and resume: what happens during the pause (a blue picture, a tone) is not in the video, sound and picture stay together,
# and the icon beside the clock follows (0 ready, 1 recording, 2 paused, 3 busy)
$pw = Join-Path $work 'pause'
New-Item -ItemType Directory -Force $pw | Out-Null
Copy-Item $tone (Join-Path $pw 'tone.wav')
& $py (Join-Path $PSScriptRoot 'pause_win.py') $Exe $pw
$rc = $LASTEXITCODE
$mp4 = Get-ChildItem (Join-Path $pw 'out') -Filter *.mp4 -ErrorAction SilentlyContinue | Select-Object -First 1
Check 'paused recording' ($rc -eq 0 -and $mp4) "exit $rc"
$tr = if (Test-Path (Join-Path $pw 'trace.txt')) { Get-Content (Join-Path $pw 'trace.txt') } else { @() }
$icons = ($tr | ForEach-Object { if ($_ -match ' tray (\d) 1 ') { $Matches[1] } }) -join ''
Check 'icon beside the clock follows' ($icons -eq '0312130') $icons
if ($mp4) {
    $f = $mp4.FullName
    $len = [double]::Parse((& ffprobe -v error -show_entries format=duration -of csv=p=0 $f), [Globalization.CultureInfo]::InvariantCulture)
    Check 'pause is cut out' ($len -gt 6.0 -and $len -lt 10.0) ("{0:N2} s for 7 s recorded and 4 s paused" -f $len)
    $blue = 0
    $tw = $null
    for ($t = 0.1; $t -lt $len - 0.1; $t += 0.2) {
        $px = Pixel $f $t 'crop=2:2:iw/2:ih/2'
        if (Near $px 16 48 208) { $blue++ }
        if (-not $tw -and $px[0] -gt 200 -and $px[2] -gt 200) { $tw = $t }
    }
    Check 'nothing of the pause is seen' ($blue -eq 0) "$blue blue pictures"
    $log = (& cmd /c "ffmpeg -hide_banner -i ""$f"" -af silencedetect=noise=-45dB:d=0.15 -f null NUL 2>&1") | Out-String
    $m = [regex]::Match($log, 'silence_end: ([0-9.]+)')
    if ($tw -and $m.Success) {
        $ta = [double]::Parse($m.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture)
        Check 'sound still with the picture after a pause' ([Math]::Abs($ta - $tw) -lt 0.4) ("picture {0:N2} s, sound {1:N2} s" -f $tw, $ta)
    } else {
        Check 'sound still with the picture after a pause' $false "picture $tw, sound $($m.Success)"
    }
}

# 4. the zone picker answers a drag (its messages: the mouse stays where it is)
$res = Join-Path $work 'picker.txt'
$rc = Run-Exe @('--picker-test', $res) 30
$txt = if (Test-Path $res) { (Get-Content $res -Raw).Trim() } else { '' }
Check 'zone picker' ($txt -eq 'zone 500 400 300 250') $txt

Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
if ($fail) { Write-Host "$fail check(s) failed"; exit 1 }
Write-Host 'all checks passed'
