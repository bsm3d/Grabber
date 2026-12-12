<p align="center"><img src="docs/robot.png" alt="The Grabber robot holding a camera" width="100%"></p>

<p align="center">Grabber is cool :)</p>

# Grabber

A small screen video capture tool for Windows. It records a zone, a whole screen, a window or a set of applications into an MP4 (H.264), an uncompressed AVI or a sequence of PNG pictures, with the sound of the PC and, if you want, your microphone. It also takes screenshots.

Written in C++, it is small and light on the computer, with nothing else to install. It has no telemetry and your recordings stay on your PC: it goes online only when you press "Check for updates" in the About box, to ask GitHub for the latest version. It goes straight to the point, with no complicated setup: four keys, and the compression is chosen for you (Advanced... is there if you want to set it yourself).

Part of the tools of [bsm3d.com](https://www.bsm3d.com).

![Grabber](docs/screenshot.png)

## Download

Get the latest version on the [Releases page](https://github.com/bsm3d/Grabber/releases/latest):

- `Grabber-x.y.z-Setup.exe`: the installer (into Program Files by default).
- `Grabber-x.y.z-portable.zip`: unzip and run `Grabber.exe`, nothing to install.

ffmpeg is included in both. Windows 10 or later, 64 bit.

## Use

| Key | Action |
| --- | --- |
| F5 | Start the recording, then pause and resume it |
| F6 | Stop and save (to the folder shown in the window: `Videos\Grabber` by default, "Folder..." picks another one, "Default" goes back) |
| F7 | Take a screenshot: saved as a PNG in the same folder, and put in the clipboard |
| F8 | Cancel the recording: it is thrown away, nothing is saved, and F5 starts a new one at once (a question is asked when it already lasts more than 5 seconds) |
| F11 | Hide or show the tool (it is never in the recording) |

The five keys work from any program, so the tool can be hidden while you record. If another program already uses one of them, untick "F5, F6, F7, F8 and F11 work from any program": the keys then work only when the window is in front.

## Features

- **What to record**: a zone you drag on the screen, a whole screen, a window, or several applications at once without showing the desktop (the video shows the program in front and black while another program or the desktop is in front; it is cut from the screen, so a notification or an always-on-top window over it is recorded too).
- **Format**: MP4 video; AVI, uncompressed; or a PNG sequence (a folder of `frame_000001.png`... with `sound.wav` beside them). AVI and PNG keep the full size of what is recorded and every pixel as it was on the screen, at the frame rate chosen, for video editing. An uncompressed AVI is huge, about 11 GB a minute in 1920 x 1080: Grabber does not write it when the disk has no room, and keeps the recording.
- **Screenshot**: F7, or its button. It takes what "What to record" says: the zone, the screen, the window, or one picture of each ticked application. Each picture is a `Screenshot-date-time.png` file, and the last one is in the clipboard. It also works during a recording (no window is moved then, and the applications give one picture, of the one in front).
- **Frame rate**: 30 images per second by default; 24, 25, 50 or 60, or "As the screen" to take the refresh rate of the screen recorded (144 Hz gives 144 images per second, up to 240).
- **Compression** (MP4): Streaming (light file), Web (balanced) or Full HD (best quality), at 1920 x 1080 at most (a bigger picture is shrunk to fit, never enlarged). "Advanced..." sets it by hand: graphics card or processor, quality (the crf, 1 to 51), speed, largest size (720p, Full HD, 1440p, 4K or the size of the capture), a cap of the bitrate and the bitrate of the sound. These settings become the fourth choice of the list, "Custom".
- **Sound**: the sound of the PC, and optionally your microphone, mixed together. With speakers the microphone can pick up the PC sound: use headphones.
- **Pause**: F5 again, or the same button. What happens during a pause is not in the video.
- **Icon beside the clock**: a dot shows the state, green when ready, red while recording, orange when paused (grey while starting or saving). A click on it brings the window back. Windows may first put it among the hidden icons: drag it next to the clock to keep it in sight.
- **Webcam**: shown small in the corner of your choice, 10 pixels from the edges.
- **Show the clicks**: a circle opens where the mouse is clicked (yellow for the main button, blue for the other one, also with a left-handed mouse).
- **Intro and outro**: a text or an image, 1 to 15 seconds, before and after the recording.
- **Encoding**: automatic, with nothing to know about compression or settings (unless you open Advanced...). The graphics card is used when it can (NVIDIA, Intel, AMD or the Windows encoder), the processor otherwise, and it takes over by itself if the graphics card fails. With an NVIDIA card, the picture of a screen goes straight from the card to the encoder, so recording barely uses the processor, webcam included. When nothing is added to the picture (no pause, card or webcam), the video is encoded at its final size and quality while recording, and saving only copies it: even a long recording is saved in a moment. A picture bigger than Full HD is then shrunk by the processor as it is recorded (about a quarter of a core for 1920 x 1200).

If the saving fails, or Grabber or Windows stops during a recording, the pieces are kept in a `grabber_kept_*` folder of the Windows temporary folder.
The capture goes on during a pause and the paused parts are cut out when the video is saved: those kept pieces still contain them.

A window is recorded as its rectangle on the screen, brought to the front when the recording starts: it must stay where it is, and nothing should be put in front of it.

## Settings

Settings are kept in `%APPDATA%\BSM\Grabber\settings.ini`. The saved intro and outro cards are in `presets.json` beside it. Your videos are never touched by the uninstaller.

## Build

Needs MinGW-w64 (MSYS2 ucrt64) and `ffmpeg.exe`. Inno Setup 6 is needed only for the installer.

```powershell
powershell -File build.ps1            # Grabber.exe, then dist\Grabber
powershell -File build.ps1 -Package   # the same, then the portable zip and the installer
powershell -File build.ps1 -Syntax    # only checks that the sources compile
```

Environment variables: `GRABBER_MINGW` (MinGW folder, default `C:\msys64\ucrt64\bin`), `GRABBER_FFMPEG` (path of `ffmpeg.exe`), `BSM_DISTRIBUTIONS` (output folder of the installer and the zip).

End to end checks: `powershell -File tests\e2e.ps1`. They are quiet: no window is shown, the focus and the mouse are left alone, picture files stand for the screen (three short tones are played). What needs the real screen is in `tests\e2e_screen.ps1 -TakeTheScreen`, which shows windows and moves the mouse. Both need Python with PySide6 (`GRABBER_TEST_PYTHON` or `python` on the PATH).

## Licence

Grabber, © Benoit Saint-Moulin. Free to use, all rights reserved on the source code, no warranty. See [LICENSE.txt](LICENSE.txt). ffmpeg keeps its own licence, see [FFMPEG-LICENSE.txt](FFMPEG-LICENSE.txt).
