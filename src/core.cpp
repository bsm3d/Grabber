// Grabber
// © Benoit Saint-Moulin - 2026
// Version du fichier : 1.6.0
// Fonction du fichier : Recording engine: captures a screen, zone, window or several applications with ffmpeg and WASAPI sound, then encodes the final MP4.

// The video goes to temporary files, the sound to a WAV on the same clock. On stop both go into one last encode, then the temporaries are deleted.
// If the PC played nothing at all, the MP4 has no sound track.
#include <initguid.h>

#include "grabber.h"

#include <audioclient.h>
#include <avrt.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <propsys.h>
#include <propkey.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmdeviceapi.h>
#include <propidl.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <ctime>

// ------------------------------------------------------------------------------------------------ compression
// the three ways to write the final MP4 (H.264 + AAC), all in Full HD (the size is the same, the compression changes)
const Profile PROFILES[3] = {
    {"streaming", L"Streaming  (Full HD, light file)", {1920, 1080, 26, "veryfast", "p5", 96, 4000, false}},
    {"web", L"Web  (Full HD, balanced)", {1920, 1080, 23, "fast", "p5", 128, 8000, false}},
    {"full", L"Full HD  (best quality)", {1920, 1080, 18, "medium", "p5", 192, 0, false}},
};

const Profile& profile(const string& key) {
    for (auto& p : PROFILES)
        if (key == p.key) return p;
    return PROFILES[1];
}

// ------------------------------------------------------------------------------------------------ the encoder
// the graphics-card encoders, best first. Each one is only offered when a real test encode works on this PC
struct HwDef {
    const char* key;
    const char* name;
    const wchar_t* label;
};
static const HwDef HW_ENCODERS[] = {{"nvenc", "h264_nvenc", L"NVIDIA NVENC"},
                                    {"qsv", "h264_qsv", L"Intel Quick Sync"},
                                    {"amf", "h264_amf", L"AMD AMF"},
                                    {"mf", "h264_mf", L"Windows hardware encoder"}};

static vector<wstring> args_of(std::initializer_list<string> l) {
    vector<wstring> v;
    for (auto& s : l) v.push_back(W(s));
    return v;
}

static void add(vector<wstring>& v, const vector<wstring>& more) { v.insert(v.end(), more.begin(), more.end()); }
static void add(vector<wstring>& v, std::initializer_list<string> l) { add(v, args_of(l)); }

// the cap of the bitrate, -maxrate and -bufsize: the cap of the compression is given for 30 pictures a second, more pictures get more room
static vector<wstring> cap_args(const Comp& c, int fps) {
    if (c.maxrate <= 0) return {};
    int k = c.maxrate * std::max(30, fps) / 30;
    return args_of({"-maxrate", std::to_string(k) + "k", "-bufsize", std::to_string(k * 2) + "k"});
}

// the ffmpeg arguments of one graphics-card encoder at about the quality of x264 at this crf.
// hevc: NVENC refuses H.264 wider or taller than 4096 pixels (5120 x 1440 fails), HEVC goes to 8192
static vector<wstring> hw_args(const string& key, const Comp& cp, int fps, bool hevc = false) {
    int crf = cp.crf;
    string c = std::to_string(crf);
    vector<wstring> a;
    if (key == "nvenc" && hevc) add(a, {"-c:v", "hevc_nvenc", "-preset", cp.nv, "-rc", "vbr", "-cq", c, "-b:v", "0", "-profile:v", "main"});
    else if (key == "nvenc") add(a, {"-c:v", "h264_nvenc", "-preset", cp.nv, "-rc", "vbr", "-cq", c, "-b:v", "0", "-profile:v", "high"});
    else if (key == "qsv") add(a, {"-c:v", "h264_qsv", "-preset", "faster", "-global_quality", c, "-profile:v", "high"});
    else if (key == "amf") add(a, {"-c:v", "h264_amf", "-quality", "quality", "-rc", "cqp", "-qp_i", c, "-qp_p", c, "-qp_b", c});
    else {                                                     // Media Foundation: the quality scale is 0 to 100
        int q = std::max(30, std::min(95, (int)std::lround(100 - (crf - 14) * 4)));
        add(a, {"-c:v", "h264_mf", "-hw_encoding", "1", "-rate_control", "quality", "-quality", std::to_string(q)});
    }
    if (key != "mf") add(a, cap_args(cp, fps));
    return a;
}

static string pix_fmt(const string& key) { return key == "mf" ? "nv12" : key == "lossless" ? "bgr0" : "yuv420p"; }

static vector<HwEnc> hw_probe(const wstring& ffmpeg) {
    vector<HwEnc> found;
    string out, err;
    run_capture({ffmpeg, L"-hide_banner", L"-encoders"}, out, err, 15000);
    for (auto& d : HW_ENCODERS) {
        if (out.find(d.name) == string::npos) continue;
        vector<wstring> cmd = {ffmpeg};
        add(cmd, {"-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc=size=1280x720:rate=30", "-frames:v", "15", "-pix_fmt", pix_fmt(d.key)});
        Comp probe;
        probe.crf = 22;
        add(cmd, hw_args(d.key, probe, 30));
        add(cmd, {"-f", "null", "-"});
        string o2, e2;                                         // not out: it holds the list of the encoders, still being read
        if (run_capture(cmd, o2, e2, 30000) == 0) found.push_back({d.key, d.label});
    }
    return found;
}

// [(key, label)] of the graphics-card encoders that really work here (a one second test encode each), best first. Takes a few seconds the first time
vector<HwEnc> hardware_encoders(const wstring& ffmpeg) {
    if (test_quiet()) return {};                               // tests: the processor encodes, no graphics card is loaded
    static std::mutex mu;
    static std::map<wstring, vector<HwEnc>> cache;
    std::lock_guard<std::mutex> lk(mu);
    auto it = cache.find(ffmpeg);
    if (it != cache.end()) return it->second;
    return cache[ffmpeg] = hw_probe(ffmpeg);
}

// the encoder key to use: "cpu" (x264), or the best graphics-card one that works here
static string pick_encoder(const wstring& ffmpeg) {
    auto k = hardware_encoders(ffmpeg);
    return k.empty() ? "cpu" : k[0].key;
}

static vector<wstring> video_args(const string& key, const Comp& c, int fps, bool live, bool wide = false) {
    if (key == "lossless") return args_of({"-c:v", "libx264rgb", "-preset", "ultrafast", "-qp", "0"});        // the capture of AVI and PNG
    if (key == "cpu") {
        vector<wstring> a;
        add(a, {"-c:v", "libx264", "-preset", c.preset, "-crf", std::to_string(c.crf)});
        if (!live) add(a, {"-profile:v", "high"});
        add(a, cap_args(c, fps));
        return a;
    }
    return hw_args(key, c, fps, live && wide);
}

// the refresh rate of the screen that holds most of the rectangle: 60 when Windows does not say it
int screen_rate(const R4& r) {
    RECT rc = {r.x, r.y, r.x + std::max(1, r.w), r.y + std::max(1, r.h)};
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof mi;
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    if (!GetMonitorInfoW(MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST), &mi) || !EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm)) return 60;
    int hz = (int)dm.dmDisplayFrequency;
    if (hz <= 1) return 60;                                    // 0 and 1: the default rate of the hardware
    if (hz % 10 == 9 || hz % 12 == 11) ++hz;                   // 59.94 Hz is said 59: the video takes 60 (and 119, 143, 239 the same)
    return std::max(10, std::min(240, hz));
}

// ddagrab (DXGI desktop duplication) only sees the outputs of the first graphics adapter, the one D3D11 opens by default:
// the index of the output there that holds the whole rectangle, its rectangle in out; -1 when none does (gdigrab is used)
static int dxgi_output(const R4& r, R4& out) {
    IDXGIFactory1* fac = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&fac))) return -1;
    int found = -1;
    IDXGIAdapter1* ad = nullptr;
    if (SUCCEEDED(fac->EnumAdapters1(0, &ad))) {
        IDXGIOutput* o = nullptr;
        for (UINT i = 0; found < 0 && ad->EnumOutputs(i, &o) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_OUTPUT_DESC d;
            // a turned screen is left to gdigrab: its picture would come out turned
            if (SUCCEEDED(o->GetDesc(&d)) && d.AttachedToDesktop && (d.Rotation == DXGI_MODE_ROTATION_IDENTITY || d.Rotation == DXGI_MODE_ROTATION_UNSPECIFIED)) {
                RECT c = d.DesktopCoordinates;
                if (r.x >= c.left && r.y >= c.top && r.x + r.w <= c.right && r.y + r.h <= c.bottom) {
                    found = (int)i;
                    out = {c.left, c.top, c.right - c.left, c.bottom - c.top};
                }
            }
            o->Release();
        }
        ad->Release();
    }
    fac->Release();
    return found;
}

// the ffmpeg overlay position of the camera: 10 pixels from the two edges of its corner
static string corner_position(const string& corner) {
    string x = (corner == "bl" || corner == "tl") ? "10" : "main_w-overlay_w-10";
    string y = (corner == "tl" || corner == "tr") ? "10" : "main_h-overlay_h-10";
    return x + ":" + y;
}

// the size of a w x h picture shrunk to fit in mw x mh (never enlarged), both sides even
static void fit_size(int w, int h, int mw, int mh, int& ow, int& oh) {
    double k = std::min({1.0, mw / (double)w, mh / (double)h});
    ow = std::max(2, (int)(w * k) / 2 * 2);
    oh = std::max(2, (int)(h * k) / 2 * 2);
}

wstring find_ffmpeg() {
    wchar_t buf[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, buf, (DWORD)std::size(buf));
    fs::path base = fs::path(buf).parent_path();
    for (fs::path c : {base / L"ffmpeg.exe", base / L"ffmpeg" / L"ffmpeg.exe"}) {
        std::error_code ec;
        if (fs::is_regular_file(c, ec)) return c.wstring();
    }
    wchar_t found[MAX_PATH * 2];
    if (SearchPathW(nullptr, L"ffmpeg.exe", nullptr, (DWORD)std::size(found), found, nullptr)) return found;
    return L"";
}

// the names of the cameras DirectShow knows
vector<wstring> webcams(const wstring& ffmpeg) {
    string out, err;
    run_capture({ffmpeg, L"-hide_banner", L"-list_devices", L"true", L"-f", L"dshow", L"-i", L"dummy"}, out, err, 15000);
    vector<wstring> names;
    string section;
    size_t i = 0;
    while (i < err.size()) {
        size_t j = err.find('\n', i);
        if (j == string::npos) j = err.size();
        string line = err.substr(i, j - i);
        i = j + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.find("Alternative name") != string::npos) continue;
        if (line.find("DirectShow video devices") != string::npos) section = "video";
        else if (line.find("DirectShow audio devices") != string::npos) section = "audio";
        size_t q1 = line.find('"');
        if (q1 == string::npos) continue;
        size_t q2 = line.find('"', q1 + 1);
        if (q2 == string::npos) continue;
        wstring name = W(line.substr(q1 + 1, q2 - q1 - 1));
        string kind;
        bool has_kind = false;
        size_t par = line.rfind('(');
        if (!line.empty() && line.back() == ')' && par != string::npos) {
            kind = line.substr(par + 1, line.size() - par - 2);
            has_kind = true;
        }
        if (((has_kind && kind.find("video") != string::npos) || (!has_kind && section == "video")) && std::find(names.begin(), names.end(), name) == names.end())
            names.push_back(name);
    }
    return names;
}

std::atomic<HWND> g_test_front{nullptr};
const POINT* g_test_cursor = nullptr;

bool test_quiet() {
    wchar_t v[8];
    return GetEnvironmentVariableW(L"GRABBER_TEST_QUIET", v, 8) > 0;
}

static wstring env_path(const wchar_t* name) {
    wchar_t v[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(name, v, MAX_PATH);
    return n > 0 && n < MAX_PATH ? wstring(v, n) : wstring();
}

wstring test_source() { return env_path(L"GRABBER_TEST_SOURCE"); }

wstring test_screen() { return env_path(L"GRABBER_TEST_SCREEN"); }

// ------------------------------------------------------------------------------------------------ what to capture
// the monitors, in physical pixels (the program is DPI aware), the primary one first
vector<ScreenInfo> screens() {
    struct M {
        bool primary;
        RECT r;
    };
    vector<M> mons;
    EnumDisplayMonitors(nullptr, nullptr,
        [](HMONITOR hm, HDC, LPRECT, LPARAM lp) -> BOOL {
            MONITORINFO mi{sizeof mi};
            GetMonitorInfoW(hm, &mi);
            ((vector<M>*)lp)->push_back({(mi.dwFlags & MONITORINFOF_PRIMARY) != 0, mi.rcMonitor});
            return TRUE;
        }, (LPARAM)&mons);
    std::stable_sort(mons.begin(), mons.end(), [](const M& a, const M& b) { return a.primary && !b.primary; });
    vector<ScreenInfo> out;
    for (size_t i = 0; i < mons.size(); ++i) {
        int w = mons[i].r.right - mons[i].r.left, h = mons[i].r.bottom - mons[i].r.top;
        out.push_back({W(F("Screen %d%s  (%d x %d)", (int)i + 1, mons[i].primary ? ", main" : "", w, h)), mons[i].r.left, mons[i].r.top, w, h});
    }
    return out;
}

// the windows one can capture: visible, titled, not hidden by the system (a minimised window is listed: it is brought back when the recording starts)
vector<WinInfo> windows(HWND skip) {
    struct Ctx {
        HWND skip;
        vector<WinInfo> out;
    } ctx{skip, {}};
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            Ctx* c = (Ctx*)lp;
            if (test_quiet()) {                                // tests: their own windows only, hidden ones
                wchar_t name[64] = L"";
                GetWindowTextW(hwnd, name, 64);
                if (wcsncmp(name, L"GT_", 3) == 0) c->out.push_back({hwnd, name});
                return TRUE;
            }
            if (hwnd == c->skip || !IsWindowVisible(hwnd)) return TRUE;
            int n = GetWindowTextLengthW(hwnd);
            if (n == 0) return TRUE;
            DWORD cloaked = 0;
            DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked);            // windows of other virtual desktops, apps in the background
            if (cloaked) return TRUE;
            wstring t(n + 1, L'\0');
            int got = GetWindowTextW(hwnd, &t[0], n + 1);
            t.resize(got > 0 ? got : 0);
            if (t.empty()) return TRUE;
            RECT r;
            GetWindowRect(hwnd, &r);
            if ((!IsIconic(hwnd) && (r.right - r.left < 40 || r.bottom - r.top < 40)) || t == L"Program Manager" || t == L"Settings" ||
                t == L"Microsoft Text Input Application")
                return TRUE;
            c->out.push_back({hwnd, t});
            return TRUE;
        }, (LPARAM)&ctx);
    return ctx.out;
}

bool is_minimized(HWND h) { return IsIconic(h) != FALSE; }

// the visible rectangle of a window (without its invisible shadow border), in physical pixels
R4 window_rect(HWND h) {
    RECT r{};
    if (DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r) != S_OK && !GetWindowRect(h, &r)) return {0, 0, 0, 0};
    return {r.left, r.top, r.right - r.left, r.bottom - r.top};
}

DWORD process_of(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid;
}

// a window to the front: the system refuses it to a program that is not in front, a tap on Alt lifts the refusal
void bring_to_front(HWND h) {
    if (test_quiet()) return;
    if (is_minimized(h)) ShowWindow(h, SW_RESTORE);
    keybd_event(VK_MENU, 0, 0, 0);
    keybd_event(VK_MENU, 0, KEYEVENTF_KEYUP, 0);
    SetForegroundWindow(h);
}

POINT cursor_pos() {
    if (g_test_cursor) return *g_test_cursor;
    POINT p{};
    GetCursorPos(&p);
    return p;
}

// the tool's own window is not in the recording (Windows 10 2004 and later)
bool exclude_from_capture(HWND h, bool on) { return SetWindowDisplayAffinity(h, on ? 0x11 : 0) != FALSE; }

// a picture of a rectangle of the screen, as it is shown (the caller deletes it); nullptr when there is nothing to take
HBITMAP grab_screen(R4& r, bool cursor) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int x2 = std::min(r.x + r.w, vx + GetSystemMetrics(SM_CXVIRTUALSCREEN)), y2 = std::min(r.y + r.h, vy + GetSystemMetrics(SM_CYVIRTUALSCREEN));
    int x = std::max(r.x, vx), y = std::max(r.y, vy), w = x2 - x, h = y2 - y;
    if (w < 1 || h < 1) return nullptr;
    r = {x, y, w, h};
    HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
    HBITMAP bm = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bm);
    HDC from = screen;
    int fx = x, fy = y;
    HBITMAP fake = nullptr;
    HGDIOBJ fake_old = nullptr;
    if (!test_screen().empty()) {                              // tests: a picture of all the screens takes their place
        fake = (HBITMAP)LoadImageW(nullptr, test_screen().c_str(), IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
        from = CreateCompatibleDC(screen);
        fake_old = SelectObject(from, fake);
        fx = x - vx;
        fy = y - vy;
        cursor = false;
    }
    bool ok = bm && BitBlt(mem, 0, 0, w, h, from, fx, fy, SRCCOPY | CAPTUREBLT);
    if (from != screen) {
        SelectObject(from, fake_old);
        DeleteDC(from);
        DeleteObject(fake);
    }
    CURSORINFO ci{sizeof ci};
    ICONINFO ii{};
    if (ok && cursor && GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) && GetIconInfo(ci.hCursor, &ii)) {
        DrawIconEx(mem, ci.ptScreenPos.x - x - (int)ii.xHotspot, ci.ptScreenPos.y - y - (int)ii.yHotspot, ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
    }
    SelectObject(mem, old);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    if (!ok && bm) {
        DeleteObject(bm);
        bm = nullptr;
    }
    return bm;
}

bool bitmap_to_clipboard(HWND owner, HBITMAP bm) {
    BITMAP info{};
    if (!bm || !GetObjectW(bm, sizeof info, &info)) return false;
    int w = info.bmWidth, h = info.bmHeight;
    size_t stride = ((size_t)w * 3 + 3) & ~(size_t)3;
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + stride * h);
    if (!g) return false;
    BITMAPINFOHEADER* bi = (BITMAPINFOHEADER*)GlobalLock(g);
    *bi = {};
    bi->biSize = sizeof *bi;
    bi->biWidth = w;
    bi->biHeight = h;
    bi->biPlanes = 1;
    bi->biBitCount = 24;                                       // no alpha channel: some programs would read it as transparent
    bi->biCompression = BI_RGB;
    HDC screen = GetDC(nullptr);
    bool ok = GetDIBits(screen, bm, 0, h, bi + 1, (BITMAPINFO*)bi, DIB_RGB_COLORS) == h;
    ReleaseDC(nullptr, screen);
    wchar_t test[MAX_PATH];                                    // tests: what would go to the clipboard goes to this file, the clipboard is left alone
    if (ok && GetEnvironmentVariableW(L"GRABBER_CLIPBOARD_FILE", test, MAX_PATH) > 0) {
        FILE* f = _wfopen(test, L"wb");
        ok = f && fwrite(bi, 1, sizeof *bi + stride * h, f) == sizeof *bi + stride * h;
        if (f) fclose(f);
        GlobalUnlock(g);
        GlobalFree(g);
        return ok;
    }
    GlobalUnlock(g);
    if (ok) {
        ok = false;
        for (int i = 0; i < 20 && !ok; ++i) {                  // another program may hold the clipboard for a moment
            ok = OpenClipboard(owner) != FALSE;
            if (!ok) Sleep(20);
        }
        if (ok) {
            ok = EmptyClipboard() && SetClipboardData(CF_DIB, g);
            if (ok) g = nullptr;                               // the clipboard owns it now
            CloseClipboard();
        }
    }
    if (g) GlobalFree(g);
    return ok;
}

// ------------------------------------------------------------------------------------------------ the sound
namespace {
struct ComInit {
    bool ok;
    ComInit() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~ComInit() {
        if (ok) CoUninitialize();
    }
};

template <class T>
struct Rel {
    T* p = nullptr;
    ~Rel() {
        if (p) p->Release();
    }
    T** operator&() { return &p; }
    T* operator->() { return p; }
    operator bool() const { return p != nullptr; }
};

wstring friendly_name(IMMDevice* d) {
    Rel<IPropertyStore> ps;
    if (FAILED(d->OpenPropertyStore(STGM_READ, &ps))) return L"";
    PROPVARIANT v;
    PropVariantInit(&v);
    wstring r;
    if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal) r = v.pwszVal;
    PropVariantClear(&v);
    return r;
}
}  // namespace

// the names of the microphones (WASAPI inputs), the default one first; empty when there is none
vector<wstring> microphones() {
    vector<wstring> names;
    std::thread([&] {
        ComInit com;
        Rel<IMMDeviceEnumerator> en;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) return;
        wstring def;
        Rel<IMMDevice> dd;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &dd))) def = friendly_name(dd.p);
        Rel<IMMDeviceCollection> col;
        if (FAILED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col))) return;
        UINT n = 0;
        col->GetCount(&n);
        for (UINT i = 0; i < n; ++i) {
            Rel<IMMDevice> d;
            if (FAILED(col->Item(i, &d))) continue;
            wstring nm = friendly_name(d.p);
            if (!nm.empty() && std::find(names.begin(), names.end(), nm) == names.end()) names.push_back(nm);
        }
        auto it = std::find(names.begin(), names.end(), def);
        if (it != names.end() && it != names.begin()) std::rotate(names.begin(), it, it + 1);
    }).join();
    return names;
}

AudioTrack::AudioTrack(const fs::path& p, bool mic, const wstring& device) : path(p), mic_(mic), device_(device) {}

AudioTrack::~AudioTrack() { stop(); }

bool AudioTrack::start() {
    th_ = std::thread([this] { run(); });
    for (int i = 0; i < 300 && state_ == 0; ++i) Sleep(10);          // wait for the stream to open (or to fail)
    ok = state_ == 1;
    if (!ok) {
        stop_ = true;
        if (th_.joinable()) th_.join();
    }
    return ok;
}

void AudioTrack::stop() {
    stop_ = true;
    if (th_.joinable()) th_.join();
}

static void put_le(FILE* f, unsigned long long v, int n) {
    for (int i = 0; i < n; ++i) fputc((int)((v >> (8 * i)) & 0xFF), f);
}

// the WAV header, 80 bytes: room is kept for 64-bit sizes (RF64), a plain header cannot count more than 4 GB of sound
static const int WAV_HEAD = 80;
static void wav_header(FILE* f, unsigned long long data_len, int rate, int oc) {
    unsigned long long riff_len = data_len + WAV_HEAD - 8;
    bool big = riff_len > 0xFFFFFFFFull;
    fwrite(big ? "RF64" : "RIFF", 1, 4, f);
    put_le(f, big ? 0xFFFFFFFFull : riff_len, 4);
    fwrite("WAVE", 1, 4, f);
    fwrite(big ? "ds64" : "JUNK", 1, 4, f);
    put_le(f, 28, 4);
    put_le(f, big ? riff_len : 0, 8);
    put_le(f, big ? data_len : 0, 8);
    put_le(f, big ? data_len / (oc * 2) : 0, 8);
    put_le(f, 0, 4);
    fwrite("fmt ", 1, 4, f);
    put_le(f, 16, 4);
    put_le(f, 1, 2);
    put_le(f, oc, 2);
    put_le(f, rate, 4);
    put_le(f, rate * oc * 2, 4);
    put_le(f, oc * 2, 2);
    put_le(f, 16, 2);
    fwrite("data", 1, 4, f);
    put_le(f, big ? 0xFFFFFFFFull : data_len, 4);
}

void AudioTrack::run() {
    ComInit com;
    Rel<IMMDeviceEnumerator> en;
    Rel<IMMDevice> dev;
    Rel<IAudioClient> cl;
    Rel<IAudioCaptureClient> cap;
    WAVEFORMATEX* wf = nullptr;
    auto fail = [&](const wchar_t* m) {
        error = m;
        if (wf) CoTaskMemFree(wf);
        state_ = -1;
    };
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) return fail(L"no sound system");
    if (mic_) {
        if (!device_.empty()) {
            Rel<IMMDeviceCollection> col;
            UINT n = 0;
            if (SUCCEEDED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col))) col->GetCount(&n);
            for (UINT i = 0; i < n && !dev; ++i) {
                Rel<IMMDevice> d;
                if (SUCCEEDED(col->Item(i, &d)) && friendly_name(d.p) == device_) {
                    dev.p = d.p;
                    d.p = nullptr;
                }
            }
        }
        if (!dev && FAILED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev))) return fail(L"no microphone");
    } else if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) {
        return fail(L"no speakers");
    }
    if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cl))) return fail(L"the sound device is not available");
    if (FAILED(cl->GetMixFormat(&wf))) return fail(L"no sound format");
    if (FAILED(cl->Initialize(AUDCLNT_SHAREMODE_SHARED, mic_ ? 0 : AUDCLNT_STREAMFLAGS_LOOPBACK, 5000000, 0, wf, nullptr))) return fail(L"the sound device refused");
    if (FAILED(cl->GetService(__uuidof(IAudioCaptureClient), (void**)&cap))) return fail(L"no capture service");
    int channels = wf->nChannels, rate = (int)wf->nSamplesPerSec, bits = wf->wBitsPerSample;
    bool is_float = wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE) is_float = ((WAVEFORMATEXTENSIBLE*)wf)->SubFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT;
    int bytes = bits / 8, oc = std::min(channels, 2);
    CoTaskMemFree(wf);
    wf = nullptr;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) return fail(L"cannot write the sound file");
    wav_header(f, 0, rate, oc);                                // rewritten every second with the length so far: a kept recording can be heard
    // the sound thread is served first by Windows (MMCSS): a busy processor does not make it late
    DWORD task_idx = 0;
    HANDLE task = AvSetMmThreadCharacteristicsW(L"Audio", &task_idx);
    // WASAPI dates each packet on the performance counter, in 100 ns: qoff turns that into now()
    LARGE_INTEGER qf, qc;
    QueryPerformanceFrequency(&qf);
    QueryPerformanceCounter(&qc);
    double qoff = now() - (double)qc.QuadPart / (double)qf.QuadPart;
    if (FAILED(cl->Start())) {
        fclose(f);
        if (task) AvRevertMmThreadCharacteristics(task);
        return fail(L"the sound device did not start");
    }
    t0 = now();
    state_ = 1;
    unsigned long long frames_out = 0;                         // frames written
    int extra = 0;
    bool anchored = false;                                     // t0 is the date of the first packet
    long long tol = rate / 25;                                 // 40 ms: a packet that far from its place is put back there
    double head_at = now();
    vector<short> buf;
    auto silence = [&](long long n) {
        vector<short> z((size_t)n * oc, 0);
        fwrite(z.data(), sizeof(short), z.size(), f);
        frames_out += (unsigned long long)n;
    };
    auto sample = [&](const BYTE* p) -> float {
        if (is_float) return *(const float*)p;
        if (bytes == 2) return *(const short*)p / 32768.f;
        if (bytes == 3) return (((int)(p[0] << 8 | p[1] << 16 | p[2] << 24)) >> 8) / 8388608.f;
        if (bytes == 4) return *(const int*)p / 2147483648.f;
        if (bytes == 1) return ((int)p[0] - 128) / 128.f;
        return 0.f;
    };
    auto to16 = [](float v) -> short {
        v = std::max(-1.f, std::min(1.f, v));
        return (short)std::lround(v * 32767.f);
    };
    while (true) {
        bool stopping = stop_;
        bool got = false;
        UINT32 n = 0;
        HRESULT hr = S_OK;
        while (SUCCEEDED(hr = cap->GetNextPacketSize(&n)) && n > 0) {
            BYTE* data = nullptr;
            UINT32 fr = 0;
            DWORD flags = 0;
            UINT64 dpos = 0, qpos = 0;
            if (FAILED(cap->GetBuffer(&data, &fr, &flags, &dpos, &qpos))) break;
            got = true;
            // each packet goes where its date says: a late device or a gap does not shift the rest of the sound
            UINT32 skip = 0;
            if (qpos && !(flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR)) {
                double at = (double)qpos * 1e-7 + qoff;
                if (!anchored && frames_out == 0) t0 = at;
                long long d = std::llround((at - t0) * rate) - (long long)frames_out;
                if (d > tol) silence(d);                        // a gap: nothing was played, or the device dropped some
                else if (d < -tol) skip = (UINT32)std::min<long long>(fr, -d);        // already covered by silence: its start is dropped
            }
            anchored = true;
            buf.assign((size_t)(fr - skip) * oc, 0);
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                for (UINT32 i = skip; i < fr; ++i) {
                    const BYTE* fp = data + (size_t)i * channels * bytes;
                    float l = sample(fp), r = oc == 2 ? sample(fp + bytes) : l, norm = 1.f;
                    if (channels >= 4) {                       // front pair, then (5.1, 7.1) centre and low frequency, back pair, side pair
                        auto ch = [&](int k) { return k < channels ? 0.707f * sample(fp + k * bytes) : 0.f; };
                        if (channels == 4) {                   // quad: front pair, back pair
                            l += ch(2);
                            r += ch(3);
                            norm = 1.707f;
                        } else {
                            float c = ch(2);
                            l += c + ch(4) + ch(6);
                            r += c + ch(5) + ch(7);
                            norm = channels >= 8 ? 3.1f : 2.4f;
                        }
                    }
                    size_t o = (size_t)(i - skip) * oc;
                    buf[o] = to16(l / norm);
                    if (oc == 2) buf[o + 1] = to16(r / norm);
                }
            }
            int pk = peak;
            for (short s : buf) pk = std::max(pk, (int)std::abs((int)s));
            peak = pk;
            fwrite(buf.data(), sizeof(short), buf.size(), f);
            frames_out += fr - skip;
            cap->ReleaseBuffer(fr);
        }
        if (FAILED(hr)) lost = true;                           // unplugged or changed: silence from here, and the window says so
        // nothing comes while nothing plays: silence is written, 200 ms behind the clock so that a late packet still finds its place
        long long want = (long long)((now() - 0.2 - t0) * rate);
        if (want - (long long)frames_out > tol) silence(want - (long long)frames_out);
        if (stopping && (!got || ++extra >= 5)) break;          // what is still in the buffer is read; a source that keeps coming does not hold the stop
        if (now() - head_at >= 1.0) {                          // the header follows the length: a crash leaves a WAV that plays
            head_at = now();
            long long pos = _ftelli64(f);
            _fseeki64(f, 0, SEEK_SET);
            wav_header(f, frames_out * oc * 2, rate, oc);
            _fseeki64(f, pos, SEEK_SET);
            fflush(f);
        }
        Sleep(10);
    }
    long long upto = (long long)((now() - t0) * rate);         // the sound lasts to the stop, as the picture does
    if (upto > (long long)frames_out) silence(upto - (long long)frames_out);
    if (task) AvRevertMmThreadCharacteristics(task);
    cl->Stop();
    fseek(f, 0, SEEK_SET);
    wav_header(f, frames_out * oc * 2, rate, oc);
    fclose(f);
}

// ------------------------------------------------------------------------------------------------ the recording
static fs::path make_temp_dir() {
    wchar_t t[MAX_PATH];
    GetTempPathW(MAX_PATH, t);
    for (int i = 0; i < 100; ++i) {
        fs::path p = fs::path(t) / (L"grabber" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64() % 100000000 + i));
        if (CreateDirectoryW(p.c_str(), nullptr)) return p;
    }
    return fs::path();                                         // no temporary folder: the recording cannot start, and nothing is ever deleted
}

Recording::Recording(const wstring& ffmpeg, const Target& tg, const fs::path& out_dir, bool sound, bool cursor, const Comp& comp,
                     const wstring& webcam, const string& corner, bool mic_on, const wstring& mic_device)
    : target(tg), ffmpeg_(ffmpeg), webcam_(webcam), out_dir_(out_dir), comp_(comp), corner_(corner), cursor_(cursor) {
    if (corner_ != "bl" && corner_ != "br" && corner_ != "tl" && corner_ != "tr") corner_ = "bl";
    dir = make_temp_dir();
    video_ = dir / L"video_%03d.mkv";
    if (sound) audio.reset(new AudioTrack(dir / L"sound.wav", false, L""));
    if (mic_on) mic.reset(new AudioTrack(dir / L"mic.wav", true, mic_device));
}

Recording::~Recording() {
    stop_follow_ = true;
    if (follow_th_.joinable()) follow_th_.join();
}

wstring Recording::get_error() const {
    std::lock_guard<std::mutex> lk(mu_);
    return error_;
}

void Recording::set_error(const wstring& e) {
    std::lock_guard<std::mutex> lk(mu_);
    error_ = e;
}

// the pieces of the video written so far, in order
vector<fs::path> Recording::video_parts() const {
    vector<fs::path> parts;
    std::error_code ec;
    if (dir.empty()) return parts;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        wstring n = e.path().filename().wstring();
        if (n.rfind(L"video_", 0) == 0 && e.path().extension() == L".mkv") parts.push_back(e.path());
    }
    std::sort(parts.begin(), parts.end());
    return parts;
}

unsigned long long Recording::disk_bytes() const {
    unsigned long long total = 0;
    std::error_code ec;
    if (dir.empty()) return 0;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        std::error_code e2;
        if (e.is_regular_file(e2)) total += (unsigned long long)e.file_size(e2);
    }
    return total;
}

bool Recording::alive() const { return proc_.process && WaitForSingleObject(proc_.process, 0) == WAIT_TIMEOUT; }

static double clock_at(const string& text, size_t at) {
    int h = 0, m = 0;
    double s = 0;
    return sscanf(text.c_str() + at, "%d:%d:%lf", &h, &m, &s) == 3 ? h * 3600.0 + m * 60.0 + s : 0;
}

// the length of a media file, in seconds (0 when it cannot be read): ffmpeg prints it
static double media_duration(const wstring& ffmpeg, const fs::path& file) {
    string so, se;
    run_capture({ffmpeg, L"-hide_banner", L"-i", file.wstring()}, so, se, 30000);
    size_t i = se.find("Duration: ");
    double d = i == string::npos ? 0 : clock_at(se, i + 10);
    if (d > 0) return d;
    // a piece cut short (ffmpeg killed) states no length: its packets are read through, the last time is its length
    run_capture({ffmpeg, L"-hide_banner", L"-nostdin", L"-i", file.wstring(), L"-map", L"0:v:0", L"-c", L"copy", L"-f", L"null", L"-"}, so, se, 120000);
    i = se.rfind("time=");
    return i == string::npos ? 0 : clock_at(se, i + 5);
}

// the lengths of all the pieces, read by one ffmpeg (it states one "Duration" per input, in order); a piece it cannot tell is read alone
static vector<double> media_durations(const wstring& ffmpeg, const vector<fs::path>& files) {
    vector<double> d(files.size(), 0);
    if (files.size() > 1) {
        vector<wstring> cmd = {ffmpeg, L"-hide_banner"};
        for (auto& f : files) {
            cmd.push_back(L"-i");
            cmd.push_back(f.wstring());
        }
        string so, se;
        run_capture(cmd, so, se, 60000);
        size_t at = 0;
        for (size_t k = 0; k < files.size(); ++k) {
            size_t in = se.find(F("Input #%d,", (int)k), at);
            if (in == string::npos) break;
            size_t i = se.find("Duration: ", in), next = se.find(F("Input #%d,", (int)k + 1), in);
            if (i != string::npos && (next == string::npos || i < next)) d[k] = clock_at(se, i + 10);
            at = in + 1;
        }
    }
    for (size_t k = 0; k < files.size(); ++k)
        if (d[k] <= 0) d[k] = media_duration(ffmpeg, files[k]);
    return d;
}

double Recording::elapsed() const {
    double t = t_video_;
    if (t < 0) return 0;
    double n = now();
    return std::max(0.0, n - t - paused_total(n));
}

// the capture goes on during a pause (stopping and restarting ffmpeg would lose a second each time): the part is only marked
void Recording::pause(bool on) {
    if (on == paused()) return;
    if (on) {
        pause_at_ = now();
    } else {
        pauses_.push_back({pause_at_, now()});
        pause_at_ = -1;
    }
}

double Recording::paused_total(double upto) const {
    double s = pause_at_ >= 0 ? upto - pause_at_ : 0;
    for (auto& p : pauses_) s += p.second - p.first;
    return s;
}

// the test, for ffmpeg's select, that is true outside the pauses
string Recording::cut_filter() const {
    string s;
    for (auto& c : cuts_) s += (s.empty() ? "" : "+") + F("gte(t,%.3f)*lt(t,%.3f)", c.first, c.second);
    return "'not(" + s + ")'";
}

// the ffmpeg arguments of the picture to capture; w and h are set
bool Recording::input_args(vector<wstring>& a) {
    add(a, {"-f", "gdigrab", "-framerate", std::to_string(fps), "-draw_mouse", cursor_ ? "1" : "0"});
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (target.kind == Target::WINDOW) {
        // gdigrab's own "title=" mode shows nothing for windows drawn by the graphics card (browsers, most modern apps): the window is
        // brought to the front and its rectangle on the screen is recorded instead (it stays where it was when the recording began)
        HWND hw = target.hwnd;
        if (!IsWindow(hw)) {
            set_error(L"the window is closed");
            return false;
        }
        bool was_min = is_minimized(hw);
        bring_to_front(hw);                                    // restores it, and with the Alt press Windows lets it come to the front
        Sleep(was_min ? 1000 : 400);
        R4 r = window_rect(hw);
        int x2 = std::min(r.x + r.w, vx + vw), y2 = std::min(r.y + r.h, vy + vh);
        int x = std::max(r.x, vx), y = std::max(r.y, vy);
        w = (x2 - x) / 2 * 2;
        h = (y2 - y) / 2 * 2;
        if (w < 16 || h < 16) {
            set_error(L"the window is outside the screen");
            return false;
        }
        cap_ = {x, y, w, h};
        add(a, {"-offset_x", std::to_string(x), "-offset_y", std::to_string(y), "-video_size", F("%dx%d", w, h), "-i", "desktop"});
        return true;
    }
    if (target.kind == Target::APPS) {
        vector<HWND> hw;
        for (auto& wi : target.apps)
            if (IsWindow(wi.hwnd)) hw.push_back(wi.hwnd);
        if (hw.empty()) {
            set_error(L"the applications are closed");
            return false;
        }
        bool woke = false;
        for (HWND h2 : hw)
            if (is_minimized(h2)) {
                ShowWindow(h2, SW_RESTORE);
                woke = true;
            }
        bring_to_front(hw[0]);
        Sleep(woke ? 1000 : 400);
        vector<R4> rects;
        for (HWND h2 : hw) rects.push_back(window_rect(h2));
        vector<ScreenInfo> mons;
        for (auto& m : screens())
            for (auto& r : rects)
                if (m.x < r.x + r.w && r.x < m.x + m.w && m.y < r.y + r.h && r.y < m.y + m.h) {
                    mons.push_back(m);
                    break;
                }
        if (mons.empty()) mons.push_back({L"", vx, vy, vw, vh});
        int x1 = INT_MAX, y1 = INT_MAX, x2 = INT_MIN, y2 = INT_MIN;
        for (auto& m : mons) {
            x1 = std::min(x1, m.x);
            y1 = std::min(y1, m.y);
            x2 = std::max(x2, m.x + m.w);
            y2 = std::max(y2, m.y + m.h);
        }
        w = (x2 - x1) / 2 * 2;
        h = (y2 - y1) / 2 * 2;
        area_ = {x1, y1, w, h};
        apps_ = hw;
        for (HWND h2 : hw) pids_.insert(process_of(h2));
        R4 big = rects[0];
        for (auto& r : rects)
            if (r.w * r.h > big.w * big.h) big = r;
        win_size = {0, 0, std::max(2, std::min(big.w, w)), std::max(2, std::min(big.h, h))};
        cap_ = {x1, y1, w, h};
        add(a, {"-offset_x", std::to_string(x1), "-offset_y", std::to_string(y1), "-video_size", F("%dx%d", w, h), "-i", "desktop"});
        return true;
    }
    int rx2 = std::min(target.r.x + target.r.w, vx + vw), ry2 = std::min(target.r.y + target.r.h, vy + vh);        // what is on the screen
    int x = std::max(target.r.x, vx), y = std::max(target.r.y, vy);
    w = (rx2 - x) / 2 * 2;
    h = (ry2 - y) / 2 * 2;
    if (w < 16 || h < 16) {
        set_error(L"the zone is outside the screen, or too small");
        return false;
    }
    cap_ = {x, y, w, h};
    add(a, {"-offset_x", std::to_string(x), "-offset_y", std::to_string(y), "-video_size", F("%dx%d", w, h), "-i", "desktop"});
    return true;
}

vector<wstring> Recording::cam_input() const {
    if (webcam_.rfind(L"test:", 0) == 0) {                     // a test picture instead of a camera (the tests)
        return args_of({"-re", "-f", "lavfi", "-i", "testsrc=size=640x480:rate=30"});
    }
    vector<wstring> v = args_of({"-use_wallclock_as_timestamps", "1", "-thread_queue_size", "512", "-rtbufsize", "64M", "-f", "dshow", "-i"});
    v.push_back(L"video=" + webcam_);
    return v;
}

void Recording::watch(HANDLE h) {
    string pending;
    char buf[4096];
    DWORD n;
    while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0) {
        pending.append(buf, n);
        size_t i;
        while ((i = pending.find('\n')) != string::npos) {
            string line = pending.substr(0, i);
            pending.erase(0, i + 1);
            if (t_video_ < 0 && line.rfind("frame=", 0) == 0) {
                int fr = atoi(line.c_str() + 6);
                if (fr > 0) t_video_ = now();                  // "frame=0" comes before any picture, and when ffmpeg fails to start
            }
        }
    }
}

void Recording::errors(HANDLE h) {
    string all;
    char buf[4096];
    DWORD n;
    while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0) all.append(buf, n);
    // the first input states when its first picture was taken ("Duration: N/A, start: <wall clock seconds>"); the last error line is the error
    size_t d = all.find("Duration:");
    if (d != string::npos) {
        size_t s = all.find("start: ", d), e = all.find('\n', d);
        if (s != string::npos && s < e) start_wall_ = atof(all.c_str() + s + 7);
    }
    wstring last;
    for (auto& l : split_lines(all)) {
        for (const wchar_t* tag : {L"[error] ", L"[fatal] ", L"[panic] "}) {
            size_t i = l.find(tag);
            if (i != wstring::npos) {
                wstring m = trim(l.substr(i + wcslen(tag)));
                if (!m.empty()) last = m;
            }
        }
    }
    if (!last.empty()) set_error(last);
}

static void close_proc(Proc& p, std::thread& a, std::thread& b, bool kill) {
    if (p.process && kill && WaitForSingleObject(p.process, 0) == WAIT_TIMEOUT) {
        TerminateProcess(p.process, 1);
        WaitForSingleObject(p.process, 5000);
    }
    if (p.in) CloseHandle(p.in);
    if (a.joinable()) a.join();
    if (b.joinable()) b.join();
    for (HANDLE h : {p.out, p.err, p.process})
        if (h) CloseHandle(h);
    p = Proc();
}

bool Recording::start() {
    vector<wstring> inp;
    if (dir.empty()) {
        set_error(L"no temporary folder");
        return false;
    }
    {
        std::error_code ec;
        fs::create_directories(out_dir_, ec);
        fs::path probe = out_dir_ / L".grabber_write_test";
        FILE* pf = _wfopen(probe.c_str(), L"wb");
        if (!pf) {
            set_error(L"the folder of the videos cannot be written: " + out_dir_.wstring());
            abort();
            return false;
        }
        fclose(pf);
        fs::remove(probe, ec);
    }
    if (!input_args(inp)) {
        abort();
        return false;
    }
    bool test = !test_source().empty();
    if (test) {                                                // tests: a picture of the size of the capture instead of the screen
        inp = args_of({"-readrate", "1", "-readrate_initial_burst", "0.001", "-f", "image2", "-loop", "1", "-framerate", std::to_string(fps), "-i"});
        inp.push_back(test_source());
    }
    // ddagrab: the screen is read on the graphics card instead of copied by GDI (measured on 1920 x 1200 at 30 fps: NVENC 43 % of a core
    // with gdigrab, 2 % with ddagrab; at 60 fps gdigrab drops pictures). It sees one screen: a capture over two keeps gdigrab
    R4 mon;
    wchar_t gv[4];                                             // tests: GRABBER_GDIGRAB=1 records with gdigrab, to compare the two
    int out_idx = test || GetEnvironmentVariableW(L"GRABBER_GDIGRAB", gv, 4) > 0 ? -1 : dxgi_output(cap_, mon);
    vector<wstring> dda;
    if (out_idx >= 0)
        add(dda, {"-f", "lavfi", "-i", F("ddagrab=output_idx=%d:framerate=%d:draw_mouse=%d:offset_x=%d:offset_y=%d:video_size=%dx%d", out_idx, fps,
                                         cursor_ ? 1 : 0, cap_.x - mon.x, cap_.y - mon.y, cap_.w, cap_.h)});
    const Comp& P = comp_;
    R4 src = target.kind == Target::APPS ? win_size : R4{0, 0, w, h};
    bool full = lossless() || P.box_w <= 0 || P.box_h <= 0;           // AVI and PNG keep every pixel, and the compression may keep the size
    int box_w = full ? 1 << 20 : P.box_w, box_h = full ? 1 << 20 : P.box_h;
    fit_size(src.w ? src.w : w, src.h ? src.h : h, box_w, box_h, out_w, out_h);
    string pf = lossless() ? "bgr0" : "yuv420p";
    bool wide = w > 4096 || h > 4096;
    // the command of one way to record: from ddagrab or gdigrab, with one encoder. ready: the video is already the final one
    // (final size and quality, nothing to put on it), saving only copies it
    auto command = [&](bool from_dda, const string& key, bool& ready) {
        // NVENC takes the pictures where ddagrab leaves them, on the graphics card; anything else brings them back first
        bool on_card = from_dda && key == "nvenc";
        // the final MP4 is H.264: NVENC makes it up to 4096 pixels; the processor chosen for the MP4 makes it when saving
        ready = on_card && !lossless() && target.kind != Target::APPS && !has_cam() && !P.cpu && out_w <= 4096 && out_h <= 4096;
        // A bigger picture is shrunk while recording, by lanczos on the processor: on the card, scale_d3d11 is softer (36.7 dB against lanczos,
        // about bilinear) and fringes the text in colour, and CUDA or Vulkan cannot take ddagrab's pictures here. About a quarter of a core
        // on 1920 x 1200 (4 threads), against a whole second encode when saving
        bool shrink = ready && (out_w != w || out_h != h);
        if (shrink) on_card = false;
        string crop = "crop=trunc(iw/2)*2:trunc(ih/2)*2,format=" + pf;
        if (from_dda) crop = "hwdownload,format=bgra," + crop;
        if (test) crop = "settb=1/1000,setpts=(RTCTIME-RTCSTART)/(TB*1000000)," + crop;            // tests: a slow reading shortens nothing
        vector<wstring> cmd = {ffmpeg_};
        // level+info: the errors are told apart by their tag, and the input states the wall clock of its first picture (see errors)
        add(cmd, {"-hide_banner", "-loglevel", "level+info", "-y"});
        if (!test) add(cmd, {"-use_wallclock_as_timestamps", "1"});        // tests: with -re, wall clock stamps can stall ffmpeg for good
        add(cmd, from_dda ? dda : inp);
        // the camera is kept apart and put in its corner when saving: on the screen picture it would bring that picture back
        // from the graphics card (21 % of a core measured, against none)
        if (has_cam()) {
            add(cmd, cam_input());
            if (on_card) add(cmd, {"-filter_complex", "[1:v]format=" + pf + "[cam]", "-map", "0:v", "-map", "[cam]"});
            else add(cmd, {"-filter_complex", "[0:v]" + crop + "[bg];[1:v]format=" + pf + "[cam]", "-map", "[bg]", "-map", "[cam]"});
        } else if (shrink) {
            add(cmd, {"-vf", F("hwdownload,format=bgra,scale=%d:%d:flags=lanczos:threads=4,setsar=1,format=yuv420p", out_w, out_h)});
        } else if (!on_card) {
            add(cmd, {"-vf", crop});
        }
        if (ready) {                                           // the quality of the chosen compression, at a steady rate as the final encode makes it
            add(cmd, video_args(key, P, fps, true));
            add(cmd, {"-fps_mode", "cfr", "-r", std::to_string(fps)});
            // BT.601, as NVENC turns the card's pictures and as the final encode says it (see final_cmd)
            add(cmd, {"-colorspace", "bt470bg", "-color_primaries", "bt709", "-color_trc", "iec61966-2-1", "-color_range", "tv"});
        } else {
            Comp live;                                         // the pieces are encoded again when saving: fast, and good enough for that
            live.crf = 20;
            live.preset = "veryfast";
            add(cmd, video_args(key, live, fps, true, wide));
        }
        if (!on_card) add(cmd, {"-pix_fmt", pix_fmt(key)});
        return cmd;
    };
    t_start_ = now();
    if (audio) audio->start();                                 // started first: its start is trimmed to the picture's when joining
    if (mic) mic->start();
    string first = lossless() ? "lossless" : pick_encoder(ffmpeg_);
    vector<string> keys = {first};
    if (!lossless() && first != "cpu") keys.push_back("cpu");  // a graphics-card encoder that fails to start: the processor takes over
    struct Way {
        bool dda;
        string key;
    };
    vector<Way> ways;                                          // ddagrab first, gdigrab when it fails (another graphics card, a remote session)
    for (auto& key : keys) {
        if (!dda.empty()) ways.push_back({true, key});
        ways.push_back({false, key});
    }
    for (auto& way : ways) {
        const string& key = way.key;
        set_error(L"");
        t_video_ = -1;
        live_encoder = key;
        live_source = way.dda ? "ddagrab" : "gdigrab";
        start_wall_ = -1;
        vector<wstring> cmd = command(way.dda, key, final_ready_);
        add(cmd, {"-progress", "pipe:1", "-stats_period", "0.05", "-nostats"});
        // pieces of two minutes in the temporary folder: a long recording is never one huge file, and they are put together when saving
        wchar_t sg[16];                                        // tests: GRABBER_SEGMENT seconds
        string seg_time = GetEnvironmentVariableW(L"GRABBER_SEGMENT", sg, 16) > 0 ? U(sg) : "120";
        add(cmd, {"-f", "segment", "-segment_time", seg_time, "-segment_format", "matroska", "-reset_timestamps", "1"});
        add(cmd, {"-segment_format_options", "flush_packets=1:cluster_time_limit=1000"});    // on the disk every second: a killed ffmpeg loses one
        cmd.push_back(video_.wstring());
        {                                                      // ffmpeg dates the pictures on the wall clock: its distance to now()
            FILETIME ft;
            GetSystemTimePreciseAsFileTime(&ft);
            double n = now();
            ULARGE_INTEGER u{{ft.dwLowDateTime, ft.dwHighDateTime}};
            wall_off_ = (double)(u.QuadPart - 116444736000000000ull) * 1e-7 - n;
        }
        // above the normal priority: a busy processor does not make the capture drop pictures
        if (!spawn(cmd, proc_, true, true, true, ABOVE_NORMAL_PRIORITY_CLASS)) {
            set_error(L"ffmpeg could not start");
            continue;
        }
        watch_th_ = std::thread([this, h = proc_.out] { watch(h); });
        err_th_ = std::thread([this, h = proc_.err] { errors(h); });
        double end = now() + 20;                               // wait for the first picture (or the failure): a slow machine, two big screens
        while (t_video_ < 0 && WaitForSingleObject(proc_.process, 0) == WAIT_TIMEOUT && now() < end) Sleep(20);
        if (t_video_ >= 0) {
            if (target.kind == Target::APPS) follow_th_ = std::thread([this] { follow(); });
            return true;
        }
        close_proc(proc_, watch_th_, err_th_, true);
    }
    if (get_error().empty()) set_error(L"ffmpeg wrote no picture");
    abort();
    return false;
}

// apps: the rectangle (in the picture) of the application in front, false when another program is in front
bool Recording::front_rect(R4& out) const {
    HWND fg = g_test_front ? g_test_front.load() : GetForegroundWindow();
    if (!fg || !pids_.count(process_of(fg)) || is_minimized(fg)) return false;
    R4 r = window_rect(fg);
    if (r.w <= 0 || r.h <= 0) return false;
    if (std::find(apps_.begin(), apps_.end(), fg) == apps_.end()) {      // a dialog, a menu of the application: shown with its main window
        for (HWND hw : apps_) {
            if (process_of(hw) == process_of(fg) && !is_minimized(hw) && IsWindow(hw)) {
                R4 m = window_rect(hw);
                if (m.w <= 0 || m.h <= 0) continue;
                int x2 = std::max(r.x + r.w, m.x + m.w), y2 = std::max(r.y + r.h, m.y + m.h);
                r.x = std::min(r.x, m.x);
                r.y = std::min(r.y, m.y);
                r.w = x2 - r.x;
                r.h = y2 - r.y;
                break;
            }
        }
    }
    int x1 = std::max(r.x, area_.x) - area_.x, y1 = std::max(r.y, area_.y) - area_.y;
    int x2 = std::min(r.x + r.w, area_.x + area_.w) - area_.x, y2 = std::min(r.y + r.h, area_.y + area_.h) - area_.y;
    if (x2 - x1 < 16 || y2 - y1 < 16) return false;
    out = {x1, y1, x2 - x1, y2 - y1};
    return true;
}

void Recording::follow() {
    int last = -1;                                             // -1 nothing logged yet, 0 another program in front, 1 a rectangle
    R4 last_r;
    while (!stop_follow_) {
        R4 cur;
        bool has = front_rect(cur);
        bool same = (last >= 0) && ((!has && last == 0) ||
                                    (has && last == 1 && abs(cur.x - last_r.x) < 4 && abs(cur.y - last_r.y) < 4 && abs(cur.w - last_r.w) < 4 &&
                                     abs(cur.h - last_r.h) < 4));
        if (!same) {
            std::lock_guard<std::mutex> lk(mu_);
            log_.push_back({now(), has, cur});
            last = has ? 1 : 0;
            last_r = cur;
        }
        for (int i = 0; i < 10 && !stop_follow_; ++i) Sleep(10);
    }
}

// apps: [(start, rectangle, black)] from the log of the window in front, in seconds of the video; empty when there is nothing to cut
vector<Seg> Recording::segments() const {
    double tv = t_cap0_ >= 0 ? t_cap0_ : (double)t_video_;
    if (tv < 0) return {};
    vector<LogEntry> lg;
    {
        std::lock_guard<std::mutex> lk(mu_);
        lg = log_;
    }
    if (lg.empty()) return {{0.0, {0, 0, win_size.w, win_size.h}, false}};
    struct Pt {
        double t;
        bool has;
        R4 r;
    };
    auto same = [](const Pt& a, const Pt& b) {
        return a.has == b.has && (!a.has || (a.r.x == b.r.x && a.r.y == b.r.y && a.r.w == b.r.w && a.r.h == b.r.h));
    };
    vector<Pt> pts;
    for (auto& e : lg) pts.push_back({std::max(0.0, e.t - tv), e.has, e.r});
    pts[0].t = 0.0;
    double gap = 0.15;
    vector<Pt> out;
    while (true) {
        out.clear();
        for (auto& p : pts) {
            if (!out.empty() && p.t - out.back().t < gap) {
                out.back().has = p.has;
                out.back().r = p.r;
            } else if (out.empty() || !same(out.back(), p)) {
                out.push_back(p);
            }
        }
        if (out.size() <= 150) break;
        gap *= 2;
        pts = out;
    }
    vector<Seg> segs;
    bool have_prev = false;
    R4 prev;
    for (auto& p : out) {
        if (!p.has) {
            R4 r = have_prev ? prev : R4{0, 0, win_size.w, win_size.h};
            segs.push_back({p.t, r, true});
        } else {
            prev = p.r;
            have_prev = true;
            segs.push_back({p.t, p.r, false});
        }
    }
    return segs;
}

// apps: the filters that cut the recorded screen to the application in front ([0:v] to [vm])
string Recording::app_parts(int fps_, const vector<Seg>& segs) const {
    int ow = out_w, oh = out_h;
    size_t n = segs.size();
    vector<string> parts;
    if (n > 1) {
        string s = F("[0:v:0]split=%d", (int)n);
        for (size_t i = 0; i < n; ++i) s += F("[s%d]", (int)i);
        parts.push_back(s);
    } else {
        parts.push_back("[0:v:0]null[s0]");
    }
    for (size_t i = 0; i < n; ++i) {
        double a = segs[i].t;
        R4 r = segs[i].r;
        int cw = std::max(2, r.w / 2 * 2), ch = std::max(2, r.h / 2 * 2);
        string cut = F("trim=start=%.3f", a);
        if (i + 1 < n) cut += F(":end=%.3f", segs[i + 1].t);
        cut += ",setpts=PTS-STARTPTS,";
        string hold = segs[i].black ? ",drawbox=x=0:y=0:w=iw:h=ih:color=black:t=fill" : "";        // another program in front: black
        parts.push_back(F("[s%d]%scrop=%d:%d:%d:%d,scale=%d:%d:force_original_aspect_ratio=decrease:flags=lanczos,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:black,"
                          "setsar=1,fps=%d,format=%s%s[g%d]", (int)i, cut.c_str(), cw, ch, r.x, r.y, ow, oh, ow, oh, fps_, graph_pix(), hold.c_str(), (int)i));
    }
    string cat;
    for (size_t i = 0; i < n; ++i) cat += F("[g%d]", (int)i);
    if (has_cam()) {
        int cw = std::max(2, std::min(480, std::min(std::max(160, ow / 5), ow / 2))) / 2 * 2;
        parts.push_back(F("%sconcat=n=%d:v=1:a=0[vm0]", cat.c_str(), (int)n));
        parts.push_back(F("[0:v:1]scale=%d:-2,fps=%d,format=%s[cam]", cw, fps_, graph_pix()));
        parts.push_back(F("[vm0][cam]overlay=%s:eof_action=repeat%s,format=%s[vm]", corner_position(corner_).c_str(), lossless() ? ":format=rgb" : "",
                          graph_pix()));
    } else {
        parts.push_back(F("%sconcat=n=%d:v=1:a=0[vm]", cat.c_str(), (int)n));
    }
    string all;
    for (size_t i = 0; i < parts.size(); ++i) all += (i ? ";" : "") + parts[i];
    return all;
}

void Recording::abort() {
    stop_follow_ = true;
    close_proc(proc_, watch_th_, err_th_, true);
    if (follow_th_.joinable()) follow_th_.join();
    if (audio) audio->stop();
    if (mic) mic->stop();
    std::error_code ec;
    // a file still held for a moment (antivirus, sound driver) must not leave a folder that the next start would keep as an interrupted recording
    for (int i = 0; i < 10 && !dir.empty() && fs::exists(dir, ec); ++i) {
        fs::remove_all(dir, ec);
        if (fs::exists(dir, ec)) Sleep(200);
    }
}

// ends the recording and writes it in the folder: returns the path of the video, or of the folder of pictures (empty, with the error, when it failed)
wstring Recording::stop_and_save() {
    stop_follow_ = true;
    double t_stop = now();
    if (paused()) {                                            // stopped during a pause: it runs to the end
        pauses_.push_back({pause_at_, t_stop});
        pause_at_ = -1;
    }
    if (t_video_ >= 0) length_ = t_stop - t_video_ - paused_total(t_stop);
    if (proc_.in) {
        DWORD n;
        WriteFile(proc_.in, "q", 1, &n, nullptr);
    }
    if (proc_.process && WaitForSingleObject(proc_.process, 20000) != WAIT_OBJECT_0) TerminateProcess(proc_.process, 1);
    close_proc(proc_, watch_th_, err_th_, true);
    if (follow_th_.joinable()) follow_th_.join();
    if (audio) audio->stop();
    if (mic) mic->stop();
    std::error_code ec;
    vector<fs::path> parts = video_parts();
    while (!parts.empty() && (!fs::is_regular_file(parts.back(), ec) || fs::file_size(parts.back(), ec) == 0)) parts.pop_back();      // a piece cut short by the stop
    if (parts.empty()) {
        if (get_error().empty()) set_error(L"nothing was recorded");
        fs::remove_all(dir, ec);
        return L"";
    }
    // When was the first picture captured? Its progress comes with the delay of the encoder (up to two seconds). ffmpeg states the wall clock
    // of the first picture it read: that is the clock of the windows log and of the sound. Otherwise (tests) the video ended about when it was
    // stopped and began its own length before; ffmpeg reads the stop key every 0.1 s or so, so that guess is a little early
    double vlen = 0;
    for (double d : media_durations(ffmpeg_, parts)) vlen += d;
    // ddagrab hands over a picture about one frame after the screen showed it (a window turning white with a tone, 3 runs each on 1920 x 1200:
    // gdigrab -0.005 s between sound and picture, ddagrab -0.043 s): its date is put back by one frame
    double late = live_source == "ddagrab" ? 1.0 / fps : 0;
    double by_end = vlen > 0 ? t_stop - vlen : -1, by_wall = start_wall_ > 1e9 ? start_wall_ - wall_off_ - late : -1;
    if (by_wall > 0 && (by_end < 0 || std::abs(by_wall - by_end) < 1.0)) t_cap0_ = by_wall;
    else if (by_end > 0) t_cap0_ = by_end;
    else if (t_video_ >= 0) t_cap0_ = t_video_;
    if (vlen > 0) length_ = vlen;
    dating = F("%s, wall clock minus end guess %+.3f s", t_cap0_ == by_wall ? "wall clock" : "end guess", by_wall > 0 && by_end > 0 ? by_wall - by_end : 0.0);
    cuts_.clear();
    double t0 = t_cap0_ >= 0 ? t_cap0_ : (double)t_video_;
    double cut = 0;
    for (auto& p : pauses_) {
        // the clock of the video is known to a fifth of a second: the cut is a little wider, nothing that follows the press on pause is seen
        double a = std::max(0.0, p.first - t0 - 0.25), b = p.second - t0 + 0.1;
        if (vlen > 0) b = std::min(b, vlen);
        if (!cuts_.empty() && a <= cuts_.back().second) {      // resumed and paused again at once: one cut
            cut += std::max(0.0, b - cuts_.back().second);
            cuts_.back().second = std::max(b, cuts_.back().second);
        } else if (b > a) {
            cuts_.push_back({a, b});
            cut += b - a;
        }
    }
    video_len_ = vlen;
    if (vlen > 0) length_ = std::max(0.0, vlen - cut);
    if (vlen > 0 && length_ < 0.1) {
        set_error(L"the whole recording was paused");
        fs::remove_all(dir, ec);
        return L"";
    }
    vector<Seg> segs;
    if (target.kind == Target::APPS) segs = segments();
    fs::create_directories(out_dir_, ec);
    time_t tt = time(nullptr);
    tm lt;
    localtime_s(&lt, &tt);
    char stamp[64];
    strftime(stamp, sizeof stamp, "Capture-%Y%m%d-%H%M%S", &lt);
    wstring ext = format == "avi" ? L".avi" : format == "png" ? L"" : L".mp4";
    fs::path out = out_dir_ / (W(stamp) + ext);
    for (int k = 2; fs::exists(out, ec) && k < 1000; ++k) out = out_dir_ / (W(stamp) + L"-" + std::to_wstring(k) + ext);
    // the sounds that were heard (the PC, the microphone): mixed when there are two
    vector<AudioTrack*> tracks;
    for (AudioTrack* a : {audio.get(), mic.get()})
        if (a && a->t0 >= 0 && a->peak > 0 && fs::is_regular_file(a->path, ec)) tracks.push_back(a);
    // the pieces of the video and the sounds go straight into the last encode: a pass that joined them first rewrote the whole
    // video once more and encoded the sound to AAC twice
    vector<wstring> vin;
    if (parts.size() == 1) {
        vin = {L"-i", parts[0].wstring()};
    } else {                                                   // several pieces: put end to end
        string list;
        for (auto& p : parts) list += "file '" + U(p.filename().wstring()) + "'\n";                 // relative to the list, which is in the same folder
        fs::path lp = dir / L"parts.txt";
        write_text_file(lp, list);
        vin = args_of({"-f", "concat", "-safe", "0", "-i"});
        vin.push_back(lp.wstring());
    }
    string so, se;
    int rc = 0;
    bool joined = true;
    if (format == "avi") {                           // its size is known in advance: better said now than found out on a full disk
        double secs = length_ + (intro.first.empty() ? 0 : intro.second) + (outro.first.empty() ? 0 : outro.second);
        double need = (double)out_w * out_h * 3 * 30 * secs;
        std::error_code e2;
        auto room = fs::space(out_dir_, e2);
        if (!e2 && need + 1e8 > (double)room.available) {
            se = F("not enough room for the uncompressed AVI: %.1f GB are needed", need / 1073741824.0);
            rc = -1;
            joined = false;
        }
    }
    bool made = false;                                         // the folder of pictures is ours: it may be removed after a failure
    if (joined && format == "png") {
        made = fs::create_directory(out, ec);
        if (!made) {
            se = "the folder of the pictures cannot be created";
            rc = -1;
            joined = false;
        }
    }
    auto written = [&] {
        std::error_code e2;
        return fs::is_regular_file(format == "png" ? out / L"frame_000001.png" : out, e2);
    };
    if (joined) {
        string first = lossless() ? "raw" : comp_.cpu ? "cpu" : pick_encoder(ffmpeg_);
        vector<string> keys = {first};
        if (!lossless() && first != "cpu") keys.push_back("cpu");          // the graphics card fails here: the processor does it
        for (auto& key : keys) {
            bool copied = false;
            auto cmd = final_cmd(vin, tracks, out, key, segs, copied);
            final_encoder = copied ? "copy" : key;
            // below the normal priority: a long encode on the processor leaves the PC usable
            rc = run_capture(cmd, so, se, INFINITE, BELOW_NORMAL_PRIORITY_CLASS);
            if (rc == 0 && written()) break;
            if (format != "png") fs::remove(out, ec);
        }
    }
    bool failed = rc != 0 || !written();
    if (failed && made) fs::remove_all(out, ec);
    if (failed) {                                              // the recording is kept, not thrown away with the temporary files
        fs::path keep = dir.parent_path() / (L"grabber_kept_" + W(stamp).substr(8, 15));
        std::error_code e2;
        fs::rename(dir, keep, e2);
        kept_ = e2 ? dir.wstring() : keep.wstring();
    } else {
        fs::remove_all(dir, ec);
    }
    if (failed) {
        auto lines = split_lines(se);
        wstring last = L"ffmpeg failed";
        for (size_t i = lines.size(); i-- > 0;)
            if (!trim(lines[i]).empty()) {
                last = trim(lines[i]);
                break;
            }
        set_error(kept_.empty() ? last : last + L"  (the recording is kept in " + kept_ + L")");
        return L"";
    }
    return out.wstring();
}

// the sound outside the pauses, put end to end ([a0] to [am]); trimmed piece by piece: aselect of ffmpeg 8.0 drops nothing
// the parts of the video outside the pauses, in seconds of the video (end < 0: to the end)
vector<std::pair<double, double>> Recording::kept_spans() const {
    vector<std::pair<double, double>> keep;
    double pos = 0;
    for (auto& c : cuts_) {
        if (c.first - pos > 0.01) keep.push_back({pos, c.first});
        pos = c.second;
    }
    if (video_len_ <= 0 || video_len_ - pos > 0.05) keep.push_back({pos, -1});
    return keep;
}

// ------------------------------------------------------------------------------------------------
// the picture outside the pauses, put end to end (src to [vk]): the same pieces as the sound, so both stay together
void Recording::video_cuts(vector<string>& parts, const string& src) const {
    auto keep = kept_spans();
    int n = (int)keep.size();
    string head = src + "setpts=PTS-STARTPTS", cat;
    if (n > 1) {
        head += F(",split=%d", n);
        for (int i = 0; i < n; ++i) head += F("[k%d]", i);
        parts.push_back(head);
    }
    for (int i = 0; i < n; ++i) {
        string cut = F("trim=start=%.3f", keep[i].first);
        if (keep[i].second >= 0) cut += F(":end=%.3f", keep[i].second);
        cut += ",setpts=PTS-STARTPTS";
        if (n > 1) parts.push_back(F("[k%d]", i) + cut + F("[w%d]", i));
        else parts.push_back(head + "," + cut + "[vk]");
        cat += F("[w%d]", i);
    }
    if (n > 1) parts.push_back(cat + F("concat=n=%d:v=1:a=0[vk]", n));
}

// ------------------------------------------------------------------------------------------------
void Recording::audio_cuts(vector<string>& parts) const {
    auto keep = kept_spans();
    int n = (int)keep.size();
    string head = "[a0]aresample=48000:first_pts=0,aformat=channel_layouts=stereo", cat;
    if (n > 1) {
        head += F(",asplit=%d", n);
        for (int i = 0; i < n; ++i) head += F("[p%d]", i);
        parts.push_back(head);
    }
    for (int i = 0; i < n; ++i) {
        string cut = F("atrim=start=%.3f", keep[i].first);
        if (keep[i].second >= 0) cut += F(":end=%.3f", keep[i].second);
        cut += ",asetpts=PTS-STARTPTS";
        if (n > 1) parts.push_back(F("[p%d]", i) + cut + F("[q%d]", i));
        else parts.push_back(head + "," + cut + "[am]");
        cat += F("[q%d]", i);
    }
    if (n > 1) parts.push_back(cat + F("concat=n=%d:v=0:a=1[am]", n));
}

// the last encode: size and quality of the chosen compression, the intro and the outro put around the recording
// vin: the video input (one piece, or the list of the pieces); tracks: the sounds, each one put on the clock of the first picture
vector<wstring> Recording::final_cmd(const vector<wstring>& vin, const vector<AudioTrack*>& tracks, const fs::path& out, const string& enc,
                                     const vector<Seg>& segs, bool& copied) const {
    const Comp& P = comp_;
    int f = fps;
    int ow = out_w, oh = out_h;
    bool has_audio = !tracks.empty();
    string vmain = F("fps=%d,scale=%d:%d:flags=lanczos,setsar=1,format=%s", f, ow, oh, graph_pix());
    vector<wstring> vmap, amap;
    vector<wstring> cmd = {ffmpeg_};
    add(cmd, {"-hide_banner", "-loglevel", "error", "-y"});
    add(cmd, vin);
    double t0 = t_cap0_ >= 0 ? t_cap0_ : (double)t_video_;
    vector<string> pre;                                        // per sound: the silence put before it when it began after the first picture
    for (AudioTrack* a : tracks) {
        double lead = t0 - a->t0;                              // > 0: the sound began before the first picture: skip that start
        if (lead > 0) add(cmd, {"-ss", F("%.3f", lead)});
        // began after it: delayed in the graph (an -itsoffset would be undone by the asetpts=PTS-STARTPTS that follows)
        pre.push_back(lead < -0.0005 ? F("adelay=delays=%d:all=1,", (int)std::lround(-lead * 1000)) : "");
        cmd.push_back(L"-i");
        cmd.push_back(a->path.wstring());
    }
    // the sound no longer than the picture, as the joining pass left it
    string upto = video_len_ > 0 ? F("atrim=end=%.3f", video_len_) : "anull";
    string mix = tracks.size() == 2 ? "[1:a]" + pre[0] + "aresample=48000,aformat=channel_layouts=stereo[s];[2:a]" + pre[1] +
                                          "aresample=48000,aformat=channel_layouts=stereo[m];[s][m]amix=inputs=2:duration=longest:normalize=0,alimiter=limit=0.95," +
                                          upto + "[a0]"
                                    : has_audio ? "[1:a]" + pre[0] + upto + "[a0]" : "";
    std::error_code ec;
    bool intro_on = !intro.first.empty() && fs::is_regular_file(intro.first, ec) && intro.second > 0;
    bool outro_on = !outro.first.empty() && fs::is_regular_file(outro.first, ec) && outro.second > 0;
    copied = final_ready_ && format == "mp4" && !intro_on && !outro_on && segs.empty() && cuts_.empty() && !has_cam();
    if (copied) {                                              // the live video is already the final one: it is copied, only the sound is encoded
        vmap = args_of({"-map", "0:v:0"});
        if (tracks.size() == 2) {
            add(cmd, {"-filter_complex", mix});
            amap = args_of({"-map", "[a0]", "-shortest"});
        } else if (has_audio) {
            amap = args_of({"-map", "1:a", "-af", pre[0] + upto, "-shortest"});
        }
    } else if (!intro_on && !outro_on && segs.empty() && cuts_.empty() && tracks.size() <= 1 && !has_cam()) {
        vmap = args_of({"-vf", vmain, "-map", "0:v"});
        if (has_audio) amap = args_of({"-map", "1:a", "-af", pre[0] + upto, "-shortest"});
    } else {
        vector<string> parts, sg;
        if (has_audio) parts.push_back(mix);
        int k = 1 + (int)tracks.size();
        auto card = [&](const std::pair<wstring, double>& c, const char* tag) {
            add(cmd, {"-loop", "1", "-framerate", std::to_string(f), "-t", F("%.2f", c.second), "-i"});
            cmd.push_back(c.first);
            parts.push_back(F("[%d:v]fps=%d,scale=%d:%d:force_original_aspect_ratio=decrease:flags=lanczos,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:black,"
                              "setsar=1,format=%s,setpts=PTS-STARTPTS[v%s]", k, f, ow, oh, ow, oh, graph_pix(), tag));
            string seg = F("[v%s]", tag);
            if (has_audio) {
                parts.push_back(F("anullsrc=r=48000:cl=stereo,atrim=duration=%.2f,asetpts=PTS-STARTPTS[a%s]", c.second, tag));
                seg += F("[a%s]", tag);
            }
            sg.push_back(seg);
            ++k;
        };
        if (intro_on) card(intro, "i");
        if (!segs.empty()) {
            parts.push_back(app_parts(f, segs));
            if (!cuts_.empty()) parts.push_back("[vm]select=" + cut_filter() + F(",setpts=N/(%d*TB)[vc]", f));   // not through F whole: many pauses
        } else {
            string src = "[0:v:0]";
            if (has_cam()) {                                   // the camera: small, in its corner, 10 pixels from the edges of the picture
                int cw = std::max(2, std::min(480, std::min(std::max(160, w / 5), w / 2))) / 2 * 2;
                parts.push_back(F("[0:v:1]scale=%d:-2,format=%s[cam];[0:v:0][cam]overlay=%s:eof_action=repeat%s[ov]", cw, graph_pix(),
                                  corner_position(corner_).c_str(), lossless() ? ":format=rgb" : ""));
                src = "[ov]";
            }
            if (!cuts_.empty()) {                              // the pauses go first: what is cut out is neither scaled nor encoded
                video_cuts(parts, src);
                src = "[vk]";
            }
            parts.push_back(src + vmain + ",setpts=PTS-STARTPTS[vm]");
        }
        sg.push_back(cuts_.empty() || segs.empty() ? "[vm]" : "[vc]");
        if (has_audio) {
            if (cuts_.empty()) parts.push_back("[a0]aresample=48000,aformat=channel_layouts=stereo,asetpts=PTS-STARTPTS[am]");
            else audio_cuts(parts);
            sg.back() += "[am]";
        }
        if (outro_on) card(outro, "o");
        string cat;
        for (auto& s : sg) cat += s;
        parts.push_back(F("%sconcat=n=%d:v=1:a=%d[v]%s", cat.c_str(), (int)sg.size(), has_audio ? 1 : 0, has_audio ? "[a]" : ""));
        string all;
        for (size_t i = 0; i < parts.size(); ++i) all += (i ? ";" : "") + parts[i];
        if (all.size() < 20000) {                              // a command line may not be longer than about 32000 characters
            add(cmd, {"-filter_complex", all});
        } else {                                               // a long graph (many changes of window) goes through a file (ffmpeg 7 and later)
            fs::path script = dir / (L"graph_" + W(enc) + L".txt");
            write_text_file(script, all);
            add(cmd, {"-/filter_complex"});
            cmd.push_back(script.wstring());
        }
        vmap = args_of({"-map", "[v]"});
        amap = args_of({"-map", "[a]"});
    }
    add(cmd, vmap);
    if (format == "png") {                                     // two outputs: the pictures, then the sound beside them
        wstring pattern;
        for (wchar_t ch : out.wstring()) pattern += ch == L'%' ? wstring(L"%%") : wstring(1, ch);          // a % in the name of a folder is not a number
        add(cmd, {"-c:v", "png", "-pix_fmt", "rgb24"});
        cmd.push_back(pattern + L"\\frame_%06d.png");
        if (has_audio) {
            add(cmd, amap);
            add(cmd, {"-c:a", "pcm_s16le"});
            cmd.push_back((out / L"sound.wav").wstring());
        }
        return cmd;
    }
    if (has_audio) add(cmd, amap);
    if (format == "avi") {
        add(cmd, {"-c:v", "rawvideo", "-pix_fmt", "bgr24"});
        if (has_audio) add(cmd, {"-c:a", "pcm_s16le"});
    } else {
        if (copied) {
            add(cmd, {"-c:v", "copy"});
        } else {
            add(cmd, video_args(enc, P, f, false));
            add(cmd, {"-pix_fmt", pix_fmt(enc)});
            // the screen is turned to YUV with the BT.601 matrix, by ffmpeg as by NVENC: said in the file, as NVENC does, or a player
            // takes BT.709 for HD and the colours drift (red 208,16,16 read back as 223,34,11)
            add(cmd, {"-colorspace", "bt470bg", "-color_primaries", "bt709", "-color_trc", "iec61966-2-1", "-color_range", "tv"});
        }
        if (has_audio) add(cmd, {"-c:a", "aac", "-b:a", std::to_string(P.abr) + "k"});
        add(cmd, {"-movflags", "+faststart"});
    }
    cmd.push_back(out.wstring());
    return cmd;
}

// the program of a temporary folder named grabber<pid>_<number>, 0 for any other folder
static DWORD temp_pid(const wstring& n) {
    if (n.rfind(L"grabber", 0) != 0) return 0;
    size_t i = 7, u;
    while (i < n.size() && iswdigit(n[i])) ++i;
    if (i == 7 || i >= n.size() || n[i] != L'_') return 0;
    u = ++i;
    while (i < n.size() && iswdigit(n[i])) ++i;
    return i == u || i != n.size() ? 0 : (DWORD)_wtoi(n.c_str() + 7);
}

static bool has_video(const fs::path& d) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(d, ec)) {
        std::error_code e2;
        if (e.path().filename().wstring().rfind(L"video_", 0) == 0 && e.path().extension() == L".mkv" && e.file_size(e2) > 0 && !e2) return true;
    }
    return false;
}

// the temporary folders of the programs that no longer run (a crash, a power cut, a shutdown). One that holds video is never deleted:
// it is renamed grabber_kept_*, and the last one renamed is returned
fs::path purge_stale_temp() {
    wchar_t t[MAX_PATH];
    GetTempPathW(MAX_PATH, t);
    std::error_code ec;
    vector<fs::path> stale;
    for (auto& e : fs::directory_iterator(t, ec)) {
        std::error_code e2;
        DWORD pid = temp_pid(e.path().filename().wstring());
        if (!pid || !e.is_directory(e2)) continue;
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
        bool running = h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
        if (h) CloseHandle(h);
        if (!running) stale.push_back(e.path());
    }
    fs::path kept;
    for (auto& d : stale) {
        std::error_code e2;
        if (!has_video(d)) {
            fs::remove_all(d, e2);
            continue;
        }
        fs::path to = d.parent_path() / (L"grabber_kept_" + d.filename().wstring().substr(7));
        fs::rename(d, to, e2);
        if (!e2) kept = to;
    }
    return kept;
}
