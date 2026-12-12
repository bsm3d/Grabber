# Grabber
# © Benoit Saint-Moulin - 2026
# Version du fichier : 1.6.0
# Fonction du fichier : Shared helpers of the quiet tests: picture files that stand for the screen, hidden windows and the program under test.

# Nothing here shows a window, takes the focus or moves the mouse.
#   testkit.py pictures <folder>     writes the pictures that e2e.ps1 hands to --rec-test, --apps-test and --sync-test
import ctypes, os, struct, subprocess, sys, time
from ctypes import wintypes

user = ctypes.WinDLL('user32', use_last_error=True)
ctypes.windll.shcore.SetProcessDpiAwareness(2)                 # sizes and positions in real pixels, as Grabber sees them
user.CreateWindowExW.restype = wintypes.HWND
user.CreateWindowExW.argtypes = [wintypes.DWORD, wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.DWORD] + [ctypes.c_int] * 4 + [ctypes.c_void_p] * 4
WM_HOTKEY, WM_CLOSE, WS_POPUP, WS_EX_TOOLWINDOW = 0x0312, 0x0010, 0x80000000, 0x80
RED, GREEN, BLUE, WHITE, BLACK, GREY = (208, 16, 16), (16, 160, 16), (16, 48, 208), (255, 255, 255), (0, 0, 0), (90, 90, 90)


# a 24 bit BMP of one colour with rectangles on it, put in place in one go (ffmpeg reads it again and again)
def picture(path, width, height, colour, rects=()):
    def line(y):
        row = bytearray(bytes(colour[::-1]) * width)
        for x, ry, w, h, c in rects:
            if ry <= y < ry + h:
                a, b = max(0, x), min(width, x + w)
                row[a * 3:b * 3] = bytes(c[::-1]) * (b - a)
        return bytes(row) + b'\0' * (-width * 3 % 4)

    edges = sorted({0, height} | {max(0, min(height, v)) for r in rects for v in (r[1], r[1] + r[3])})
    data = b''.join(line(a) * (b - a) for a, b in reversed(list(zip(edges, edges[1:]))))        # a BMP goes from the bottom up
    head = struct.pack('<2sIHHI', b'BM', 54 + len(data), 0, 0, 54) + struct.pack('<IiiHHIIiiII', 40, width, height, 1, 24, 0, len(data), 0, 0, 0, 0)
    with open(path + '.tmp', 'wb') as f:
        f.write(head + data)
    for _ in range(400):
        try:
            os.replace(path + '.tmp', path)
            return
        except PermissionError:
            time.sleep(0.005)
    raise RuntimeError('the picture is held: ' + path)


# the size of the main screen, and the rectangle of all the screens
def main_screen():
    return user.GetSystemMetrics(0), user.GetSystemMetrics(1)


def all_screens():
    return tuple(user.GetSystemMetrics(i) for i in (76, 77, 78, 79))


def pump(seconds):
    msg = wintypes.MSG()
    end = time.time() + seconds
    while True:
        while user.PeekMessageW(ctypes.byref(msg), None, 0, 0, 1):
            user.DispatchMessageW(ctypes.byref(msg))
        if time.time() >= end:
            return
        time.sleep(0.01)


# a window that is never shown: in quiet mode Grabber lists the ones titled GT_...
def hidden_window(title, x, y, w, h):
    hw = user.CreateWindowExW(WS_EX_TOOLWINDOW, 'STATIC', title, WS_POPUP, x, y, w, h, None, None, None, None)
    if not hw:
        raise ctypes.WinError(ctypes.get_last_error())
    return hw


# Grabber with its own settings folder, hidden, filming and photographing picture files
class Grabber:
    def __init__(self, exe, work, settings, source=None, screen=None):
        self.home, self.out = os.path.join(work, 'home'), os.path.join(work, 'out')
        self.trace, self.clip = os.path.join(work, 'trace.txt'), os.path.join(work, 'clipboard.dib')
        os.makedirs(self.home, exist_ok=True)
        base = dict(mode='zone', sound='false', cursor='false', clicks='false', global_keys='false', dir=self.out.replace('\\', '/'))
        base.update(settings)
        with open(os.path.join(self.home, 'settings.ini'), 'w', encoding='utf-8') as f:
            f.write('[General]\n' + ''.join('%s=%s\n' % kv for kv in base.items()))
        env = dict(os.environ, GRABBER_HOME=self.home, GRABBER_TRACE=self.trace, GRABBER_TEST_QUIET='1', GRABBER_TEST_ZONE='300,200,640,360',
                   GRABBER_CLIPBOARD_FILE=self.clip)
        if source:
            env['GRABBER_TEST_SOURCE'] = source
        if screen:
            env['GRABBER_TEST_SCREEN'] = screen
        self.process = subprocess.Popen([exe], env=env)
        self.window = None

    def count(self, text):
        if not os.path.exists(self.trace):
            return 0
        with open(self.trace, encoding='utf-8', errors='replace') as f:
            return f.read().count(text)

    def until(self, text, seconds, count=1):
        end = time.time() + seconds
        while time.time() < end:
            if self.count(text) >= count:
                return True
            pump(0.05)
        return False

    def open(self):
        if not self.until('tray 0 1', 20):
            sys.exit('the program did not open')
        found = []

        def each(h, _):
            pid = wintypes.DWORD()
            user.GetWindowThreadProcessId(h, ctypes.byref(pid))
            name = ctypes.create_unicode_buffer(64)
            user.GetClassNameW(h, name, 64)
            if pid.value == self.process.pid and name.value == 'GrabberForm':
                found.append(h)
            return True

        user.EnumWindows(ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)(each), 0)
        self.window = found[0]
        if user.IsWindowVisible(wintypes.HWND(self.window)):
            sys.exit('the window of the program is shown')
        return self

    # F5 is 1, F6 is 2, F7 is 4, F8 (cancel) is 5: the message the key would send
    def key(self, number):
        user.PostMessageW(wintypes.HWND(self.window), WM_HOTKEY, number, 0)

    def close(self):
        if self.process.poll() is None and self.window:
            user.PostMessageW(wintypes.HWND(self.window), WM_CLOSE, 0, 0)
            try:
                self.process.wait(20)
            except subprocess.TimeoutExpired:
                pass
        if self.process.poll() is None:
            self.process.kill()


def pictures(folder):
    os.makedirs(os.path.join(folder, 'apps'), exist_ok=True)
    picture(os.path.join(folder, 'red.bmp'), 640, 360, RED)
    picture(os.path.join(folder, 'black.bmp'), 640, 360, BLACK)
    picture(os.path.join(folder, 'white.bmp'), 640, 360, WHITE)
    # the three states of the applications test: the window in front is drawn over the others, where --apps-test puts them
    w, h = main_screen()
    a, b, c = (100, 100, 600, 400, RED), (300, 200, 640, 420, BLUE), (1000, 300, 500, 300, GREEN)
    for name, rects in (('source', (c, b, a)), ('front_a', (c, b, a)), ('front_b', (c, a, b)), ('front_c', (a, b, c))):
        picture(os.path.join(folder, 'apps', name + '.bmp'), w // 2 * 2, h // 2 * 2, BLACK, rects)


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[1] != 'pictures':
        sys.exit('testkit.py pictures <folder>')
    pictures(sys.argv[2])
