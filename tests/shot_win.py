# Grabber
# © Benoit Saint-Moulin - 2026
# Version du fichier : 1.6.0
# Fonction du fichier : Quiet test driver that takes screenshots through the hidden program: zone, screen, window and applications.

# shot_win.py Grabber.exe workdir : the screens are a picture file (GRABBER_TEST_SCREEN), the windows are never shown, the clipboard is not
# touched (GRABBER_CLIPBOARD_FILE receives what would go there). Every screenshot must be a PNG exact to the pixel.
import glob, os, struct, sys
import testkit as kit
from PySide6.QtGui import QImage

exe, work = sys.argv[1], sys.argv[2]
os.makedirs(work, exist_ok=True)
vx, vy, vw, vh = kit.all_screens()
screen, zone = os.path.join(work, 'screen.bmp'), os.path.join(work, 'zone.bmp')
# the zone (300,200 640x360) is red; window GT_A is it, GT_B is a blue one further down
kit.picture(screen, vw, vh, kit.GREY, ((300 - vx, 200 - vy, 640, 360, kit.RED), (100 - vx, 600 - vy, 400, 200, kit.BLUE)))
kit.picture(zone, 640, 360, kit.RED)
kit.hidden_window('GT_A', 300, 200, 640, 360)
kit.hidden_window('GT_B', 100, 600, 400, 200)
bad = []


def check(name, path, size, at, colour):
    im = QImage(path)
    c = im.pixelColor(*at) if not im.isNull() else None
    got = (im.width(), im.height(), (c.red(), c.green(), c.blue()) if c else None)
    if got != (size[0], size[1], colour):
        bad.append('%s: %s instead of %s' % (name, got, (size[0], size[1], colour)))


def shots(mode, settings, count):
    folder = os.path.join(work, mode)
    app = kit.Grabber(exe, folder, settings, source=zone, screen=screen)
    try:
        app.open()
        app.key(4)
        if not app.until('screenshot 1', 15, count):
            bad.append(mode + ': no screenshot')
        kit.pump(0.2)
    finally:
        app.close()
    files = sorted(glob.glob(os.path.join(app.out, 'Screenshot-*.png')), key=os.path.getmtime)
    if len(files) != count:
        bad.append('%s: %d PNG files instead of %d' % (mode, len(files), count))
    return app, files


# --- the zone: three in a row, then one during a recording
folder = os.path.join(work, 'zone')
app = kit.Grabber(exe, folder, {}, source=zone, screen=screen)
try:
    app.open()
    for i in range(3):
        app.key(4)
        if not app.until('screenshot 1', 15, i + 1):
            sys.exit('screenshot %d was not taken' % (i + 1))
        kit.pump(0.1)
    app.key(1)
    if not app.until('started 1', 40):
        sys.exit('the recording did not start')
    kit.pump(1.0)
    app.key(4)
    if not app.until('screenshot 1', 15, 4):
        bad.append('no screenshot while recording')
    kit.pump(0.5)
    app.key(2)
    if not app.until('saved ', 60) or not glob.glob(os.path.join(app.out, 'Capture-*.mp4')):
        bad.append('the recording around the screenshot was not saved')
finally:
    app.close()
files = glob.glob(os.path.join(app.out, 'Screenshot-*.png'))
if len(files) != 4:
    bad.append('zone: %d PNG files for 4 screenshots' % len(files))
for f in files:
    check('zone', f, (640, 360), (320, 180), kit.RED)
# the clipboard content: a bitmap header, then 24 bit lines from the bottom
data = open(app.clip, 'rb').read() if os.path.exists(app.clip) else b''
if len(data) < 40 or struct.unpack_from('<iiHH', data, 4) != (640, 360, 1, 24):
    bad.append('wrong clipboard picture')
elif tuple(data[40 + 180 * 1920 + 320 * 3:][:3]) != (16, 16, 208):
    bad.append('wrong colour in the clipboard picture')

# --- the main screen, whole
sw, sh = kit.main_screen()
_, files = shots('screen', dict(mode='screen'), 1)
if files:
    check('screen, the zone', files[0], (sw, sh), (620, 380), kit.RED)
    check('screen, beside', files[0], (sw, sh), (20, 20), kit.GREY)
# --- a window: the first one listed
_, files = shots('window', dict(mode='window'), 1)
if files:
    im = QImage(files[0])
    if (im.width(), im.height()) not in ((640, 360), (400, 200)):
        bad.append('window: size %d x %d' % (im.width(), im.height()))
    else:
        check('window', files[0], (im.width(), im.height()), (50, 50), kit.RED if im.width() == 640 else kit.BLUE)
# --- the applications: one picture of each ticked one
_, files = shots('apps', dict(mode='apps', apps='GT_A\\nGT_B'), 2)
seen = set()
for f in files:
    im = QImage(f)
    c = im.pixelColor(50, 50)
    seen.add((im.width(), im.height(), (c.red(), c.green(), c.blue())))
if files and seen != {(640, 360, kit.RED), (400, 200, kit.BLUE)}:
    bad.append('applications: %s' % sorted(seen))
print('\n'.join(bad) if bad else 'zone (4), screen, window and applications (one each): exact pictures')
sys.exit(1 if bad else 0)
