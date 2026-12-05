# Grabber
# © Benoit Saint-Moulin - 2026
# Version du fichier : 1.3.0
# Fonction du fichier : Test driver that records its own window through Grabber, pauses and resumes it with the keys' messages.

# pause_win.py Grabber.exe workdir : red is recorded, then a pause during which the window is blue and a tone plays, then green,
# then white with a second tone. Neither the blue nor the first tone may be in the video. GRABBER_TRACE gets what the program did.
import ctypes, os, subprocess, sys, time, winsound
from ctypes import wintypes
from PySide6.QtWidgets import QApplication, QWidget
from PySide6.QtCore import Qt

exe, work = sys.argv[1], sys.argv[2]
user = ctypes.windll.user32
WM_HOTKEY, WM_CLOSE = 0x0312, 0x0010
home, out, trace = os.path.join(work, 'home'), os.path.join(work, 'out'), os.path.join(work, 'trace.txt')
os.makedirs(home, exist_ok=True)
with open(os.path.join(home, 'settings.ini'), 'w', encoding='utf-8') as f:
    f.write('[General]\nmode=zone\nsound=true\ncursor=false\nclicks=false\nglobal_keys=false\ndir=%s\n' % out.replace('\\', '/'))

app = QApplication([])
wd = QWidget()
wd.setWindowFlags(Qt.WindowStaysOnTopHint | Qt.FramelessWindowHint)
wd.setWindowTitle('GT_PAUSE')
wd.setGeometry(300, 200, 640, 360)


def wait(seconds):
    end = time.time() + seconds
    while time.time() < end:
        app.processEvents()
        time.sleep(0.01)


def colour(c):
    wd.setStyleSheet('background:%s' % c)
    wd.repaint()


def until(text, seconds):
    end = time.time() + seconds
    while time.time() < end:
        if os.path.exists(trace) and text in open(trace, encoding='utf-8', errors='replace').read():
            return True
        wait(0.1)
    return False


def window_of(pid):
    found = []

    def each(h, _):
        p = wintypes.DWORD()
        user.GetWindowThreadProcessId(h, ctypes.byref(p))
        name = ctypes.create_unicode_buffer(64)
        user.GetClassNameW(h, name, 64)
        if p.value == pid and name.value == 'GrabberForm':
            found.append(h)
        return True

    user.EnumWindows(ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)(each), 0)
    return found[0] if found else None


colour('#d01010')
wd.show()
wait(1.0)
# --- the program, with its own settings folder and the zone over the window
env = dict(os.environ, GRABBER_HOME=home, GRABBER_TRACE=trace, GRABBER_TEST_ZONE='300,200,640,360')
p = subprocess.Popen([exe], env=env)
code = 1
try:
    if not until('tray 0 1', 20):
        sys.exit('no icon, or the program did not open')
    hw = window_of(p.pid)
    key = lambda n: user.PostMessageW(hw, WM_HOTKEY, n, 0)
    key(1)
    if not until('started 1', 40):
        sys.exit('the recording did not start')
    wait(2.5)
    key(1)                                                     # pause
    wait(0.5)
    colour('#1030d0')
    winsound.PlaySound(os.path.join(work, 'tone.wav'), winsound.SND_FILENAME | winsound.SND_ASYNC)
    wait(3.0)
    colour('#10a010')
    wait(0.5)
    key(1)                                                     # resume
    wait(2.0)
    colour('#ffffff')
    winsound.PlaySound(os.path.join(work, 'tone.wav'), winsound.SND_FILENAME | winsound.SND_ASYNC)
    wait(2.5)
    key(2)                                                     # stop
    code = 0 if until('saved ', 90) else 1
    wait(0.5)
    user.PostMessageW(hw, WM_CLOSE, 0, 0)
    p.wait(20)
finally:
    if p.poll() is None:
        p.kill()
sys.exit(code)
