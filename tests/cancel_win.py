# Grabber
# © Benoit Saint-Moulin - 2026
# Version du fichier : 1.6.0
# Fonction du fichier : Quiet test driver that records through the hidden program, cancels with the F8 message, then records again.

# cancel_win.py Grabber.exe workdir : a recording is cancelled (nothing saved, no temporary folder left), then a new one is made and saved.
# A second cancel pressed with nothing running must do nothing.
import glob, os, sys, tempfile
import testkit as kit

exe, work = sys.argv[1], sys.argv[2]
source = os.path.join(work, 'source.bmp')
kit.picture(source, 640, 360, kit.RED)
app = kit.Grabber(exe, work, {}, source=source)
bad = []


def leftovers():
    return glob.glob(os.path.join(tempfile.gettempdir(), 'grabber%d_*' % app.process.pid))


try:
    app.open()
    app.key(5)                                                 # nothing runs: nothing happens
    kit.pump(0.5)
    if app.count('cancelled'):
        bad.append('a cancel with nothing running did something')
    app.key(1)
    if not app.until('started 1', 40):
        sys.exit('the recording did not start')
    kit.pump(2.0)
    app.key(5)
    if not app.until('cancelled', 30):
        bad.append('the recording was not cancelled')
    kit.pump(0.5)
    if glob.glob(os.path.join(app.out, '*')):
        bad.append('something was saved after the cancel')
    if leftovers():
        bad.append('a temporary folder is left: ' + ', '.join(leftovers()))
    app.key(1)                                                 # a new recording starts at once
    if not app.until('started 1', 40, count=2):
        sys.exit('the second recording did not start')
    kit.pump(2.0)
    app.key(2)
    if not app.until('saved ', 90):
        bad.append('the second recording was not saved')
    kit.pump(0.5)
    if len(glob.glob(os.path.join(app.out, 'Capture-*.mp4'))) != 1:
        bad.append('there should be exactly one video')
    if leftovers():
        bad.append('a temporary folder is left after the save')
finally:
    app.close()
for b in bad:
    print('FAIL', b)
sys.exit(1 if bad else 0)
