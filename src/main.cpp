// Grabber
// © Benoit Saint-Moulin - 2026
// Version du fichier : 1.5.0
// Fonction du fichier : Entry point of Grabber: handles the command line test modes, otherwise starts the main window.

// Command line, for tests (otherwise the program is a window):
// Grabber.exe --shot file.png                 draws the window into a PNG and quits
// Grabber.exe --check-update out.txt [x.y.z]  writes the latest release tag and whether it is newer, with no window
#include "grabber.h"
#include "ui.h"

#include <objbase.h>
#include <mmsystem.h>
#include <shellapi.h>

#include <algorithm>
#include <cstring>

static void progress(const fs::path& dir, const string& s) {
    FILE* f = _wfopen((dir / L"progress.txt").c_str(), L"ab");
    if (!f) return;
    string l = F("%.2f ", now()) + s + "\n";
    fwrite(l.data(), 1, l.size(), f);
    fclose(f);
}

// tests without a window: another picture takes the place of the one that stands for the screen
static void put_picture(const fs::path& from) {
    wstring to = test_source(), tmp = to + L".new";
    CopyFileW(from.c_str(), tmp.c_str(), FALSE);
    for (int i = 0; i < 200 && !MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING); ++i) Sleep(5);        // ffmpeg is reading it
}

static int rec_test(const vector<wstring>& a) {
    // a: outdir seconds x y w h [sound] [cam]
    fs::path out = a[0];
    std::error_code ec;
    fs::create_directories(out, ec);
    string log;
    wstring ff = find_ffmpeg();
    log += "ffmpeg: " + U(ff) + "\n";
    { string o, e; int rc = run_capture({ff, L"-hide_banner", L"-encoders"}, o, e, 15000); log += F("encoders rc %d out %d err %d has_mf %d\n", rc, (int)o.size(), (int)e.size(), (int)(o.find("h264_mf") != string::npos)); }
    if (!test_quiet()) { string o, e; int rc = run_capture({ff, L"-hide_banner", L"-loglevel", L"error", L"-f", L"lavfi", L"-i", L"testsrc=size=1280x720:rate=30", L"-frames:v", L"15", L"-pix_fmt", L"nv12", L"-c:v", L"h264_mf", L"-hw_encoding", L"1", L"-rate_control", L"quality", L"-quality", L"68", L"-f", L"null", L"-"}, o, e, 30000); log += F("mf rc %d err [%s]\n", rc, e.c_str()); }
    double t_hw = now();
    auto hw = hardware_encoders(ff);
    log += F("hw probe %.2f s, %d found\n", now() - t_hw, (int)hw.size());
    for (auto& h : hw) log += "hardware: " + h.key + "\n";
    Target t;
    t.kind = Target::REGION;
    t.r = {_wtoi(a[2].c_str()), _wtoi(a[3].c_str()), _wtoi(a[4].c_str()), _wtoi(a[5].c_str())};
    bool sound = false, use_mic = false;
    wstring cam;
    string format = "mp4";
    int fps = 30;
    Comp comp = profile("web").c;
    for (size_t i = 6; i < a.size(); ++i) {
        if (a[i] == L"sound") sound = true;
        else if (a[i] == L"mic") use_mic = true;
        else if (a[i] == L"avi" || a[i] == L"png") format = U(a[i]);
        else if (a[i].rfind(L"cam:", 0) == 0) cam = a[i].substr(4);
        else if (a[i].rfind(L"fps:", 0) == 0) fps = std::max(1, _wtoi(a[i].c_str() + 4));
        else if (a[i].rfind(L"crf:", 0) == 0) comp.crf = _wtoi(a[i].c_str() + 4);
        else if (a[i].rfind(L"abr:", 0) == 0) comp.abr = _wtoi(a[i].c_str() + 4);
    }
    Recording rec(ff, t, out, sound, true, comp, cam, "br", use_mic, L"");
    rec.format = format;
    rec.fps = fps;
    progress(out, "starting");
    bool ok = rec.start();
    progress(out, "started");
    log += F("start: %d  size %dx%d  out %dx%d  live encoder %s  source %s\n", ok, rec.w, rec.h, rec.out_w, rec.out_h, rec.live_encoder.c_str(),
             rec.live_source.c_str());
    if (!ok) {
        log += "error: " + U(rec.get_error()) + "\n";
    } else {
        Sleep((DWORD)(_wtof(a[1].c_str()) * 1000));
        progress(out, "stopping");
        wstring path = rec.stop_and_save();
        progress(out, "stopped");
        log += "saved: " + U(path) + "\nerror: " + U(rec.get_error()) + "\nfinal encoder " + rec.final_encoder + "\ndating: " + rec.dating + "\n";
        if (rec.audio) log += F("audio ok %d peak %d err %s\n", rec.audio->ok, rec.audio->peak.load(), U(rec.audio->error).c_str());
        if (rec.mic) log += F("mic ok %d err %s\n", rec.mic->ok, U(rec.mic->error).c_str());
    }
    write_text_file(out / L"result.txt", log);
    return ok ? 0 : 2;
}

// --apps-test outdir titleA titleB titleC : A and B are recorded, C is not; the front window goes A, C, B, A (2 s, 2 s, 2 s, 1 s), with the camera and an intro.
// Quiet: A and B are hidden windows of ours, the pictures front_a.bmp, front_b.bmp and front_c.bmp beside the source show each one in front
static int apps_test(const vector<wstring>& a) {
    fs::path out = a[0];
    std::error_code ec;
    fs::create_directories(out, ec);
    string log;
    wstring ff = find_ffmpeg();
    HWND ha = nullptr, hb = nullptr, hc = nullptr;
    bool quiet = test_quiet() && !test_source().empty();
    if (quiet) {
        auto hidden = [](const wstring& title, int x, int y, int w, int h) {
            return CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", title.c_str(), WS_POPUP, x, y, w, h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        };
        ha = hidden(a[1], 100, 100, 600, 400);
        hb = hidden(a[2], 300, 200, 640, 420);
        hc = GetDesktopWindow();                               // a window of another program
        g_test_front = ha;
    } else {
        for (auto& w : windows(nullptr)) {
            if (w.title == a[1]) ha = w.hwnd;
            if (w.title == a[2]) hb = w.hwnd;
            if (w.title == a[3]) hc = w.hwnd;
        }
    }
    if (!ha || !hb || !hc) {
        write_text_file(out / L"result.txt", "windows not found\n");
        return 3;
    }
    Target t;
    t.kind = Target::APPS;
    t.apps = {{ha, a[1]}, {hb, a[2]}};
    Recording rec(ff, t, out, false, false, profile("web").c, L"test:1", "tr", false, L"");
    if (a.size() > 4) rec.format = U(a[4]);
    bool ok = rec.start();
    log += F("start: %d  area %dx%d  out %dx%d\n", ok, rec.w, rec.h, rec.out_w, rec.out_h);
    if (ok) {
        Card c;
        c.text = "INTRO";
        fs::path ip = rec.dir / L"intro.png";
        save_card(ip, rec.out_w, rec.out_h, c);
        rec.intro = std::make_pair(ip.wstring(), 2.0);
        struct Step { HWND h; int ms; } steps[4] = {{ha, 2000}, {hc, 2000}, {hb, 2000}, {ha, 1000}};
        for (auto& s : steps) {
            if (quiet) {
                g_test_front = s.h;
                put_picture(fs::path(test_source()).parent_path() / (s.h == ha ? L"front_a.bmp" : s.h == hb ? L"front_b.bmp" : L"front_c.bmp"));
            }
            bring_to_front(s.h);
            Sleep(s.ms);
        }
        wstring path = rec.stop_and_save();
        log += "saved: " + U(path) + "\nerror: " + U(rec.get_error()) + "\n";
    } else {
        log += "error: " + U(rec.get_error()) + "\n";
    }
    write_text_file(out / L"result.txt", log);
    return ok ? 0 : 2;
}

// the tone is read and the sound output opened before the recording: PlaySound did both at the moment of playing,
// which put 0.1 to 0.35 s between the picture and the sound
struct Tone {
    HWAVEOUT dev = nullptr;
    WAVEHDR hdr{};
    WAVEFORMATEX pcm{};
    string wav;
    bool open(const fs::path& p) {
        if (!read_text_file(p, wav) || wav.size() < 12 || wav.compare(0, 4, "RIFF") || wav.compare(8, 4, "WAVE")) return false;
        const WAVEFORMATEX* fmt = nullptr;
        for (size_t i = 12; i + 8 <= wav.size();) {
            DWORD n = 0;
            std::memcpy(&n, &wav[i + 4], 4);
            if (!wav.compare(i, 4, "fmt ") && n >= 16 && i + 8 + n <= wav.size()) {
                fmt = (const WAVEFORMATEX*)&wav[i + 8];
                if (n < 18) {                                  // a bare PCM header has no cbSize
                    std::memcpy(&pcm, fmt, 16);
                    fmt = &pcm;
                }
            } else if (!wav.compare(i, 4, "data") && fmt) {
                hdr.lpData = &wav[i + 8];
                hdr.dwBufferLength = (DWORD)std::min<size_t>(n, wav.size() - i - 8);
                break;
            }
            i += 8 + (size_t)n + (n & 1);
        }
        if (!hdr.lpData || waveOutOpen(&dev, WAVE_MAPPER, fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) return false;
        if (waveOutPrepareHeader(dev, &hdr, sizeof hdr) == MMSYSERR_NOERROR) return true;
        waveOutClose(dev);
        dev = nullptr;
        return false;
    }
    bool play() { return dev && waveOutWrite(dev, &hdr, sizeof hdr) == MMSYSERR_NOERROR; }
    ~Tone() {
        if (!dev) return;
        waveOutReset(dev);
        waveOutUnprepareHeader(dev, &hdr, sizeof hdr);
        waveOutClose(dev);
    }
};

// --sync-test outdir tone.wav [white.bmp] : a window of ours turns white and a tone starts in the same moment, both are recorded (zone and sound
// of the PC). Quiet: no window, the picture that stands for the screen is replaced by white.bmp
static int sync_test(const vector<wstring>& a) {
    fs::path out = a[0];
    std::error_code ec;
    fs::create_directories(out, ec);
    bool quiet = test_quiet() && !test_source().empty() && a.size() > 2;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = inst;
    wc.lpszClassName = L"GrabberSyncTest";
    wc.hbrBackground = CreateSolidBrush(RGB(0, 0, 0));
    RegisterClassW(&wc);
    HWND h = quiet ? nullptr
                   : CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP, 300, 200, 640, 360, nullptr, nullptr,
                                     inst, nullptr);
    if (h) ShowWindow(h, SW_SHOWNOACTIVATE);                   // shown, but the keyboard stays where it was
    auto pump = [&](double sec) {
        double end = now() + sec;
        while (now() < end) {
            MSG m;
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
            Sleep(2);
        }
    };
    pump(0.6);
    Target t;
    t.kind = Target::REGION;
    t.r = {300, 200, 640, 360};
    Tone tone;
    tone.open(a[1]);
    Recording rec(find_ffmpeg(), t, out, true, false, profile("web").c, L"", "br", false, L"");
    string log;
    bool ok = rec.start();
    if (ok) {
        pump(2.0);
        if (quiet) {
            put_picture(a[2]);
        } else {
            SetClassLongPtrW(h, GCLP_HBRBACKGROUND, (LONG_PTR)CreateSolidBrush(RGB(255, 255, 255)));
            InvalidateRect(h, nullptr, TRUE);
            UpdateWindow(h);
        }
        if (!tone.play()) PlaySoundW(a[1].c_str(), nullptr, SND_FILENAME | SND_ASYNC);
        pump(3.0);
        wstring path = rec.stop_and_save();
        log += "saved: " + U(path) + "\nerror: " + U(rec.get_error()) + "\n";
    } else {
        log += "error: " + U(rec.get_error()) + "\n";
    }
    if (h) DestroyWindow(h);
    write_text_file(out / L"result.txt", log);
    return ok ? 0 : 2;
}
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    vector<wstring> args;
    for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
    LocalFree(argv);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    gdip_start();
    int code = 0;
    if (args.size() >= 7 && args[0] == L"--rec-test") {
        code = rec_test(vector<wstring>(args.begin() + 1, args.end()));
    } else if (args.size() >= 2 && args[0] == L"--picker-test") {
        code = picker_test(args[1]);
    } else if (args.size() >= 3 && args[0] == L"--sync-test") {
        code = sync_test(vector<wstring>(args.begin() + 1, args.end()));
    } else if (args.size() >= 2 && args[0] == L"--check-update") {        // out.txt [version]: what the About box would say, with no window
        string tag = latest_release_tag();
        wstring mine = args.size() >= 3 ? args[2] : APP_VERSION;
        write_text_file(args[1], "tag=" + tag + "\nnewer=" + (newer_version(W(tag), mine) ? "yes" : "no") + "\n");
        code = tag.empty() ? 1 : 0;
    } else if (args.size() >= 5 && args[0] == L"--apps-test") {
        code = apps_test(vector<wstring>(args.begin() + 1, args.end()));
    } else {
        code = run_app(inst, show, args.size() >= 2 && args[0] == L"--shot" ? args[1] : L"");
    }
    gdip_stop();
    CoUninitialize();
    return code;
}
