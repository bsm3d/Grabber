Grabber: a small video capture tool for Windows (www.bsm3d.com, github.com/bsm3d/Grabber).

Records a ZONE you drag on the screen, a whole SCREEN, a WINDOW or several APPLICATIONS, into an MP4 (H.264), an uncompressed AVI or a PNG sequence,
with the sound of the PC when it plays something and, if you tick it, your microphone (no sound when nothing is heard).

  F5   start the recording, then pause and resume it
  F6   stop and save (to the folder shown in the window, Videos\Grabber by default: "Folder..." picks another one,
       "Default" goes back to it)
  F7   take a screenshot: saved as a PNG in the same folder, and put in the clipboard
  F8   cancel the recording: it is thrown away, nothing is saved, and F5 starts a new one at once
  F11  hide or show the tool (it is never in the recording)

The five keys work from any program, so the tool can be hidden while you record. If another program already uses one of them,
untick "F5, F6, F7, F8 and F11 work from any program": the keys then work only when the window is in front.

Options
- Format: MP4 video; AVI, uncompressed; or a PNG sequence (a folder of frame_000001.png... with sound.wav beside them).
  AVI and PNG keep the full size and every pixel, at the frame rate chosen. An uncompressed AVI is huge (about 11 GB a minute in
  1920 x 1080): Grabber does not write it when the disk has no room, and keeps the recording.
- Screenshot: F7 or its button. It takes what "What to record" says: the zone, the screen, the window, or one picture
  of each ticked application. Each picture is a Screenshot-date-time.png file, and the last one is in the clipboard.
  It also works during a recording (no window is moved then, and the applications give one picture, of the one in
  front).
- Frame rate: 30 images/s by default; 24, 25, 50 or 60, or "As the screen" to take the refresh rate of the screen
  recorded (144 Hz gives 144 images/s, up to 240).
- Compression (MP4, H.264 + AAC): Streaming (light file), Web (balanced), Full HD (best quality). The three have the
  same size, Full HD (1920 x 1080 at most: a bigger picture is shrunk to fit, never enlarged); only the compression changes.
  "Advanced..." sets it by hand: graphics card or processor, quality (crf 1 to 51), speed, largest size (720p to 4K, or
  the size of the capture), a cap of the bitrate and the bitrate of the sound. They become the fourth choice, "Custom".
- Applications: tick several programs (Unity, Houdini...) to record them in one video. The video shows the program that is in front
  and black while something else is in front (the desktop, another tool). The picture is cut from the screen: a
  notification or an always-on-top window over it is recorded too.
- Pause: F5 again, or the same button. What happens during a pause is not in the video.
- Icon beside the clock: a dot, green when ready, red while recording, orange when paused (grey while starting or
  saving). A click on it brings the window back. Windows may first put it among the hidden icons: drag it next to the clock.
- Webcam: the camera is shown small in the corner you choose (any of the four), 10 pixels from the edges.
- Microphone: your voice is recorded and mixed with the sound of the PC. With speakers the microphone can pick up the PC sound:
  use headphones.
- Encoding: automatic, nothing to choose (unless you open Advanced...). Grabber uses the graphics card when it can (NVIDIA, Intel, AMD or the Windows
  encoder) and the processor otherwise. If the graphics card fails, the processor takes over by itself.
- Show the clicks: a circle opens where the mouse is clicked (yellow for the main button, blue for the other one, also
  with a left-handed mouse).
- Intro and outro: a text or an image, 1 to 15 seconds, before and after the recording. The text is drawn over the image.

Notes
- A WINDOW is recorded as its rectangle on the screen, brought to the front when the recording starts: it must stay where it is,
  and nothing should be put in front of it.
- If the saving fails, or Grabber or Windows stops during a recording, the pieces are kept in a grabber_kept_* folder
  of the Windows temporary folder. The capture goes on during a pause and the paused parts are cut out when
  the video is saved: those kept pieces still contain them.
- The sound of the PC is what goes to the default speakers or headphones. The microphone is the default one, or the one you pick.
- Settings: %APPDATA%\BSM\Grabber\settings.ini (the saved intro and outro cards are in presets.json beside it).
- No telemetry, and your recordings stay on your PC. Grabber goes online only when you press "Check for updates" in the
  About box: it asks GitHub for the latest version, and offers to open its download page when there is a newer one.
