# Grabber
# © Benoit Saint-Moulin - 2026
# Version du fichier : 1.5.0
# Fonction du fichier : Quiet test driver that records through the hidden program, pauses and resumes it with the keys' messages.

# pause_win.py Grabber.exe workdir : red is recorded, then a pause during which the picture is blue and a tone plays, then green,
# then white with a second tone. Neither the blue nor the first tone may be in the video. GRABBER_TRACE gets what the program did.
import os, sys, winsound
import testkit as kit

exe, work = sys.argv[1], sys.argv[2]
source, tone = os.path.join(work, 'source.bmp'), os.path.join(work, 'tone.wav')


def colour(c):
    kit.picture(source, 640, 360, c)


colour(kit.RED)
app = kit.Grabber(exe, work, dict(sound='true'), source=source)
code = 1
try:
    app.open()
    app.key(1)
    if not app.until('started 1', 40):
        sys.exit('the recording did not start')
    kit.pump(2.5)
    app.key(1)                                                 # pause
    kit.pump(0.5)
    colour(kit.BLUE)
    winsound.PlaySound(tone, winsound.SND_FILENAME | winsound.SND_ASYNC)
    kit.pump(3.0)
    colour(kit.GREEN)
    kit.pump(0.5)
    app.key(1)                                                 # resume
    kit.pump(2.0)
    colour(kit.WHITE)
    winsound.PlaySound(tone, winsound.SND_FILENAME | winsound.SND_ASYNC)
    kit.pump(2.5)
    app.key(2)                                                 # stop
    code = 0 if app.until('saved ', 90) else 1
    kit.pump(0.5)
finally:
    app.close()
sys.exit(code)
