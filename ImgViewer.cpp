//go fishing my darling
// Img-Viewer — a small, portable Win32 image viewer.
//
// Rendering: bundled ImageMagick (librsvg delegate — renders text/CSS) is the
// primary rasteriser; nanosvg (compiled in) is a zero-dependency fallback so the
// viewer still opens files when no `magick` bundle is present.
// Features: zoom (wheel + buttons), pan (drag), fit / 1:1, background toggle,
// manual reload, fast automatic reload on disk change, and convert-and-save to
// other image formats via ImageMagick.
//
// Style follows MyStyle: owner-draw toolbar buttons (Blue/Red/Green), DPI-aware
// S() sizing, i18n via Ls(), GDI+ drawing.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <richedit.h>
#ifndef MSFTEDIT_CLASS
#define MSFTEDIT_CLASS L"RICHEDIT50W"
#endif
#include <shlwapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <commdlg.h>
#include <winspool.h>
#include <objidl.h>
#include <objbase.h>
#include <shobjidl.h>
#include <gdiplus.h>
#include "MyStyle/API/filepicker_api.h"
#include "dpi.h"
#include "tooltip/tooltip.h"

#include <string>
#include <vector>
#include <map>
#include <set>
#include <algorithm>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "ImgViewer.h"

using namespace Gdiplus;

// ---------------------------------------------------------------------------
// Control IDs / messages / timers
// ---------------------------------------------------------------------------
#define IDC_OPEN     1001
#define IDC_RELOAD   1002
#define IDC_ZOOMOUT  1003
#define IDC_ZOOMIN   1004
#define IDC_FIT      1005
#define IDC_ACTUAL   1006
#define IDC_BG       1007
#define IDC_SAVEAS   1008
#define IDC_AUTO     1009
#define IDC_EXIT     1010
#define IDC_CONVERT  1011
#define IDC_PREVIOUS 1012
#define IDC_NEXT     1013
#define IDC_PRINT    1014
#define IDC_ROTATE_COMBO 1015
#define IDC_SAVE     1016
#define IDC_ABOUT    1017
#define IDC_DELETE   1018
#define IDC_ABOUT_RICH 2002
#define IDC_ABOUT_OK   2003
#define IDC_FIRST    IDC_OPEN
#define IDC_LAST     IDC_DELETE

#define IDM_FMT_BASE 40000   // popup menu ids for convert formats
#define IDM_ABOUT    41000   // Help -> About
#define IMGVIEWER_VERSION L"2026.12.10.09"

#define WM_APP_RENDERED (WM_APP + 1)

#define TID_POLL     1
#define TID_RENDER   2
#define TID_SPIN     3

static const double MIN_SCALE = 0.02;
static const double MAX_SCALE = 64.0;
static const int    MAX_PIX   = 6000;   // cap on a rendered raster edge

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static HINSTANCE g_hInst   = nullptr;
static HWND      g_hMain   = nullptr;
static HWND      g_hTip    = nullptr;
static UINT      g_dpi     = 96;
static ULONG_PTR g_gdiplusToken = 0;
static HFONT     g_fontBtn = nullptr;
static HFONT     g_fontUI  = nullptr;
static HFONT     g_fontArrow = nullptr;
static HFONT     g_fontPrintLabel = nullptr;
static HFONT     g_fontMenu = nullptr;

static std::map<std::wstring, std::wstring> g_loc;   // reserved for future locales

// ImageMagick location
static std::wstring g_magick;      // full path for "magick.exe"
static bool         g_magickOk = false;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
static std::wstring Ls(const wchar_t* key, const wchar_t* fallback)
{
    auto it = g_loc.find(key);
    return (it != g_loc.end()) ? it->second : std::wstring(fallback);
}

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static std::wstring quote(const std::wstring& s) { return L"\"" + s + L"\""; }

static std::wstring exeDir()
{
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    PathRemoveFileSpecW(buf);
    return buf;
}

static std::wstring tempDir()
{
    wchar_t buf[MAX_PATH];
    GetTempPathW(MAX_PATH, buf);
    return buf;
}

static bool fileExists(const std::wstring& p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring lowerExt(const std::wstring& path)
{
    std::wstring e;
    size_t dot = path.find_last_of(L'.');
    if (dot != std::wstring::npos) e = path.substr(dot + 1);
    for (auto& c : e) c = (wchar_t)towlower(c);
    return e;
}

// Loads locale/en_GB.txt next to the executable into g_loc.
// Format: key=value, one per line, '#' starts a comment, UTF-8 (BOM ok).
static void loadLocale()
{
    g_loc.clear();
    std::wstring path = exeDir() + L"\\locale\\en_GB.txt";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 1024 * 1024) {
        CloseHandle(h);
        return;
    }
    std::string buf((size_t)sz.QuadPart, 0);
    DWORD rd = 0;
    BOOL ok = ReadFile(h, &buf[0], (DWORD)sz.QuadPart, &rd, nullptr);
    CloseHandle(h);
    if (!ok) return;
    size_t start = 0;
    if (buf.size() >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF)
        start = 3;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, buf.data() + start,
                                   (int)(buf.size() - start), nullptr, 0);
    if (wlen <= 0) return;
    std::wstring wtext(wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, buf.data() + start,
                        (int)(buf.size() - start), &wtext[0], wlen);
    size_t pos = 0;
    while (pos <= wtext.size()) {
        size_t nl = wtext.find(L'\n', pos);
        std::wstring line = (nl == std::wstring::npos) ? wtext.substr(pos)
                                                       : wtext.substr(pos, nl - pos);
        pos = (nl == std::wstring::npos) ? wtext.size() + 1 : nl + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        size_t first = line.find_first_not_of(L" \t");
        if (first == std::wstring::npos) continue;
        if (line[first] == L'#') continue;
        size_t eq = line.find(L'=', first);
        if (eq == std::wstring::npos) continue;
        std::wstring key = line.substr(first, eq - first);
        while (!key.empty() && (key.back() == L' ' || key.back() == L'\t'))
            key.pop_back();
        std::wstring val = line.substr(eq + 1);
        if (!val.empty() && val[0] == L' ') val.erase(0, 1);
        if (!key.empty()) g_loc[key] = val;
    }
}

// ---------------------------------------------------------------------------
// ImageMagick discovery + portable environment
// ---------------------------------------------------------------------------
static void prependPath(const std::wstring& dir)
{
    DWORD n = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    std::wstring old(n ? n - 1 : 0, 0);
    if (n) GetEnvironmentVariableW(L"PATH", &old[0], n);
    SetEnvironmentVariableW(L"PATH", (dir + L";" + old).c_str());
}

static void setupBundleEnv(const std::wstring& dir)
{
    SetEnvironmentVariableW(L"MAGICK_HOME", dir.c_str());
    SetEnvironmentVariableW(L"MAGICK_CONFIGURE_PATH", dir.c_str());
    SetEnvironmentVariableW(L"MAGICK_CODER_MODULE_PATH", (dir + L"\\modules\\coders").c_str());
    SetEnvironmentVariableW(L"MAGICK_FILTER_MODULE_PATH", (dir + L"\\modules\\filters").c_str());
    prependPath(dir);
}

static void resolveMagick()
{
    std::wstring dir = exeDir();
    std::wstring bundled = dir + L"\\magick\\magick.exe";
    if (fileExists(bundled)) {
        g_magick = bundled;
        setupBundleEnv(dir + L"\\magick");
        g_magickOk = true;
        return;
    }
    std::wstring loose = dir + L"\\magick.exe";
    if (fileExists(loose)) {
        g_magick = loose;
        setupBundleEnv(dir);
        g_magickOk = true;
        return;
    }
    wchar_t found[MAX_PATH];
    if (SearchPathW(nullptr, L"magick.exe", nullptr, MAX_PATH, found, nullptr)) {
        g_magick = found;    // system install brings its own environment
        g_magickOk = true;
        return;
    }
    g_magickOk = false;
}

// Runs a command line hidden and waits. Returns true on exit code 0.
static bool runHidden(const std::wstring& cmd, DWORD timeoutMs = 30000)
{
    STARTUPINFOW si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cl(cmd.begin(), cmd.end());
    cl.push_back(0);
    if (!CreateProcessW(nullptr, cl.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD ec = 1;
    GetExitCodeProcess(pi.hProcess, &ec);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return ec == 0;
}

// ---------------------------------------------------------------------------
// Writable output formats offered by the Convert menu.
// A fixed list: ImageMagick only prints `-list format` to a real console, so
// runtime discovery is unreliable. These all work with the bundled coders.
// (GIMP's own .xcf is read-only in ImageMagick, so PSD is offered instead —
//  GIMP opens PSD natively.)
// ---------------------------------------------------------------------------
static std::vector<std::wstring> g_formats;
static bool                      g_formatsLoaded = false;

static bool isOpaqueFormat(const std::wstring& f)
{
    static const std::set<std::wstring> opaque = {
        L"JPEG", L"JPG", L"JPE", L"JFIF", L"BMP", L"BMP2", L"BMP3", L"DIB",
        L"PCX", L"PPM", L"PGM", L"PNM", L"PBM", L"JP2", L"J2K", L"PS", L"PS2",
        L"PS3", L"EPS", L"PDF", L"PCD", L"FAX", L"G3", L"G4", L"SGI", L"SUN",
        L"RAS", L"VDA", L"ICB", L"VST", L"XBM", L"WBMP", L"PAL"
    };
    return opaque.count(f) > 0;
}

static void loadFormats()
{
    if (g_formatsLoaded) return;
    g_formatsLoaded = true;
    g_formats = {
        L"PNG", L"JPG", L"JPEG", L"WEBP", L"GIF", L"BMP", L"TIFF", L"TIF",
        L"PSD", L"TGA", L"PCX", L"MIFF", L"PPM", L"PGM", L"PBM", L"PNM", L"DIB",
        L"SVG"
    };
}


static bool readFileBytes(const std::wstring& path, std::string& out)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    out.resize((size_t)sz.QuadPart);
    DWORD rd = 0;
    BOOL ok = TRUE;
    if (sz.QuadPart > 0)
        ok = ReadFile(h, &out[0], (DWORD)sz.QuadPart, &rd, nullptr);
    CloseHandle(h);
    return ok == TRUE;
}

// Reads the SVG's natural pixel size. Falls back to the SVG default (300x150).
static bool probeSize(const std::wstring& path, int& w, int& h)
{
    w = 0; h = 0;
    Bitmap* image = Bitmap::FromFile(path.c_str());
    if (image && image->GetLastStatus() == Ok) {
        w = (int)image->GetWidth();
        h = (int)image->GetHeight();
        delete image;
        if (w > 0 && h > 0) return true;
    }
    if (image) delete image;
    std::string bytes;
    if (readFileBytes(path, bytes)) {
        std::string copy = bytes;           // nsvgParse mutates the buffer
        copy.push_back('\0');
        NSVGimage* img = nsvgParse(&copy[0], "px", 96.0f);
        if (img) {
            w = (int)(img->width + 0.5f);
            h = (int)(img->height + 0.5f);
            nsvgDelete(img);
        }
    }
    if (w <= 0 || h <= 0) { w = 300; h = 150; }
    return true;
}

static Bitmap* rgbaToBitmap(const unsigned char* rgba, int w, int h)
{
    Bitmap* bm = new Bitmap(w, h, PixelFormat32bppARGB);
    Rect rc(0, 0, w, h);
    BitmapData bd;
    if (bm->LockBits(&rc, ImageLockModeWrite, PixelFormat32bppARGB, &bd) != Ok) {
        delete bm; return nullptr;
    }
    for (int y = 0; y < h; ++y) {
        uint8_t* dst = (uint8_t*)bd.Scan0 + (size_t)y * bd.Stride;
        const unsigned char* src = rgba + (size_t)y * w * 4;
        for (int x = 0; x < w; ++x) {
            dst[0] = src[2];  // B
            dst[1] = src[1];  // G
            dst[2] = src[0];  // R
            dst[3] = src[3];  // A
            dst += 4; src += 4;
        }
    }
    bm->UnlockBits(&bd);
    return bm;
}

static Bitmap* renderViaNanosvg(const std::wstring& path, int pxW, int pxH, double scale)
{
    std::string bytes;
    if (!readFileBytes(path, bytes)) return nullptr;
    bytes.push_back('\0');
    NSVGimage* img = nsvgParse(&bytes[0], "px", 96.0f);
    if (!img) return nullptr;
    NSVGrasterizer* rast = nsvgCreateRasterizer();
    if (!rast) { nsvgDelete(img); return nullptr; }

    std::vector<unsigned char> buf((size_t)pxW * pxH * 4, 0);
    nsvgRasterize(rast, img, 0, 0, (float)scale, buf.data(), pxW, pxH, pxW * 4);
    Bitmap* bm = rgbaToBitmap(buf.data(), pxW, pxH);

    nsvgDeleteRasterizer(rast);
    nsvgDelete(img);
    return bm;
}

static std::atomic<long> g_tmpCounter{0};

static Bitmap* renderViaMagick(const std::wstring& path, int pxW, int pxH, double scale)
{
    long id = g_tmpCounter.fetch_add(1);
    std::wstring out = tempDir() + L"imgviewer_r" +
                       std::to_wstring(GetCurrentProcessId()) + L"_" +
                       std::to_wstring(id) + L".png";

    int density = (int)(96.0 * scale + 0.5);
    if (density < 1) density = 1;
    if (density > 3000) density = 3000;

    std::wstring cmd = quote(g_magick) +
        L" -density " + std::to_wstring(density) +
        L" -background none " + quote(path) +
        L" -resize " + std::to_wstring(pxW) + L"x" + std::to_wstring(pxH) +
        L" " + quote(out);

    if (!runHidden(cmd)) { DeleteFileW(out.c_str()); return nullptr; }

    Bitmap* loaded = Bitmap::FromFile(out.c_str());
    Bitmap* result = nullptr;
    if (loaded && loaded->GetLastStatus() == Ok) {
        result = loaded->Clone(0, 0, loaded->GetWidth(), loaded->GetHeight(),
                               PixelFormat32bppARGB);
    }
    delete loaded;
    DeleteFileW(out.c_str());
    return result;
}

// ---------------------------------------------------------------------------
// Render worker thread (keeps the UI responsive during zoom/reload)
// ---------------------------------------------------------------------------
struct RenderReq {
    std::wstring path;
    int    pxW = 0, pxH = 0;
    double scale = 1.0;
    long   gen = 0;
    bool   useMagick = false;
};

struct RenderResult {
    Bitmap* bmp = nullptr;
    double  scale = 1.0;
    long    gen = 0;
};

static std::thread            g_worker;
static std::mutex             g_mx;
static std::condition_variable g_cv;
static RenderReq              g_req;
static bool                   g_hasReq = false;
static bool                   g_quit   = false;

static void workerMain()
{
    for (;;) {
        RenderReq req;
        {
            std::unique_lock<std::mutex> lk(g_mx);
            g_cv.wait(lk, [] { return g_hasReq || g_quit; });
            if (g_quit) return;
            req = g_req;
            g_hasReq = false;
        }
        Bitmap* bm = nullptr;
        if (req.useMagick) bm = renderViaMagick(req.path, req.pxW, req.pxH, req.scale);
        if (!bm)           bm = renderViaNanosvg(req.path, req.pxW, req.pxH, req.scale);

        RenderResult* res = new RenderResult{ bm, req.scale, req.gen };
        if (!PostMessageW(g_hMain, WM_APP_RENDERED, 0, (LPARAM)res)) {
            delete res->bmp;
            delete res;
        }
    }
}

static void postRequest(const RenderReq& r)
{
    { std::lock_guard<std::mutex> lk(g_mx); g_req = r; g_hasReq = true; }
    g_cv.notify_one();
}

// ---------------------------------------------------------------------------
// Owner-draw toolbar buttons (MyStyle)
// ---------------------------------------------------------------------------
enum class BtnColor { Blue, Red, Green, Purple, Teal, Orange, Indigo, Pink, Brown };
struct BtnTriplet { COLORREF base, hover, pressed; };

static BtnTriplet colorsFor(BtnColor c)
{
    switch (c) {
        case BtnColor::Blue:   return { RGB(168,200,232), RGB(186,214,242), RGB(144,180,216) };
        case BtnColor::Red:    return { RGB(232,168,168), RGB(242,188,188), RGB(212,144,144) };
        case BtnColor::Green:  return { RGB(160,206,168), RGB(180,220,188), RGB(136,186,146) };
        case BtnColor::Purple: return { RGB(194,168,226), RGB(210,190,238), RGB(172,144,208) };
        case BtnColor::Teal:   return { RGB(152,210,210), RGB(174,224,224), RGB(128,190,190) };
        case BtnColor::Orange: return { RGB(244,196,152), RGB(250,214,176), RGB(226,172,124) };
        case BtnColor::Indigo: return { RGB(168,172,226), RGB(188,192,238), RGB(144,150,208) };
        case BtnColor::Pink:   return { RGB(238,168,204), RGB(246,190,218), RGB(220,144,184) };
        case BtnColor::Brown:  return { RGB(206,178,152), RGB(220,196,174), RGB(184,154,126) };
        default:               return { RGB(225,225,225), RGB(229,241,251), RGB(204,228,247) };
    }
}

struct BtnDef {
    int         id;
    std::wstring text;
    BtnColor    color;
    int         icon;    // shell32 index, -1 = none
    std::wstring tip;
    HWND        hwnd = nullptr;
};

static std::vector<BtnDef> g_btns;

static LRESULT CALLBACK ButtonProc(HWND h, UINT m, WPARAM w, LPARAM l,
                                   UINT_PTR id, DWORD_PTR)
{
    switch (m) {
    case WM_MOUSEMOVE:
        if (!GetPropW(h, L"Hot")) {
            SetPropW(h, L"Hot", (HANDLE)1);
            TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            InvalidateRect(h, nullptr, TRUE);
        }
        break;
    case WM_MOUSELEAVE:
        RemovePropW(h, L"Hot");
        InvalidateRect(h, nullptr, TRUE);
        break;
    case WM_LBUTTONUP:
        InvalidateRect(h, nullptr, TRUE);
        break;
    case WM_NCDESTROY: {
        HICON hi = (HICON)GetPropW(h, L"Icon");
        if (hi) DestroyIcon(hi);
        RemovePropW(h, L"Icon");
        RemovePropW(h, L"Hot");
        RemoveWindowSubclass(h, ButtonProc, id);
        break;
    }
    }
    return DefSubclassProc(h, m, w, l);
}

static BtnColor colorForButton(int id, BtnColor fallback)
{
    switch (id) {
        case IDC_OPEN:    return BtnColor::Blue;
        case IDC_RELOAD:  return BtnColor::Teal;
        case IDC_DELETE:  return BtnColor::Red;
        case IDC_ZOOMOUT: return BtnColor::Purple;
        case IDC_ZOOMIN:  return BtnColor::Purple;
        case IDC_FIT:     return BtnColor::Indigo;
        case IDC_ACTUAL:  return BtnColor::Blue;
        case IDC_BG:      return BtnColor::Orange;
        case IDC_CONVERT: return BtnColor::Pink;
        case IDC_SAVEAS:  return BtnColor::Green;
        case IDC_PRINT:   return BtnColor::Brown;
        case IDC_AUTO:    return BtnColor::Teal;
        case IDC_EXIT:    return BtnColor::Red;
        default:          return fallback;
    }
}

static HWND createButton(HWND parent, const BtnDef& def)
{
    HWND b = CreateWindowExW(0, L"BUTTON", def.text.c_str(),
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 10, 10, parent, (HMENU)(INT_PTR)def.id, g_hInst, nullptr);
    SetWindowLongPtrW(b, GWLP_USERDATA,
                      (LONG_PTR)colorForButton(def.id, def.color));
    int iconIdx = (def.id == IDC_ZOOMOUT || def.id == IDC_ZOOMIN) ? 22 : def.icon;
    if (iconIdx >= 0) {
        HICON hi = nullptr;
        if (PrivateExtractIconsW(L"shell32.dll", iconIdx, S(16), S(16), &hi, nullptr, 1, 0) > 0 && hi)
            SetPropW(b, L"Icon", hi);
    }
    SetWindowSubclass(b, ButtonProc, 0, 0);
    return b;
}

static int measureButton(const std::wstring& text, bool hasIcon)
{
    HDC dc = GetDC(g_hMain);
    HGDIOBJ of = SelectObject(dc, g_fontBtn);
    SIZE sz{};
    GetTextExtentPoint32W(dc, text.c_str(), (int)text.size(), &sz);
    SelectObject(dc, of);
    ReleaseDC(g_hMain, dc);
    int w = hasIcon ? (S(8) + S(16) + S(6) + sz.cx + S(16))
                    : (S(16) + sz.cx + S(16));
    return w < S(55) ? S(55) : w;
}

static int measureButtonHeight()
{
    HDC dc = GetDC(g_hMain);
    HGDIOBJ of = SelectObject(dc, g_fontBtn);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, of);
    ReleaseDC(g_hMain, dc);
    int content = std::max(S(16), (int)tm.tmHeight);
    return content + S(3) * 2;
}

static void drawButton(LPDRAWITEMSTRUCT dis)
{
    BtnColor c = (BtnColor)GetWindowLongPtrW(dis->hwndItem, GWLP_USERDATA);
    BtnTriplet col = colorsFor(c);
    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    bool hover   = GetPropW(dis->hwndItem, L"Hot") != nullptr;
    COLORREF bg = pressed ? col.pressed : (hover ? col.hover : col.base);

    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;

    HBRUSH b = CreateSolidBrush(bg);
    FillRect(dc, &rc, b);
    DeleteObject(b);

    HPEN pen = CreatePen(PS_SOLID, 1, RGB(173, 173, 173));
    HGDIOBJ op = SelectObject(dc, pen);
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, rc.left, rc.top, rc.right, rc.bottom);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(pen);

    int iconSize = S(16);
    int contentLeft = rc.left + S(3);
    HICON hi = (HICON)GetPropW(dis->hwndItem, L"Icon");
    if (hi) {
        int iy = rc.top + ((rc.bottom - rc.top) - iconSize) / 2;
        DrawIconEx(dc, rc.left + S(3), iy, hi, iconSize, iconSize, 0, nullptr, DI_NORMAL);
        contentLeft = rc.left + S(3) + iconSize + S(3);
    }

    wchar_t txt[128];
    GetWindowTextW(dis->hwndItem, txt, 128);
    SetBkMode(dc, TRANSPARENT);
    int lum = (int)(0.299 * GetRValue(bg) + 0.587 * GetGValue(bg) + 0.114 * GetBValue(bg));
    SetTextColor(dc, (lum > 150) ? RGB(20, 20, 20) : RGB(255, 255, 255));
    HGDIOBJ of = SelectObject(dc, g_fontBtn);
    RECT tr{ contentLeft, rc.top, rc.right - S(3), rc.bottom };
    // Centre the label horizontally in the remaining space (text fit is
    // measured by measureButton). Single-line + vertical centring.
    DrawTextW(dc, txt, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, of);
}

static void drawComboItem(LPDRAWITEMSTRUCT dis)
{
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    bool selected = (dis->itemState & ODS_SELECTED) != 0;
    COLORREF bg = selected ? RGB(204, 228, 247) : RGB(255, 255, 255);
    HBRUSH b = CreateSolidBrush(bg);
    FillRect(dc, &rc, b);
    DeleteObject(b);

    wchar_t txt[128] = {0};
    if (dis->itemID == (UINT)-1) {
        int sel = (int)SendMessageW(dis->hwndItem, CB_GETCURSEL, 0, 0);
        if (sel >= 0)
            SendMessageW(dis->hwndItem, CB_GETLBTEXT, (WPARAM)sel, (LPARAM)txt);
    } else {
        SendMessageW(dis->hwndItem, CB_GETLBTEXT, dis->itemID, (LPARAM)txt);
    }

    SetBkMode(dc, TRANSPARENT);
    // Dropdown text must be pure black AND boldface so it stays clearly visible.
    HGDIOBJ of = SelectObject(dc, g_fontBtn ? g_fontBtn : g_fontUI);
    SetTextColor(dc, RGB(0, 0, 0));
    RECT tr = rc;
    tr.left += S(4);
    DrawTextW(dc, txt, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SetTextColor(dc, RGB(0, 0, 0));
    SelectObject(dc, of);

    if (dis->itemState & ODS_FOCUS)
        DrawFocusRect(dc, &rc);
}

static void addTooltip(HWND parent, HWND ctrl, const std::wstring& text)
{
    if (!g_hTip || text.empty()) return;
    TTTOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = parent;
    ti.uId = (UINT_PTR)ctrl;
    ti.lpszText = (LPWSTR)text.c_str();
    SendMessageW(g_hTip, TTM_ADDTOOL, 0, (LPARAM)&ti);
}

// ---------------------------------------------------------------------------
// Viewer state
// ---------------------------------------------------------------------------
static std::wstring g_path;
static bool     g_hasImage = false;
static std::vector<std::wstring> g_dirFiles;
static int      g_dirIndex = -1;
static int      g_natW = 0, g_natH = 0;
static double   g_scale = 1.0;
static double   g_renderedScale = 1.0;
static double   g_offX = 0, g_offY = 0;
static Bitmap*  g_bmp = nullptr;
static int      g_bg = 0;            // 0 none, 1 white, 2 chequer
static bool     g_autoReload = true;
static bool     g_rendering = false;
static int      g_spinAngle = 0;
static long     g_latestGen = 0;

static bool     g_panning = false;
static POINT    g_panStart{};
static double   g_panOffX = 0, g_panOffY = 0;

static FILETIME  g_lastWrite{};
static ULONGLONG g_lastSize = 0;

static std::vector<std::wstring> g_undoBackups;

static RECT     g_view{};           // client rect below the toolbar
static Bitmap*  g_checker = nullptr;
static HWND     g_prevBtn = nullptr;
static HWND     g_nextBtn = nullptr;
static HWND     g_status = nullptr;
static HWND     g_rotateCombo = nullptr;
static HFONT     g_fontStatus = nullptr;
static wchar_t  g_statusText[128] = L"";
static bool     g_mouseInView = false;
static int      g_mouseStatusX = 0;
static int      g_mouseStatusY = 0;

static LRESULT CALLBACK rotateComboSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                            UINT_PTR, DWORD_PTR)
{
    if (msg == WM_KEYDOWN && wp == 'Z' &&
        (GetKeyState(VK_CONTROL) & 0x8000) &&
        g_hMain) {
        SendMessageW(g_hMain, WM_KEYDOWN, 'Z', 0);
        return 0;
    }
    if (msg == WM_CTLCOLORLISTBOX || msg == WM_CTLCOLOREDIT ||
        msg == WM_CTLCOLORSTATIC) {
        HDC hdc = (HDC)wp;
        SetTextColor(hdc, RGB(0, 0, 0));
        SetBkColor(hdc, RGB(255, 255, 255));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void refreshViewportArrows()
{
    if (g_prevBtn) RedrawWindow(g_prevBtn, nullptr, nullptr,
                                RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    if (g_nextBtn) RedrawWindow(g_nextBtn, nullptr, nullptr,
                                RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
}

static void invalidateView()
{
    InvalidateRect(g_hMain, &g_view, FALSE);
    refreshViewportArrows();
}

static bool statFile(const std::wstring& path, FILETIME& wt, ULONGLONG& size)
{
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return false;
    wt = fad.ftLastWriteTime;
    size = ((ULONGLONG)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
    return true;
}

static void startSpinner()
{
    if (!g_rendering) {
        g_rendering = true;
        SetTimer(g_hMain, TID_SPIN, 80, nullptr);
    }
}

static void stopSpinner()
{
    if (g_rendering) {
        g_rendering = false;
        KillTimer(g_hMain, TID_SPIN);
    }
}

static void doRender()
{
    if (!g_hasImage) return;
    double renderScale = g_scale;
    if (g_natW * renderScale > MAX_PIX) renderScale = (double)MAX_PIX / g_natW;
    if (g_natH * renderScale > MAX_PIX) renderScale = (double)MAX_PIX / g_natH;

    int pxW = (int)(g_natW * renderScale + 0.5);
    int pxH = (int)(g_natH * renderScale + 0.5);
    if (pxW < 1) pxW = 1;
    if (pxH < 1) pxH = 1;

    RenderReq req;
    req.path = g_path;
    req.pxW = pxW; req.pxH = pxH;
    req.scale = renderScale;
    req.gen = ++g_latestGen;
    req.useMagick = g_magickOk;

    startSpinner();
    postRequest(req);
}

static void scheduleRender()
{
    KillTimer(g_hMain, TID_RENDER);
    SetTimer(g_hMain, TID_RENDER, 120, nullptr);
}

// Computes the fit scale/offset, then either renders at once (used when a
// freshly opened image must appear already at the correct size) or after the
// usual short debounce (window resize, Fit button, wheel).
static void applyFit(bool renderNow)
{
    if (!g_hasImage) return;
    int vw = g_view.right - g_view.left;
    int vh = g_view.bottom - g_view.top;
    if (vw < 1 || vh < 1) return;
    double s = std::min((double)vw / g_natW, (double)vh / g_natH);
    if (s <= 0) s = 1.0;
    g_scale = clampd(s, MIN_SCALE, MAX_SCALE);
    double dw = g_natW * g_scale, dh = g_natH * g_scale;
    g_offX = g_view.left + (vw - dw) / 2.0;
    g_offY = g_view.top + (vh - dh) / 2.0;
    if (renderNow) doRender();
    else           scheduleRender();
    invalidateView();
}

static void fitView()
{
    applyFit(false);
}

static void actualSize()
{
    if (!g_hasImage) return;
    int vw = g_view.right - g_view.left;
    int vh = g_view.bottom - g_view.top;
    g_scale = 1.0;
    g_offX = g_view.left + (vw - g_natW) / 2.0;
    g_offY = g_view.top + (vh - g_natH) / 2.0;
    scheduleRender();
    invalidateView();
}

static void zoomCenter(double factor)
{
    if (!g_hasImage) return;
    double ns = clampd(g_scale * factor, MIN_SCALE, MAX_SCALE);
    g_scale = ns;
    int vw = g_view.right - g_view.left;
    int vh = g_view.bottom - g_view.top;
    double dw = g_natW * g_scale;
    double dh = g_natH * g_scale;
    g_offX = g_view.left + (vw - dw) / 2.0;
    g_offY = g_view.top + (vh - dh) / 2.0;
    scheduleRender();
    invalidateView();
}


static bool imageFileName(const std::wstring& path)
{
    std::wstring ext = lowerExt(path);
    return ext == L"svg" || ext == L"svgz" ||
           ext == L"png" || ext == L"jpg" || ext == L"jpeg" ||
           ext == L"bmp" || ext == L"gif" || ext == L"tiff" ||
           ext == L"tif" || ext == L"webp" ||
           ext == L"psd" || ext == L"tga" || ext == L"pcx" ||
           ext == L"miff" || ext == L"ppm" || ext == L"pgm" ||
           ext == L"pbm" || ext == L"pnm" || ext == L"dib";
}

static bool fullPathMatch(const std::wstring& a, const std::wstring& b)
{
    wchar_t aa[MAX_PATH] = {};
    wchar_t bb[MAX_PATH] = {};
    DWORD la = GetFullPathNameW(a.c_str(), MAX_PATH, aa, NULL);
    DWORD lb = GetFullPathNameW(b.c_str(), MAX_PATH, bb, NULL);
    if (!la || la >= MAX_PATH || !lb || lb >= MAX_PATH) return false;
    return _wcsicmp(aa, bb) == 0;
}

static void refreshDirectoryList(const std::wstring& activePath)
{
    g_dirFiles.clear();
    g_dirIndex = -1;
    if (activePath.empty()) return;

    wchar_t full[MAX_PATH] = {};
    if (!GetFullPathNameW(activePath.c_str(), MAX_PATH, full, NULL)) return;
    std::wstring active(full);
    size_t slash = active.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return;
    std::wstring dir = active.substr(0, slash);
    std::wstring pattern = dir;
    if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/')
        pattern += L'\\';
    pattern += L"*";

    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        if (!imageFileName(name)) continue;
        std::wstring path = dir;
        if (!path.empty() && path.back() != L'\\' && path.back() != L'/')
            path += L'\\';
        path += name;
        g_dirFiles.push_back(path);
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    std::sort(g_dirFiles.begin(), g_dirFiles.end(),
        [](const std::wstring& a, const std::wstring& b) {
            return _wcsicmp(a.c_str(), b.c_str()) < 0;
        });

    for (int i = 0; i < (int)g_dirFiles.size(); ++i) {
        if (fullPathMatch(g_dirFiles[i], active)) {
            g_dirIndex = i;
            break;
        }
    }
}
static void loadFile(const std::wstring& path, bool keepView);

static void previousImage()
{
    if (g_dirFiles.empty()) return;
    if (g_dirIndex < 0) g_dirIndex = 0;
    g_dirIndex = (g_dirIndex - 1 + (int)g_dirFiles.size())
                 % (int)g_dirFiles.size();
    loadFile(g_dirFiles[g_dirIndex], false);
}

static void nextImage()
{
    if (g_dirFiles.empty()) return;
    if (g_dirIndex < 0) g_dirIndex = 0;
    g_dirIndex = (g_dirIndex + 1) % (int)g_dirFiles.size();
    loadFile(g_dirFiles[g_dirIndex], false);
}

static void updateImageStatus()
{
    g_statusText[0] = L'\0';
    g_mouseInView = false;
    if (g_dirFiles.empty() || g_dirIndex < 0) {
        if (g_status) SetWindowTextW(g_status, L"");
        if (g_hMain) InvalidateRect(g_hMain, nullptr, FALSE);
        return;
    }
    std::wstring text = std::to_wstring(g_dirIndex + 1) + L"/" +
                        std::to_wstring(g_dirFiles.size());
    wcscpy_s(g_statusText, text.c_str());
    static HFONT s_statusFont = nullptr;
    if (!s_statusFont) {
        LOGFONTW lf{};
        lf.lfHeight = -MulDiv(14, GetDeviceCaps(GetDC(g_status), LOGPIXELSY), 72);
        lf.lfWeight = FW_BOLD;
        wcscpy(lf.lfFaceName, L"Segoe UI");
        s_statusFont = CreateFontIndirectW(&lf);
    }
    if (g_status)
        SendMessageW(g_status, WM_SETFONT, (WPARAM)s_statusFont, TRUE);
    if (g_status) SetWindowTextW(g_status, g_statusText);
    if (g_hMain) InvalidateRect(g_hMain, nullptr, FALSE);
}

static void updateStatusCoordinates(int mx, int my)
{
    if (!g_hasImage) {
        updateImageStatus();
        return;
    }
    if (g_scale <= 0.0) {
        updateImageStatus();
        return;
    }
    int ix = (int)((mx - g_offX) / g_scale + 0.5);
    int iy = (int)((my - g_offY) / g_scale + 0.5);
    if (ix < 0) ix = 0;
    if (iy < 0) iy = 0;
    if (ix > g_natW) ix = g_natW;
    if (iy > g_natH) iy = g_natH;
    wchar_t buf[128];
    swprintf(buf, 128, L"X: %d  Y: %d", ix, iy);
    if (!g_dirFiles.empty() && g_dirIndex >= 0) {
        wchar_t extra[128];
        swprintf(extra, 128, L"  —  %d/%d",
                 g_dirIndex + 1, (int)g_dirFiles.size());
        wcscat_s(buf, extra);
    }
    wcscpy_s(g_statusText, buf);
    g_mouseInView = true;
    g_mouseStatusX = ix;
    g_mouseStatusY = iy;
    if (g_status) SetWindowTextW(g_status, g_statusText);
    if (g_hMain) InvalidateRect(g_hMain, nullptr, FALSE);
}

struct ConfirmState {
    std::wstring title;
    std::wstring heading;
    std::wstring detail;
    bool confirmed;
};

static LRESULT CALLBACK ConfirmWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    ConfirmState* st =
        (ConfirmState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        auto* cs = (CREATESTRUCTW*)lp;
        st = (ConfirmState*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        BtnDef del{ 2201, L"Delete", BtnColor::Red, -1, L"" };
        BtnDef cancel{ 2202, L"Cancel", BtnColor::Blue, -1, L"" };
        createButton(hwnd, del);
        createButton(hwnd, cancel);
        return 0;
    }
    case WM_SIZE: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int bw = S(96), bh = S(32), margin = S(14);
        HWND bDel = GetDlgItem(hwnd, 2201);
        HWND bCancel = GetDlgItem(hwnd, 2202);
        if (bCancel)
            MoveWindow(bCancel, rc.right - margin - bw,
                        rc.bottom - margin - bh, bw, bh, TRUE);
        if (bDel)
            MoveWindow(bDel, rc.right - margin - bw * 2 - S(8),
                        rc.bottom - margin - bh, bw, bh, TRUE);
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);

        POINT tri[3] = {
            { S(36), S(24) }, { S(16), S(60) }, { S(56), S(60) }
        };
        HBRUSH yellow = CreateSolidBrush(RGB(255, 205, 40));
        HPEN edge = CreatePen(PS_SOLID, 1, RGB(190, 140, 0));
        HGDIOBJ oldBrush = SelectObject(dc, yellow);
        HGDIOBJ oldPen = SelectObject(dc, edge);
        Polygon(dc, tri, 3);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(yellow);
        DeleteObject(edge);

        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(20, 20, 20));
        HGDIOBJ oldFont = SelectObject(dc, g_fontArrow ? g_fontArrow : g_fontBtn);
        RECT mark{ S(16), S(28), S(56), S(62) };
        DrawTextW(dc, L"!", -1, &mark,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(dc, g_fontBtn);
        SetTextColor(dc, RGB(20, 20, 20));
        if (st) {
            RECT hr{ S(74), S(22), rc.right - S(18), S(50) };
            DrawTextW(dc, st->heading.c_str(), -1, &hr,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(dc, g_fontUI);
            RECT dr{ S(74), S(54), rc.right - S(18), rc.bottom - S(64) };
            DrawTextW(dc, st->detail.c_str(), -1, &dr,
                      DT_LEFT | DT_WORDBREAK);
        }
        SelectObject(dc, oldFont);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == 2201) {
            if (st) st->confirmed = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wp) == 2202 || LOWORD(wp) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DRAWITEM: {
        LPDRAWITEMSTRUCT dis = (LPDRAWITEMSTRUCT)lp;
        if (dis->CtlID == 2201 || dis->CtlID == 2202) {
            drawButton(dis);
            return TRUE;
        }
        break;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool showConfirmMyStyle(HWND owner, const std::wstring& title,
                                const std::wstring& heading,
                                const std::wstring& detail)
{
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ConfirmWndProc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"ImgViewerConfirmWnd";
        RegisterClassExW(&wc);
        registered = true;
    }
    ConfirmState st{ title, heading, detail, false };
    int w = S(470), h = S(200);
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    if (owner) {
        RECT rc;
        GetWindowRect(owner, &rc);
        x = rc.left + ((rc.right - rc.left) - w) / 2;
        y = rc.top + ((rc.bottom - rc.top) - h) / 2;
    }
    if (owner) EnableWindow(owner, FALSE);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME,
        L"ImgViewerConfirmWnd", title.c_str(),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, w, h, owner, nullptr, g_hInst, &st);
    if (!dlg) {
        if (owner) EnableWindow(owner, TRUE);
        return false;
    }
    MSG msg{};
    while (IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
    return st.confirmed;
}

struct InfoState {
    std::wstring title;
    std::wstring heading;
    std::wstring detail;
};

static LRESULT CALLBACK InfoWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    InfoState* st =
        (InfoState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        auto* cs = (CREATESTRUCTW*)lp;
        st = (InfoState*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        BtnDef ok{ 2203, L"OK", BtnColor::Blue, -1, L"" };
        createButton(hwnd, ok);
        return 0;
    }
    case WM_SIZE: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        int bw = S(96), bh = S(32), margin = S(14);
        HWND bOk = GetDlgItem(hwnd, 2203);
        if (bOk)
            MoveWindow(bOk, rc.right - margin - bw,
                       rc.bottom - margin - bh, bw, bh, TRUE);
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(dc, &rc, bg);
        DeleteObject(bg);

        int cx = S(36), cy = S(42), rad = S(22);
        HBRUSH blue = CreateSolidBrush(RGB(0, 120, 215));
        HPEN edge = CreatePen(PS_SOLID, 1, RGB(0, 100, 180));
        HGDIOBJ oldBrush = SelectObject(dc, blue);
        HGDIOBJ oldPen = SelectObject(dc, edge);
        Ellipse(dc, cx - rad, cy - rad, cx + rad, cy + rad);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(blue);
        DeleteObject(edge);

        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        HGDIOBJ oldFont = SelectObject(dc, g_fontArrow ? g_fontArrow : g_fontBtn);
        RECT mark{ cx - rad, cy - rad, cx + rad, cy + rad };
        DrawTextW(dc, L"i", -1, &mark,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(dc, g_fontBtn);
        SetTextColor(dc, RGB(20, 20, 20));
        if (st) {
            RECT hr{ S(74), S(22), rc.right - S(18), S(50) };
            DrawTextW(dc, st->heading.c_str(), -1, &hr,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            if (!st->detail.empty()) {
                SelectObject(dc, g_fontUI);
                RECT dr{ S(74), S(54), rc.right - S(18), rc.bottom - S(64) };
                DrawTextW(dc, st->detail.c_str(), -1, &dr,
                          DT_LEFT | DT_WORDBREAK);
            }
        }
        SelectObject(dc, oldFont);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == 2203 || LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DRAWITEM: {
        LPDRAWITEMSTRUCT dis = (LPDRAWITEMSTRUCT)lp;
        if (dis->CtlID == 2203) {
            drawButton(dis);
            return TRUE;
        }
        break;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void showInfoMyStyle(HWND owner, const std::wstring& title,
                            const std::wstring& heading,
                            const std::wstring& detail)
{
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = InfoWndProc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"ImgViewerInfoWnd";
        RegisterClassExW(&wc);
        registered = true;
    }
    InfoState st{ title, heading, detail };
    int w = S(470), h = S(160);
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    if (owner) {
        RECT rc;
        GetWindowRect(owner, &rc);
        x = rc.left + ((rc.right - rc.left) - w) / 2;
        y = rc.top + ((rc.bottom - rc.top) - h) / 2;
    }
    if (owner) EnableWindow(owner, FALSE);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME,
        L"ImgViewerInfoWnd", title.c_str(),
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, w, h, owner, nullptr, g_hInst, &st);
    if (!dlg) {
        if (owner) EnableWindow(owner, TRUE);
        return;
    }
    MSG msg{};
    while (IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
}

static void deleteCurrentImage()
{
    if (!g_hasImage || g_path.empty()) return;

    std::wstring name = PathFindFileNameW(g_path.c_str());
    std::wstring heading = L"Delete \"" + name + L"\"?";
    std::wstring detail = L"The file will be moved to the Windows Recycle Bin.";
    if (!showConfirmMyStyle(g_hMain, L"Img-Viewer \u2014 Delete",
                            heading, detail))
        return;

    std::wstring opPath = g_path;
    opPath.push_back(L'\0');
    opPath.push_back(L'\0');

    SHFILEOPSTRUCTW op{};
    op.hwnd = g_hMain;
    op.wFunc = FO_DELETE;
    op.pFrom = opPath.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;

    int rc = SHFileOperationW(&op);
    if (rc != 0 || op.fAnyOperationsAborted) {
        MessageBoxW(g_hMain, L"Could not move the file to the Recycle Bin.",
                    L"Img-Viewer", MB_ICONERROR | MB_OK);
        return;
    }

    int idx = g_dirIndex;
    if (idx < 0 || idx >= (int)g_dirFiles.size() ||
        !fullPathMatch(g_dirFiles[idx], g_path)) {
        idx = -1;
        for (int i = 0; i < (int)g_dirFiles.size(); ++i) {
            if (fullPathMatch(g_dirFiles[i], g_path)) {
                idx = i;
                break;
            }
        }
    }
    if (idx >= 0 && idx < (int)g_dirFiles.size())
        g_dirFiles.erase(g_dirFiles.begin() + idx);

    if (g_dirFiles.empty()) {
        delete g_bmp;
        g_bmp = nullptr;
        g_hasImage = false;
        g_path.clear();
        g_dirIndex = -1;
        g_natW = g_natH = 0;
        updateImageStatus();
        invalidateView();
        MessageBoxW(g_hMain, L"There are no more images in this folder.",
                    L"Img-Viewer", MB_ICONINFORMATION | MB_OK);
        return;
    }

    if (idx < 0 || idx >= (int)g_dirFiles.size())
        idx = 0;
    g_dirIndex = idx;
    loadFile(g_dirFiles[g_dirIndex], false);
}

#define IDC_PREVIOUS 1012
#define IDC_NEXT     1013

static int arrowSize()
{
    return S(34);
}

static void applyArrowRegion(HWND btn)
{
    if (!btn) return;
    SetWindowRgn(btn, nullptr, TRUE);
}

static void layoutViewportArrows()
{
    if (!g_prevBtn || !g_nextBtn) return;
    if (IsRectEmpty(&g_view)) return;
    int d = arrowSize();
    int top = g_view.top + ((g_view.bottom - g_view.top) - d) / 2;
    int pad = S(10);
    MoveWindow(g_prevBtn, g_view.left + pad, top, d, d, TRUE);
    MoveWindow(g_nextBtn, g_view.right - pad - d, top, d, d, TRUE);
    applyArrowRegion(g_prevBtn);
    applyArrowRegion(g_nextBtn);
}

static LRESULT CALLBACK ViewportArrowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                          UINT_PTR id, DWORD_PTR)
{
    if (msg == WM_ERASEBKGND)
        return 1;
    if (msg == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, ViewportArrowProc, id);
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void createViewportArrows(HWND hwnd)
{
    if (!hwnd || (g_prevBtn && g_nextBtn)) return;
    int d = arrowSize();
    if (!g_prevBtn) {
        g_prevBtn = CreateWindowExW(0, L"BUTTON", L"",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | BS_FLAT,
            0, 0, d, d, hwnd, (HMENU)(INT_PTR)IDC_PREVIOUS, g_hInst, nullptr);
    }
    if (!g_nextBtn) {
        g_nextBtn = CreateWindowExW(0, L"BUTTON", L"",
            WS_CHILD | WS_VISIBLE | BS_OWNERDRAW | BS_FLAT,
            0, 0, d, d, hwnd, (HMENU)(INT_PTR)IDC_NEXT, g_hInst, nullptr);
    }
    if (g_prevBtn) SetWindowSubclass(g_prevBtn, ViewportArrowProc, 1012, 0);
    if (g_nextBtn) SetWindowSubclass(g_nextBtn, ViewportArrowProc, 1013, 0);
    if (g_prevBtn) ShowWindow(g_prevBtn, SW_HIDE);
    if (g_nextBtn) ShowWindow(g_nextBtn, SW_HIDE);
    applyArrowRegion(g_prevBtn);
    applyArrowRegion(g_nextBtn);
    layoutViewportArrows();
}

// Owner-draw painter for the round previous/next viewport buttons.
static void drawViewportArrow(const DRAWITEMSTRUCT* dis)
{
    if (!dis) return;
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    // Transparent owner-draw: do not fill or draw a button background.
    SetBkMode(hdc, TRANSPARENT);

    bool pressed  = (dis->itemState & ODS_SELECTED) != 0;
    bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    bool isNext   = dis->CtlID == IDC_NEXT;

    COLORREF glyphColor = disabled
        ? RGB(160, 160, 160)
        : pressed ? RGB(120, 120, 120) : RGB(35, 35, 35);
    SetTextColor(hdc, glyphColor);

    int arrowHeight = -MulDiv(18, (int)g_dpi, 72);
    HFONT arrowFont = CreateFontW(arrowHeight, 0, 0, 0, FW_BOLD, 0, 0, 0,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI Symbol");
    HFONT oldFont = (HFONT)SelectObject(hdc, arrowFont);
    const wchar_t* glyph = isNext ? L"\u25B7" : L"\u25C1";
    SIZE glyphSize{};
    GetTextExtentPoint32W(hdc, glyph, 1, &glyphSize);
    int gx = rc.left + (w - glyphSize.cx) / 2;
    int gy = rc.top + (h - glyphSize.cy) / 2;
    TextOutW(hdc, gx, gy, glyph, 1);
    SelectObject(hdc, oldFont);
    DeleteObject(arrowFont);
}

static void clearUndoBackup()
{
    for (const std::wstring& backup : g_undoBackups) {
        if (!backup.empty()) DeleteFileW(backup.c_str());
    }
    g_undoBackups.clear();
}

static void loadFile(const std::wstring& path, bool keepView)
{
    if (!fileExists(path)) return;
    if (!g_path.empty() && !fullPathMatch(g_path, path))
        clearUndoBackup();
    g_path = path;
    refreshDirectoryList(path);
    int w, h;
    probeSize(path, w, h);
    g_natW = w; g_natH = h;
    g_hasImage = true;
    statFile(path, g_lastWrite, g_lastSize);
    updateImageStatus();

    wchar_t title[MAX_PATH + 32];
    wsprintfW(title, L"Img-Viewer — %s", PathFindFileNameW(path.c_str()));
    SetWindowTextW(g_hMain, title);

    if (keepView) {
        doRender();
    } else {
        // Drop the previous bitmap so nothing is drawn at the stale scale
        // while the new image is being rendered at its fit size.
        delete g_bmp;
        g_bmp = nullptr;
        applyFit(true);
    }
}

// ---------------------------------------------------------------------------
// Convert & save via ImageMagick
// ---------------------------------------------------------------------------
static std::wstring folderOf(const std::wstring& path);
static void saveLastFolder(const std::wstring& dir);
static void loadFilePickerSize(int& width, int& height);
static void saveFilePickerSize(int width, int height);

static void saveAs()
{
    if (!g_hasImage) return;
    if (!g_magickOk) {
        MessageBoxW(g_hMain,
            Ls(L"err_no_magick",
               L"Converting requires ImageMagick. Place a portable copy in a "
               L"\"magick\" folder next to Img-Viewer.exe (run add_magick.ps1).").c_str(),
            L"Img-Viewer", MB_ICONINFORMATION | MB_OK);
        return;
    }

    std::wstring base = PathFindFileNameW(g_path.c_str());
    std::wstring initialName = PathFindFileNameW(g_path.c_str());

    std::vector<NSBFilePickerFilter> filters = {
        { Ls(L"picker_filter_png", L"PNG Images"), L"*.png" },
        { Ls(L"picker_filter_jpeg", L"JPEG Images"), L"*.jpg;*.jpeg" },
        { Ls(L"picker_filter_webp", L"WebP Images"), L"*.webp" },
        { Ls(L"picker_filter_bmp", L"BMP Images"), L"*.bmp" },
        { Ls(L"picker_filter_gif", L"GIF Images"), L"*.gif" },
        { Ls(L"picker_filter_tiff", L"TIFF Images"), L"*.tiff;*.tif" },
        { Ls(L"picker_filter_all_files", L"All Files"), L"*.*" }
    };
    wchar_t selected[MAX_PATH] = {};
    wchar_t last[MAX_PATH] = {};
    std::wstring initialDir = folderOf(g_path);
    if (!initialDir.empty()) wcsncpy_s(last, MAX_PATH, initialDir.c_str(), _TRUNCATE);
    int pickerWidth = 1350, pickerHeight = 590;
    loadFilePickerSize(pickerWidth, pickerHeight);

    NSBFilePickerLabels labels = {};
    NSBFilePickerFillEnglishLabels(&labels);
    labels.saveAsTitle = Ls(L"saveas_title", L"Save As");
    labels.open = Ls(L"saveas_save", L"Save");
    labels.cancel = Ls(L"picker_cancel", L"Cancel");
    labels.fileName = Ls(L"saveas_filename", L"File name:");
    labels.folderColumn = Ls(L"picker_folders", L"Folders");
    labels.fileColumn = Ls(L"picker_name", L"Name");
    labels.sizeColumn = Ls(L"picker_size", L"Size");
    labels.dateColumn = Ls(L"picker_modified", L"Modified");
    labels.filterLabel = Ls(L"picker_filter", L"File type:");
    labels.addressLabel = Ls(L"picker_address", L"Address:");
    labels.overwriteExisting = Ls(L"saveas_prompt_overwrite", L"Prompt before overwriting");
    labels.changeSuffix = Ls(L"saveas_change_suffix", L"Change suffix to match selected type");
    labels.overwriteTitle = Ls(L"saveas_overwrite_title", L"Overwrite file?");
    labels.overwriteText = Ls(L"saveas_overwrite_text", L"The file already exists. Overwrite it?");
    labels.suffixTitle = Ls(L"saveas_suffix_title", L"Change file suffix?");
    labels.suffixText = Ls(L"saveas_suffix_text", L"The suffix will be changed to match the selected file type.");
    labels.yes = Ls(L"yes", L"Yes");
    labels.no = Ls(L"no", L"No");

    NSBFilePickerOptions opts = {};
    opts.owner = g_hMain;
    opts.selectFolder = FALSE;
    opts.saveAs = TRUE;
    opts.initialFolder = initialDir.empty() ? nullptr : initialDir.c_str();
    opts.lastFolder = last[0] ? last : nullptr;
    opts.initialFileName = initialName.c_str();
    opts.defaultExtension = L".png";
    opts.promptOverwrite = TRUE;
    opts.changeSuffix = TRUE;
    opts.selectedPath = selected;
    opts.selectedPathCch = MAX_PATH;
    opts.lastFolderOut = last;
    opts.lastFolderOutCch = MAX_PATH;
    opts.lastWidth = pickerWidth;
    opts.lastHeight = pickerHeight;
    opts.lastWidthOut = &pickerWidth;
    opts.lastHeightOut = &pickerHeight;
    opts.filters = filters.data();
    opts.filterCount = (DWORD)filters.size();
    opts.labels = labels;
    if (!NSBFilePickerOpen(&opts)) {
        saveFilePickerSize(pickerWidth, pickerHeight);
        return;
    }
    if (last[0]) saveLastFolder(last);
    saveFilePickerSize(pickerWidth, pickerHeight);

    std::wstring out = selected;
    std::wstring ext = lowerExt(out);
    bool opaque = (ext == L"jpg" || ext == L"jpeg" || ext == L"bmp");

    double scale = g_scale;
    if (g_natW * scale > MAX_PIX) scale = (double)MAX_PIX / g_natW;
    if (g_natH * scale > MAX_PIX) scale = (double)MAX_PIX / g_natH;
    int pxW = std::max(1, (int)(g_natW * scale + 0.5));
    int pxH = std::max(1, (int)(g_natH * scale + 0.5));
    int density = std::min(3000, std::max(1, (int)(96.0 * scale + 0.5)));

    std::wstring bgOpt = opaque ? L" -background white -flatten" : L" -background none";
    std::wstring cmd = quote(g_magick) +
        L" -density " + std::to_wstring(density) + bgOpt + L" " + quote(g_path) +
        L" -resize " + std::to_wstring(pxW) + L"x" + std::to_wstring(pxH) +
        L" " + quote(out);

    bool ok = runHidden(cmd);
    if (ok)
        MessageBoxW(g_hMain, (Ls(L"save_ok", L"Saved: ") + out).c_str(),
                    L"Img-Viewer", MB_ICONINFORMATION | MB_OK);
    else
        MessageBoxW(g_hMain, Ls(L"save_fail", L"Conversion failed.").c_str(),
                    L"Img-Viewer", MB_ICONERROR | MB_OK);
}

static void saveCurrent()
{
    if (!g_hasImage) return;
    std::wstring ext = lowerExt(g_path);
    if (!(ext == L"png" || ext == L"jpg" || ext == L"jpeg" || ext == L"bmp" ||
          ext == L"gif" || ext == L"tif" || ext == L"tiff" || ext == L"webp" ||
          ext == L"psd" || ext == L"tga" || ext == L"pcx" || ext == L"ppm" ||
          ext == L"pgm" || ext == L"pbm" || ext == L"pnm")) {
        saveAs();
        return;
    }
    if (!g_magickOk) {
        MessageBoxW(g_hMain,
            Ls(L"err_no_magick",
               L"Converting requires ImageMagick. Place a portable copy in a "
               L"magick folder next to Img-Viewer.exe (run add_magick.ps1).").c_str(),
            L"Img-Viewer", MB_ICONINFORMATION | MB_OK);
        return;
    }
    std::wstring tmp = g_path + L".imgviewer.save.tmp." + ext;
    DeleteFileW(tmp.c_str());
    double scale = g_scale;
    if (g_natW * scale > MAX_PIX) scale = (double)MAX_PIX / g_natW;
    if (g_natH * scale > MAX_PIX) scale = (double)MAX_PIX / g_natH;
    int pxW = std::max(1, (int)(g_natW * scale + 0.5));
    int pxH = std::max(1, (int)(g_natH * scale + 0.5));
    int density = std::min(3000, std::max(1, (int)(96.0 * scale + 0.5)));
    bool opaque = (ext == L"jpg" || ext == L"jpeg" || ext == L"bmp" ||
                   ext == L"tif" || ext == L"tiff" || ext == L"pcx" ||
                   ext == L"ppm" || ext == L"pgm" || ext == L"pbm" || ext == L"pnm");
    std::wstring bgOpt = opaque ? L" -background white -flatten" : L" -background none";
    std::wstring cmd = quote(g_magick) +
        L" -density " + std::to_wstring(density) + bgOpt + L" " + quote(g_path) +
        L" -resize " + std::to_wstring(pxW) + L"x" + std::to_wstring(pxH) +
        L" " + quote(tmp);
    if (runHidden(cmd) &&
        MoveFileExW(tmp.c_str(), g_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        statFile(g_path, g_lastWrite, g_lastSize);
        loadFile(g_path, true);
    } else {
        DeleteFileW(tmp.c_str());
        MessageBoxW(g_hMain, Ls(L"save_fail", L"Save failed.").c_str(),
                    L"Img-Viewer", MB_ICONERROR | MB_OK);
    }
}

struct PrintDialogState {
    bool print = false;
    bool landscape = false;
    bool fit = true;
    double marginCm = 1.0;
    int copies = 1;
    std::wstring printer;
    std::wstring paper = L"A4";
    double customWidthCm = 21.0;
    double customHeightCm = 29.7;
};

static std::wstring getDefaultPrinterName()
{
    DWORD chars = 0;
    GetDefaultPrinterW(nullptr, &chars);
    if (chars > 0) {
        std::wstring name(chars, L'\0');
        if (GetDefaultPrinterW(name.data(), &chars))
            return name.c_str();
    }
    return L"";
}

static std::vector<std::wstring> enumPrinterNames()
{
    std::vector<std::wstring> names;
    DWORD bytes = 0, count = 0;
    EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS,
                  nullptr, 2, nullptr, 0, &bytes, &count);
    if (bytes == 0) return names;
    std::vector<BYTE> buffer(bytes);
    if (!EnumPrintersW(PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS,
                       nullptr, 2, buffer.data(), bytes, &bytes, &count))
        return names;
    auto* info = (PRINTER_INFO_2W*)buffer.data();
    for (DWORD i = 0; i < count; ++i)
        if (info[i].pPrinterName)
            names.push_back(info[i].pPrinterName);
    return names;
}

static short paperSizeCode(const std::wstring& name)
{
    if (name == L"Letter") return DMPAPER_LETTER;
    if (name == L"Legal") return DMPAPER_LEGAL;
    if (name == L"A3") return DMPAPER_A3;
    if (name == L"A5") return DMPAPER_A5;
    if (name == L"B5") return DMPAPER_B5;
    if (name == L"4 x 6 in") return DMPAPER_CSHEET;
    if (name == L"10 x 15 cm") return DMPAPER_ENV_10;
    return DMPAPER_A4;
}

static void paperDimensions(const PrintDialogState& st,
                            double& widthCm, double& heightCm)
{
    if (st.paper == L"Letter") { widthCm = 21.59; heightCm = 27.94; }
    else if (st.paper == L"Legal") { widthCm = 21.59; heightCm = 35.56; }
    else if (st.paper == L"A3") { widthCm = 29.7; heightCm = 42.0; }
    else if (st.paper == L"A5") { widthCm = 14.8; heightCm = 21.0; }
    else if (st.paper == L"B5") { widthCm = 17.6; heightCm = 25.0; }
    else if (st.paper == L"4 x 6 in") { widthCm = 10.16; heightCm = 15.24; }
    else if (st.paper == L"10 x 15 cm") { widthCm = 10.0; heightCm = 15.0; }
    else if (st.paper == L"Custom") {
        widthCm = st.customWidthCm;
        heightCm = st.customHeightCm;
    } else { widthCm = 21.0; heightCm = 29.7; }
}

static double readDoubleEdit(HWND hwnd, int id)
{
    wchar_t buf[64]{};
    GetDlgItemTextW(hwnd, id, buf, 64);
    wchar_t* end = nullptr;
    double value = wcstod(buf, &end);
    return end && end != buf ? value : 0.0;
}

static int readIntEdit(HWND hwnd, int id)
{
    wchar_t buf[64]{};
    GetDlgItemTextW(hwnd, id, buf, 64);
    int value = _wtoi(buf);
    return value > 0 ? value : 1;
}

static std::wstring printIniPath()
{
    wchar_t appData[MAX_PATH]{};
    DWORD chars = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (chars == 0 || chars >= MAX_PATH) return L"";
    std::wstring dir = std::wstring(appData) + L"\\Img-Viewer";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\Img-Viewer.ini";
}

static void loadMainWindowGeometry(int& x, int& y, int& width, int& height,
                                   bool& maximized)
{
    HMONITOR monitor = MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi))
        monitor = nullptr;

    int workLeft = monitor ? mi.rcWork.left : 0;
    int workTop = monitor ? mi.rcWork.top : 0;
    int workWidth = monitor ? mi.rcWork.right - mi.rcWork.left
                            : GetSystemMetrics(SM_CXSCREEN);
    int workHeight = monitor ? mi.rcWork.bottom - mi.rcWork.top
                             : GetSystemMetrics(SM_CYSCREEN);

    width = workWidth * 80 / 100;
    height = workHeight * 75 / 100;
    x = workLeft + (workWidth - width) / 2;
    y = workTop + (workHeight - height) / 2;
    maximized = false;

    std::wstring ini = printIniPath();
    if (ini.empty()) return;

    int savedWidth = GetPrivateProfileIntW(L"Window", L"Width", 0, ini.c_str());
    int savedHeight = GetPrivateProfileIntW(L"Window", L"Height", 0, ini.c_str());
    if (savedWidth < 200 || savedHeight < 240) return;

    int savedX = GetPrivateProfileIntW(L"Window", L"X", x, ini.c_str());
    int savedY = GetPrivateProfileIntW(L"Window", L"Y", y, ini.c_str());
    maximized = GetPrivateProfileIntW(L"Window", L"Maximized", 0, ini.c_str()) != 0;

    width = savedWidth;
    height = savedHeight;
    x = savedX;
    y = savedY;

    if (monitor) {
        x = std::max(workLeft, std::min(x, (int)mi.rcWork.right - width));
        y = std::max(workTop, std::min(y, (int)mi.rcWork.bottom - height));
    }
}

static void saveMainWindowGeometry(HWND hwnd)
{
    if (!hwnd) return;
    std::wstring ini = printIniPath();
    if (ini.empty()) return;

    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd, &wp)) return;

    RECT rc = wp.rcNormalPosition;
    wchar_t buf[32]{};

    swprintf_s(buf, L"%d", rc.left);
    WritePrivateProfileStringW(L"Window", L"X", buf, ini.c_str());
    swprintf_s(buf, L"%d", rc.top);
    WritePrivateProfileStringW(L"Window", L"Y", buf, ini.c_str());
    swprintf_s(buf, L"%d", rc.right - rc.left);
    WritePrivateProfileStringW(L"Window", L"Width", buf, ini.c_str());
    swprintf_s(buf, L"%d", rc.bottom - rc.top);
    WritePrivateProfileStringW(L"Window", L"Height", buf, ini.c_str());
    WritePrivateProfileStringW(L"Window", L"Maximized",
                               wp.showCmd == SW_SHOWMAXIMIZED ? L"1" : L"0",
                               ini.c_str());
}

// ---------------------------------------------------------------------------
// Last-used folder persistence (written immediately on every folder change,
// so the setting survives a crash or power loss).
// ---------------------------------------------------------------------------
static std::wstring folderOf(const std::wstring& path)
{
    wchar_t buf[MAX_PATH]{};
    wcsncpy(buf, path.c_str(), MAX_PATH - 1);
    PathRemoveFileSpecW(buf);
    return buf;
}

static void loadLastFolder(std::wstring& dir)
{
    std::wstring ini = printIniPath();
    if (ini.empty()) return;
    wchar_t buf[MAX_PATH]{};
    if (GetPrivateProfileStringW(L"Folders", L"LastDir", L"",
                                 buf, MAX_PATH, ini.c_str()) > 0)
        dir = buf;
}

static void saveLastFolder(const std::wstring& dir)
{
    if (dir.empty()) return;
    std::wstring ini = printIniPath();
    if (ini.empty()) return;
    WritePrivateProfileStringW(L"Folders", L"LastDir", dir.c_str(), ini.c_str());
}

static void loadFilePickerSize(int& width, int& height)
{
    width = 675;
    height = 590;
    std::wstring ini = printIniPath();
    if (ini.empty()) return;
    int w = GetPrivateProfileIntW(L"Folders", L"PickerWidth", 0, ini.c_str());
    int h = GetPrivateProfileIntW(L"Folders", L"PickerHeight", 0, ini.c_str());
    if (w >= 700) width = w;
    if (h >= 500) height = h;
}

static void saveFilePickerSize(int width, int height)
{
    std::wstring ini = printIniPath();
    if (ini.empty()) return;
    wchar_t buf[32];
    swprintf_s(buf, L"%d", width);
    WritePrivateProfileStringW(L"Folders", L"PickerWidth", buf, ini.c_str());
    swprintf_s(buf, L"%d", height);
    WritePrivateProfileStringW(L"Folders", L"PickerHeight", buf, ini.c_str());
}

static void loadPrintSettings(PrintDialogState& st)
{
    std::wstring ini = printIniPath();
    if (ini.empty()) return;
    wchar_t buf[512]{};
    if (GetPrivateProfileStringW(L"Print", L"Printer", L"",
                                 buf, 512, ini.c_str()) > 0)
        st.printer = buf;
    st.landscape =
        GetPrivateProfileIntW(L"Print", L"Landscape", 0, ini.c_str()) != 0;
    st.fit =
        GetPrivateProfileIntW(L"Print", L"FitToPage", 1, ini.c_str()) != 0;
    st.marginCm = (double)GetPrivateProfileIntW(
                      L"Print", L"MarginTenths", 10, ini.c_str()) / 10.0;
    st.copies = GetPrivateProfileIntW(L"Print", L"Copies", 1, ini.c_str());
    if (st.copies < 1) st.copies = 1;
    if (GetPrivateProfileStringW(L"Print", L"Paper", L"A4",
                                 buf, 512, ini.c_str()) > 0)
        st.paper = buf;
    st.customWidthCm = (double)GetPrivateProfileIntW(
                           L"Print", L"CustomWidthTenths", 210, ini.c_str()) / 10.0;
    st.customHeightCm = (double)GetPrivateProfileIntW(
                            L"Print", L"CustomHeightTenths", 297, ini.c_str()) / 10.0;
}

static void savePrintSettings(const PrintDialogState& st)
{
    std::wstring ini = printIniPath();
    if (ini.empty()) return;
    WritePrivateProfileStringW(L"Print", L"Printer", st.printer.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Print", L"Landscape",
        st.landscape ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"Print", L"FitToPage",
        st.fit ? L"1" : L"0", ini.c_str());
    wchar_t buf[32]{};
    swprintf_s(buf, L"%d", (int)(clampd(st.marginCm, 0.0, 5.0) * 10.0 + 0.5));
    WritePrivateProfileStringW(L"Print", L"MarginTenths", buf, ini.c_str());
    swprintf_s(buf, L"%d", st.copies);
    WritePrivateProfileStringW(L"Print", L"Copies", buf, ini.c_str());
    WritePrivateProfileStringW(L"Print", L"Paper", st.paper.c_str(), ini.c_str());
    swprintf_s(buf, L"%d", (int)(st.customWidthCm * 10.0 + 0.5));
    WritePrivateProfileStringW(L"Print", L"CustomWidthTenths", buf, ini.c_str());
    swprintf_s(buf, L"%d", (int)(st.customHeightCm * 10.0 + 0.5));
    WritePrivateProfileStringW(L"Print", L"CustomHeightTenths", buf, ini.c_str());
}

static LRESULT CALLBACK PrintDialogWndProc(HWND hwnd, UINT msg,
                                           WPARAM wp, LPARAM lp)
{
    PrintDialogState* st =
        (PrintDialogState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_CREATE: {
        auto* cs = (CREATESTRUCTW*)lp;
        st = (PrintDialogState*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int leftW = S(380);

        CreateWindowExW(0, L"STATIC", L"Printer:",
            WS_CHILD | WS_VISIBLE,
            S(16), S(16), leftW - S(32), S(20),
            hwnd, nullptr, g_hInst, nullptr);
        HWND hPrinterLabel = GetWindow(hwnd, GW_CHILD);
        if (hPrinterLabel)
            SendMessageW(hPrinterLabel, WM_SETFONT,
                         (WPARAM)g_fontPrintLabel, TRUE);
        HWND printer = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            S(16), S(38), leftW - S(32), S(140),
            hwnd, (HMENU)(UINT_PTR)2101, g_hInst, nullptr);
        SendMessageW(printer, WM_SETFONT, (WPARAM)g_fontUI, TRUE);

        for (const std::wstring& name : enumPrinterNames())
            SendMessageW(printer, CB_ADDSTRING, 0, (LPARAM)name.c_str());
        int printerIndex = -1;
        if (!st->printer.empty())
            printerIndex = (int)SendMessageW(printer, CB_FINDSTRINGEXACT,
                                             -1, (LPARAM)st->printer.c_str());
        if (printerIndex < 0)
            printerIndex = (int)SendMessageW(printer, CB_FINDSTRINGEXACT,
                                             -1, (LPARAM)getDefaultPrinterName().c_str());
        if (printerIndex >= 0)
            SendMessageW(printer, CB_SETCURSEL, printerIndex, 0);

        HWND paperLabel = CreateWindowExW(0, L"STATIC", L"Paper size:",
            WS_CHILD | WS_VISIBLE,
            S(16), S(72), S(120), S(20),
            hwnd, nullptr, g_hInst, nullptr);
        SendMessageW(paperLabel, WM_SETFONT,
                     (WPARAM)g_fontPrintLabel, TRUE);
        HWND paper = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
            S(16), S(94), S(180), S(140),
            hwnd, (HMENU)(UINT_PTR)2110, g_hInst, nullptr);
        const wchar_t* paperNames[] = {
            L"A4", L"Letter", L"Legal", L"A3", L"A5", L"B5",
            L"10 x 15 cm", L"4 x 6 in", L"Custom"
        };
        for (const wchar_t* name : paperNames)
            SendMessageW(paper, CB_ADDSTRING, 0, (LPARAM)name);
        int paperIndex = (int)SendMessageW(paper, CB_FINDSTRINGEXACT,
                                           -1, (LPARAM)st->paper.c_str());
        if (paperIndex < 0) paperIndex = 0;
        SendMessageW(paper, CB_SETCURSEL, paperIndex, 0);
        SendMessageW(paper, WM_SETFONT, (WPARAM)g_fontUI, TRUE);

        HWND customWidthLabel = CreateWindowExW(0, L"STATIC", L"W cm:",
            WS_CHILD | WS_VISIBLE,
            S(208), S(72), S(55), S(20),
            hwnd, nullptr, g_hInst, nullptr);
        HWND customWidth = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"21.0",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            S(208), S(94), S(62), S(24),
            hwnd, (HMENU)(UINT_PTR)2111, g_hInst, nullptr);
        HWND customHeightLabel = CreateWindowExW(0, L"STATIC", L"H cm:",
            WS_CHILD | WS_VISIBLE,
            S(282), S(72), S(55), S(20),
            hwnd, nullptr, g_hInst, nullptr);
        HWND customHeight = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"29.7",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            S(282), S(94), S(62), S(24),
            hwnd, (HMENU)(UINT_PTR)2112, g_hInst, nullptr);
        wchar_t customText[32]{};
        swprintf_s(customText, L"%.1f", st->customWidthCm);
        SetWindowTextW(customWidth, customText);
        swprintf_s(customText, L"%.1f", st->customHeightCm);
        SetWindowTextW(customHeight, customText);
        bool custom = st->paper == L"Custom";
        ShowWindow(customWidthLabel, custom ? SW_SHOW : SW_HIDE);
        ShowWindow(customWidth, custom ? SW_SHOW : SW_HIDE);
        ShowWindow(customHeightLabel, custom ? SW_SHOW : SW_HIDE);
        ShowWindow(customHeight, custom ? SW_SHOW : SW_HIDE);
        SendMessageW(customWidth, WM_SETFONT, (WPARAM)g_fontUI, TRUE);
        SendMessageW(customHeight, WM_SETFONT, (WPARAM)g_fontUI, TRUE);

        HWND orientationLabel = CreateWindowExW(0, L"BUTTON", L"Orientation",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            S(16), S(128), leftW - S(32), S(58),
            hwnd, nullptr, g_hInst, nullptr);
        if (orientationLabel)
            SendMessageW(orientationLabel, WM_SETFONT,
                         (WPARAM)g_fontPrintLabel, TRUE);
        HWND portrait = CreateWindowExW(0, L"BUTTON", L"Portrait",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
            S(30), S(150), S(110), S(24),
            hwnd, (HMENU)(UINT_PTR)2102, g_hInst, nullptr);
        HWND landscape = CreateWindowExW(0, L"BUTTON", L"Landscape",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
            S(155), S(150), S(130), S(24),
            hwnd, (HMENU)(UINT_PTR)2103, g_hInst, nullptr);
        SendMessageW(portrait, BM_SETCHECK, st->landscape ? BST_UNCHECKED : BST_CHECKED, 0);
        SendMessageW(landscape, BM_SETCHECK, st->landscape ? BST_CHECKED : BST_UNCHECKED, 0);

        HWND printSizeLabel = CreateWindowExW(0, L"BUTTON", L"Print size",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            S(16), S(196), leftW - S(32), S(58),
            hwnd, nullptr, g_hInst, nullptr);
        if (printSizeLabel)
            SendMessageW(printSizeLabel, WM_SETFONT,
                         (WPARAM)g_fontPrintLabel, TRUE);
        HWND original = CreateWindowExW(0, L"BUTTON", L"Original size",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
            S(30), S(218), S(130), S(24),
            hwnd, (HMENU)(UINT_PTR)2104, g_hInst, nullptr);
        HWND fit = CreateWindowExW(0, L"BUTTON", L"Fit to page",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
            S(155), S(218), S(130), S(24),
            hwnd, (HMENU)(UINT_PTR)2105, g_hInst, nullptr);
        SendMessageW(original, BM_SETCHECK, st->fit ? BST_UNCHECKED : BST_CHECKED, 0);
        SendMessageW(fit, BM_SETCHECK, st->fit ? BST_CHECKED : BST_UNCHECKED, 0);

        HWND marginLabel = CreateWindowExW(0, L"STATIC", L"Margin (cm):",
            WS_CHILD | WS_VISIBLE,
            S(16), S(266), S(120), S(20),
            hwnd, nullptr, g_hInst, nullptr);
        if (marginLabel)
            SendMessageW(marginLabel, WM_SETFONT,
                         (WPARAM)g_fontPrintLabel, TRUE);
        HWND margin = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"1.0",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            S(138), S(262), S(70), S(24),
            hwnd, (HMENU)(UINT_PTR)2106, g_hInst, nullptr);
        wchar_t marginText[32]{};
        swprintf_s(marginText, L"%.1f", st->marginCm);
        SetWindowTextW(margin, marginText);

        HWND copiesLabel = CreateWindowExW(0, L"STATIC", L"Copies:",
            WS_CHILD | WS_VISIBLE,
            S(16), S(302), S(120), S(20),
            hwnd, nullptr, g_hInst, nullptr);
        if (copiesLabel)
            SendMessageW(copiesLabel, WM_SETFONT,
                         (WPARAM)g_fontPrintLabel, TRUE);
        HWND copies = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"1",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            S(138), S(298), S(70), S(24),
            hwnd, (HMENU)(UINT_PTR)2107, g_hInst, nullptr);

        CreateWindowExW(0, L"BUTTON", L"Printer setup",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            S(16), S(334), S(140), S(32),
            hwnd, (HMENU)(UINT_PTR)2108, g_hInst, nullptr);

        HWND print = CreateWindowExW(0, L"BUTTON", L"Print",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            leftW - S(170), S(390), S(70), S(34),
            hwnd, (HMENU)(UINT_PTR)2109, g_hInst, nullptr);
        HWND cancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            leftW - S(90), S(390), S(74), S(34),
            hwnd, (HMENU)(UINT_PTR)IDCANCEL, g_hInst, nullptr);
        SendMessageW(printer, WM_SETFONT, (WPARAM)g_fontUI, TRUE);
        SendMessageW(portrait, WM_SETFONT, (WPARAM)g_fontPrintLabel, TRUE);
        SendMessageW(landscape, WM_SETFONT, (WPARAM)g_fontPrintLabel, TRUE);
        SendMessageW(original, WM_SETFONT, (WPARAM)g_fontPrintLabel, TRUE);
        SendMessageW(fit, WM_SETFONT, (WPARAM)g_fontPrintLabel, TRUE);
        SendMessageW(margin, WM_SETFONT, (WPARAM)g_fontUI, TRUE);
        SendMessageW(copies, WM_SETFONT, (WPARAM)g_fontUI, TRUE);
        SendMessageW(print, WM_SETFONT, (WPARAM)g_fontUI, TRUE);
        SendMessageW(cancel, WM_SETFONT, (WPARAM)g_fontUI, TRUE);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int leftW = S(380);
        HBRUSH leftBg = CreateSolidBrush(RGB(245, 245, 245));
        RECT left{ 0, 0, leftW, rc.bottom };
        FillRect(hdc, &left, leftBg);
        DeleteObject(leftBg);

        int previewW = rc.right - leftW;
        HBRUSH bg = CreateSolidBrush(RGB(220, 220, 220));
        RECT previewBg{ leftW, 0, rc.right, rc.bottom };
        FillRect(hdc, &previewBg, bg);
        DeleteObject(bg);

        double paperW = 21.0, paperH = 29.7;
        paperDimensions(*st, paperW, paperH);
        if (st->landscape) std::swap(paperW, paperH);
        int pw = S(330);
        int ph = (int)(pw * paperH / paperW + 0.5);
        if (ph > S(350)) {
            ph = S(350);
            pw = (int)(ph * paperW / paperH + 0.5);
        }
        int px = leftW + (previewW - pw) / 2;
        int py = S(30);
        RECT page{ px, py, px + pw, py + ph };
        HBRUSH paper = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(hdc, &page, paper);
        DeleteObject(paper);
        FrameRect(hdc, &page, (HBRUSH)GetStockObject(GRAY_BRUSH));

        if (st && g_bmp && g_natW > 0 && g_natH > 0) {
            double margin = clampd(st->marginCm, 0.0, 5.0);
            int marginPx = (int)(margin / 2.54 * pw / 8.5 + 0.5);
            int availW = pw - marginPx * 2;
            int availH = ph - marginPx * 2;
            int dxW = availW, dxH = availH;
            if (st->fit) {
                double fit = std::min((double)availW / g_natW,
                                      (double)availH / g_natH);
                dxW = std::max(1, (int)(g_natW * fit + 0.5));
                dxH = std::max(1, (int)(g_natH * fit + 0.5));
            } else {
                dxW = g_natW;
                dxH = g_natH;
                if (dxW > availW || dxH > availH) {
                    double fit = std::min((double)availW / dxW,
                                          (double)availH / dxH);
                    dxW = std::max(1, (int)(dxW * fit + 0.5));
                    dxH = std::max(1, (int)(dxH * fit + 0.5));
                }
            }
            Graphics g(hdc);
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            g.DrawImage(g_bmp, px + (pw - dxW) / 2,
                        py + (ph - dxH) / 2, dxW, dxH);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == 2110 && HIWORD(wp) == CBN_SELCHANGE) {
            HWND combo = GetDlgItem(hwnd, 2110);
            int index = (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
            wchar_t name[128]{};
            if (SendMessageW(combo, CB_GETLBTEXT, index, (LPARAM)name) != CB_ERR)
                st->paper = name;
            bool custom = st->paper == L"Custom";
            ShowWindow(GetDlgItem(hwnd, 2111), custom ? SW_SHOW : SW_HIDE);
            ShowWindow(GetDlgItem(hwnd, 2112), custom ? SW_SHOW : SW_HIDE);
            HWND label1 = FindWindowExW(hwnd, nullptr, L"STATIC", L"W cm:");
            HWND label2 = FindWindowExW(hwnd, nullptr, L"STATIC", L"H cm:");
            if (label1) ShowWindow(label1, custom ? SW_SHOW : SW_HIDE);
            if (label2) ShowWindow(label2, custom ? SW_SHOW : SW_HIDE);
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        if (LOWORD(wp) == 2111)
            st->customWidthCm = clampd(readDoubleEdit(hwnd, 2111), 1.0, 100.0);
        if (LOWORD(wp) == 2112)
            st->customHeightCm = clampd(readDoubleEdit(hwnd, 2112), 1.0, 100.0);
        if (LOWORD(wp) == 2111 || LOWORD(wp) == 2112)
            InvalidateRect(hwnd, nullptr, TRUE);
        if (LOWORD(wp) == 2102 || LOWORD(wp) == 2103 ||
            LOWORD(wp) == 2104 || LOWORD(wp) == 2105 ||
            LOWORD(wp) == 2106 || LOWORD(wp) == 2107) {
            if (LOWORD(wp) == 2102) st->landscape = false;
            if (LOWORD(wp) == 2103) st->landscape = true;
            if (LOWORD(wp) == 2104) st->fit = false;
            if (LOWORD(wp) == 2105) st->fit = true;
            if (LOWORD(wp) == 2106) st->marginCm = clampd(readDoubleEdit(hwnd, 2106), 0.0, 5.0);
            if (LOWORD(wp) == 2107) st->copies = readIntEdit(hwnd, 2107);
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        if (LOWORD(wp) == 2101 && HIWORD(wp) == CBN_SELCHANGE) {
            HWND combo = GetDlgItem(hwnd, 2101);
            int index = (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
            wchar_t name[512]{};
            if (SendMessageW(combo, CB_GETLBTEXT, index, (LPARAM)name) != CB_ERR)
                st->printer = name;
        }
        if (LOWORD(wp) == 2108) {
            PRINTDLGW pd{};
            pd.lStructSize = sizeof(pd);
            pd.hwndOwner = hwnd;
            pd.Flags = PD_PRINTSETUP;
            PrintDlgW(&pd);
            if (pd.hDevNames) GlobalFree(pd.hDevNames);
            if (pd.hDevMode) GlobalFree(pd.hDevMode);
            if (pd.hDC) DeleteDC(pd.hDC);
            HWND combo = GetDlgItem(hwnd, 2101);
            if (combo) {
                std::wstring defName = getDefaultPrinterName();
                if (!defName.empty()) {
                    int count = (int)SendMessageW(combo, CB_GETCOUNT, 0, 0);
                    for (int i = 0; i < count; ++i) {
                        wchar_t name[512]{};
                        if (SendMessageW(combo, CB_GETLBTEXT, i, (LPARAM)name) != CB_ERR &&
                            defName == name) {
                            SendMessageW(combo, CB_SETCURSEL, i, 0);
                            st->printer = name;
                            break;
                        }
                    }
                }
            }
        }
        if (LOWORD(wp) == 2109) {
            HWND combo = GetDlgItem(hwnd, 2101);
            int index = (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
            wchar_t name[512]{};
            if (SendMessageW(combo, CB_GETLBTEXT, index, (LPARAM)name) != CB_ERR)
                st->printer = name;
            HWND paperCombo = GetDlgItem(hwnd, 2110);
            index = (int)SendMessageW(paperCombo, CB_GETCURSEL, 0, 0);
            wchar_t paperName[128]{};
            if (SendMessageW(paperCombo, CB_GETLBTEXT, index, (LPARAM)paperName) != CB_ERR)
                st->paper = paperName;
            st->marginCm = clampd(readDoubleEdit(hwnd, 2106), 0.0, 5.0);
            st->copies = readIntEdit(hwnd, 2107);
            st->customWidthCm = clampd(readDoubleEdit(hwnd, 2111), 1.0, 100.0);
            st->customHeightCm = clampd(readDoubleEdit(hwnd, 2112), 1.0, 100.0);
            savePrintSettings(*st);
            st->print = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            st->print = false;
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    case WM_CLOSE:
        st->print = false;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool showPrintDialog(PrintDialogState& st)
{
    HINSTANCE hi = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = PrintDialogWndProc;
    wc.hInstance = hi;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ImgViewerPrintDialog";
    if (!GetClassInfoW(hi, wc.lpszClassName, &wc))
        RegisterClassW(&wc);

    RECT pr{};
    GetWindowRect(g_hMain, &pr);
    RECT wr{ 0, 0, S(900), S(470) };
    AdjustWindowRectEx(&wr, WS_OVERLAPPEDWINDOW, TRUE, 0);
    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;
    int x = pr.left + ((pr.right - pr.left) - winW) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - winH) / 2;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR mon = MonitorFromRect(&pr, MONITOR_DEFAULTTONEAREST);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        x = std::max((int)mi.rcWork.left,
                     std::min(x, (int)(mi.rcWork.right - winW)));
        y = std::max((int)mi.rcWork.top,
                     std::min(y, (int)(mi.rcWork.bottom - winH)));
    }
    HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME,
        wc.lpszClassName, L"Print",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, winW, winH, g_hMain, nullptr, hi, &st);
    if (!hwnd) return false;

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    EnableWindow(g_hMain, FALSE);
    SetForegroundWindow(hwnd);
    MSG msg{};
    while (IsWindow(hwnd) && GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g_hMain, TRUE);
    SetForegroundWindow(g_hMain);
    return st.print;
}

static void printCurrentImage()
{
    if (!g_hasImage) {
        showInfoMyStyle(g_hMain, L"Img-Viewer",
                        L"No image is currently open.", L"");
        return;
    }

    PrintDialogState st{};
    st.printer = getDefaultPrinterName();
    loadPrintSettings(st);
    if (st.printer.empty())
        st.printer = getDefaultPrinterName();
    if (!showPrintDialog(st) || st.printer.empty())
        return;

    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    dm.dmFields = DM_ORIENTATION | DM_COPIES | DM_PAPERSIZE;
    dm.dmOrientation = st.landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT;
    dm.dmCopies = (short)std::max(1, st.copies);
    dm.dmPaperSize = paperSizeCode(st.paper);
    if (st.paper == L"Custom" ||
        st.paper == L"10 x 15 cm" ||
        st.paper == L"4 x 6 in") {
        double paperW = 21.0, paperH = 29.7;
        paperDimensions(st, paperW, paperH);
        if (st.landscape) std::swap(paperW, paperH);
        dm.dmFields |= DM_PAPERWIDTH | DM_PAPERLENGTH;
        dm.dmPaperSize = DMPAPER_USER;
        dm.dmPaperWidth = (short)std::max(1.0, paperW * 10.0);
        dm.dmPaperLength = (short)std::max(1.0, paperH * 10.0);
    }

    HDC hdcPrint = CreateDCW(L"WINSPOOL", st.printer.c_str(), nullptr, &dm);
    if (!hdcPrint)
        hdcPrint = CreateDCW(L"WINSPOOL", nullptr, nullptr, nullptr);
    if (!hdcPrint) return;

    int physicalW = GetDeviceCaps(hdcPrint, PHYSICALWIDTH);
    int physicalH = GetDeviceCaps(hdcPrint, PHYSICALHEIGHT);
    int printerW = GetDeviceCaps(hdcPrint, HORZRES);
    int printerH = GetDeviceCaps(hdcPrint, VERTRES);
    int dpiX = GetDeviceCaps(hdcPrint, LOGPIXELSX);
    int dpiY = GetDeviceCaps(hdcPrint, LOGPIXELSY);
    int marginX = (int)(st.marginCm / 2.54 * dpiX + 0.5);
    int marginY = (int)(st.marginCm / 2.54 * dpiY + 0.5);
    int offsetX = (physicalW > printerW) ? (physicalW - printerW) / 2 : 0;
    int offsetY = (physicalH > printerH) ? (physicalH - printerH) / 2 : 0;
    int availW = std::max(1, printerW - marginX * 2);
    int availH = std::max(1, printerH - marginY * 2);

    int pxW, pxH;
    if (st.fit) {
        double fit = std::min((double)availW / g_natW,
                              (double)availH / g_natH);
        pxW = std::max(1, (int)(g_natW * fit + 0.5));
        pxH = std::max(1, (int)(g_natH * fit + 0.5));
    } else {
        pxW = std::max(1, (int)(g_natW * dpiX / 96.0 + 0.5));
        pxH = std::max(1, (int)(g_natH * dpiY / 96.0 + 0.5));
        if (pxW > availW || pxH > availH) {
            double fit = std::min((double)availW / pxW,
                                  (double)availH / pxH);
            pxW = std::max(1, (int)(pxW * fit + 0.5));
            pxH = std::max(1, (int)(pxH * fit + 0.5));
        }
    }
    pxW = std::min(pxW, MAX_PIX);
    pxH = std::min(pxH, MAX_PIX);
    double renderScale = (double)pxW / g_natW;

    Bitmap* printBmp = nullptr;
    if (g_magickOk)
        printBmp = renderViaMagick(g_path, pxW, pxH, renderScale);
    if (!printBmp)
        printBmp = renderViaNanosvg(g_path, pxW, pxH, renderScale);
    if (!printBmp) {
        DeleteDC(hdcPrint);
        MessageBoxW(g_hMain, L"Could not render the image for printing.",
                    L"Img-Viewer", MB_ICONERROR | MB_OK);
        return;
    }

    DOCINFOW di{};
    di.cbSize = sizeof(di);
    di.lpszDocName = L"Img-Viewer image";

    if (StartDocW(hdcPrint, &di) <= 0) {
        delete printBmp;
        DeleteDC(hdcPrint);
        return;
    }
    for (int copy = 0; copy < st.copies; ++copy) {
        if (StartPage(hdcPrint) <= 0) break;
        {
            Graphics g(hdcPrint);
            g.SetPageUnit(UnitPixel);
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            int x = offsetX + marginX + (availW - pxW) / 2;
            int y = offsetY + marginY + (availH - pxH) / 2;
            g.DrawImage(printBmp, x, y, pxW, pxH);
        }
        if (EndPage(hdcPrint) <= 0) break;
    }
    EndDoc(hdcPrint);
    delete printBmp;
    DeleteDC(hdcPrint);
}

// Converts the current file to `fmt`, writing into the current directory (.\).
static void convertTo(const std::wstring& fmt)
{
    if (!g_hasImage || !g_magickOk) return;

    wchar_t cwd[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, cwd);

    std::wstring base = PathFindFileNameW(g_path.c_str());
    size_t dot = base.find_last_of(L'.');
    if (dot != std::wstring::npos) base = base.substr(0, dot);

    std::wstring ext = fmt;
    for (auto& c : ext) c = (wchar_t)towlower(c);
    std::wstring out = std::wstring(cwd) + L"\\" + base + L"." + ext;

    double scale = g_scale;
    if (g_natW * scale > MAX_PIX) scale = (double)MAX_PIX / g_natW;
    if (g_natH * scale > MAX_PIX) scale = (double)MAX_PIX / g_natH;
    int density = std::min(3000, std::max(1, (int)(96.0 * scale + 0.5)));

    std::wstring bgOpt = isOpaqueFormat(fmt) ? L" -background white -flatten"
                                             : L" -background none";
    // Force the coder via the FMT: prefix so the extension never matters.
    std::wstring cmd = quote(g_magick) +
        L" -density " + std::to_wstring(density) + bgOpt + L" " + quote(g_path) +
        L" " + fmt + L":" + quote(out);

    if (runHidden(cmd)) {
        std::wstring msg = Ls(L"convert_ok", L"Converted to ") + fmt +
                           L":\n\n" + out;
        MessageBoxW(g_hMain, msg.c_str(),
                    L"Img-Viewer — Convert", MB_ICONINFORMATION | MB_OK);
    } else {
        MessageBoxW(g_hMain,
            (Ls(L"convert_fail", L"Could not convert to ") + fmt + L".").c_str(),
            L"Img-Viewer — Convert", MB_ICONERROR | MB_OK);
    }
}

// Drops down the format list (grouped A–Z) beneath the Convert button.
static void showConvertMenu(HWND hwnd, HWND btn)
{
    if (!g_hasImage) {
        showInfoMyStyle(hwnd, L"Img-Viewer",
                        Ls(L"no_image", L"Open an image file first."),
                        L"");
        return;
    }
    if (!g_magickOk) {
        MessageBoxW(hwnd,
            Ls(L"err_no_magick",
               L"Converting requires ImageMagick. Place a portable copy in a "
               L"\"magick\" folder next to Img-Viewer.exe (run add_magick.ps1).").c_str(),
            L"Img-Viewer", MB_ICONINFORMATION | MB_OK);
        return;
    }
    loadFormats();
    if (g_formats.empty()) return;

    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < g_formats.size(); ++i)
        AppendMenuW(menu, MF_STRING, IDM_FMT_BASE + i, g_formats[i].c_str());

    RECT rb;
    GetWindowRect(btn, &rb);
    SetForegroundWindow(hwnd);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                             rb.left, rb.bottom, 0, hwnd, nullptr);
    DestroyMenu(menu);

    if (cmd >= IDM_FMT_BASE && cmd < IDM_FMT_BASE + (int)g_formats.size())
        convertTo(g_formats[cmd - IDM_FMT_BASE]);
}

static void openDialog()
{
    std::wstring initialDir;
    loadLastFolder(initialDir);
    if (initialDir.empty() && g_hasImage && !g_path.empty())
        initialDir = folderOf(g_path);

    wchar_t selected[MAX_PATH] = {};
    wchar_t last[MAX_PATH] = {};
    if (!initialDir.empty()) wcsncpy_s(last, MAX_PATH, initialDir.c_str(), _TRUNCATE);
    int pickerWidth = 1000;
    int pickerHeight = 700;
    loadFilePickerSize(pickerWidth, pickerHeight);

    NSBFilePickerLabels labels = {};
    NSBFilePickerFillEnglishLabels(&labels);
    labels.title = Ls(L"picker_title", L"Open");
    labels.open = Ls(L"picker_open", L"Open");
    labels.cancel = Ls(L"picker_cancel", L"Cancel");
    labels.up = Ls(L"picker_up", L"Up");
    labels.newFolder = Ls(L"picker_new_folder", L"New Folder");
    labels.home = Ls(L"picker_home", L"Home");
    labels.refresh = Ls(L"picker_refresh", L"Refresh");
    labels.fileName = Ls(L"picker_filename", L"File name:");
    labels.folderColumn = Ls(L"picker_folders", L"Folders");
    labels.fileColumn = Ls(L"picker_name", L"Name");
    labels.sizeColumn = Ls(L"picker_size", L"Size");
    labels.dateColumn = Ls(L"picker_modified", L"Modified");
    labels.filterLabel = Ls(L"picker_filter", L"File type:");
    labels.addressLabel = Ls(L"picker_address", L"Address:");
    labels.previewDimensions = Ls(L"picker_preview_dimensions", L"Dimensions:");
    labels.previewFormat = Ls(L"picker_preview_format", L"Format:");
    labels.previewDpi = Ls(L"picker_preview_dpi", L"Resolution:");

    std::vector<NSBFilePickerFilter> filters = {
        { Ls(L"picker_filter_all", L"All Supported Images"),
          L"*.svg;*.svgz;*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tiff;*.tif;*.webp;"
          L"*.psd;*.tga;*.pcx;*.miff;*.ppm;*.pgm;*.pbm;*.pnm;*.dib" },
        { Ls(L"picker_filter_svg", L"SVG Images"), L"*.svg;*.svgz" },
        { Ls(L"picker_filter_png", L"PNG Images"), L"*.png" },
        { Ls(L"picker_filter_jpeg", L"JPEG Images"), L"*.jpg;*.jpeg" },
        { Ls(L"picker_filter_bmp", L"BMP Images"), L"*.bmp" },
        { Ls(L"picker_filter_gif", L"GIF Images"), L"*.gif" },
        { Ls(L"picker_filter_tiff", L"TIFF Images"), L"*.tiff;*.tif" },
        { Ls(L"picker_filter_webp", L"WebP Images"), L"*.webp" },
        { Ls(L"picker_filter_psd", L"PSD Images"), L"*.psd" },
        { Ls(L"picker_filter_tga", L"TGA Images"), L"*.tga" },
        { Ls(L"picker_filter_pcx", L"PCX Images"), L"*.pcx" },
        { Ls(L"picker_filter_miff", L"MIFF Images"), L"*.miff" },
        { Ls(L"picker_filter_pnm", L"PNM Family"), L"*.ppm;*.pgm;*.pbm;*.pnm" },
        { Ls(L"picker_filter_dib", L"DIB Images"), L"*.dib" },
        { Ls(L"picker_filter_all_files", L"All Files"), L"*.*" }
    };

    NSBFilePickerOptions opts = {};
    opts.owner = g_hMain;
    opts.selectFolder = FALSE;
    opts.initialFolder = initialDir.empty() ? nullptr : initialDir.c_str();
    opts.lastFolder = last[0] ? last : nullptr;
    opts.selectedPath = selected;
    opts.selectedPathCch = MAX_PATH;
    opts.lastFolderOut = last;
    opts.lastFolderOutCch = MAX_PATH;
    opts.lastWidth = pickerWidth;
    opts.lastHeight = pickerHeight;
    opts.lastWidthOut = &pickerWidth;
    opts.lastHeightOut = &pickerHeight;
    opts.filter = L"All Supported Images (*.svg;*.svgz;*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tiff;*.tif;*.webp;*.psd;*.tga;*.pcx;*.miff;*.ppm;*.pgm;*.pbm;*.pnm;*.dib)";
    opts.filters = filters.data();
    opts.filterCount = (DWORD)filters.size();
    opts.labels = labels;

    if (!NSBFilePickerOpen(&opts)) {
        saveFilePickerSize(pickerWidth, pickerHeight);
        return;
    }

    if (last[0]) saveLastFolder(last);
    saveFilePickerSize(pickerWidth, pickerHeight);
    if (selected[0]) loadFile(selected, false);
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------
static void ensureChecker()
{
    if (g_checker) return;
    int l = 20;
    g_checker = new Bitmap(l, l, PixelFormat32bppARGB);
    Graphics g(g_checker);
    SolidBrush light(Color(255, 200, 200, 200));
    SolidBrush dark(Color(255, 128, 128, 128));
    g.FillRectangle(&light, 0, 0, l, l);
    g.FillRectangle(&dark, 0, 0, l / 2, l / 2);
    g.FillRectangle(&dark, l / 2, l / 2, l / 2, l / 2);
}

static void drawSpinner(Graphics& g)
{
    int cx = (g_view.left + g_view.right) / 2;
    int cy = (g_view.top + g_view.bottom) / 2;
    int R = S(18), rr = S(3);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    for (int i = 0; i < 12; ++i) {
        double a = (g_spinAngle - i * 30) * 3.14159265 / 180.0;
        int x = cx + (int)(R * cos(a)) - rr;
        int y = cy + (int)(R * sin(a)) - rr;
        BYTE al = (BYTE)(255 * (1.0 - i / 12.0));
        SolidBrush b(Color(al, 60, 60, 60));
        g.FillEllipse(&b, x, y, rr * 2, rr * 2);
    }
}

static void onPaint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP mb = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ omb = SelectObject(mem, mb);

    RECT tb{ 0, 0, rc.right, g_view.top };
    FillRect(mem, &tb, GetSysColorBrush(COLOR_BTNFACE));

    {
        Graphics g(mem);
        g.SetClip(Rect(g_view.left, g_view.top,
                       g_view.right - g_view.left, g_view.bottom - g_view.top));

        INT vx = (INT)g_view.left, vy = (INT)g_view.top;
        INT vw = (INT)(g_view.right - g_view.left), vh = (INT)(g_view.bottom - g_view.top);
        if (g_bg == 1) {
            SolidBrush w(Color(255, 255, 255, 255));
            g.FillRectangle(&w, vx, vy, vw, vh);
        } else if (g_bg == 2) {
            ensureChecker();
            TextureBrush tbr(g_checker);
            g.FillRectangle(&tbr, vx, vy, vw, vh);
        } else {
            SolidBrush n(Color(255, 250, 250, 250));
            g.FillRectangle(&n, vx, vy, vw, vh);
        }

        if (g_hasImage && g_bmp) {
            double f = g_scale / g_renderedScale;
            double w = g_bmp->GetWidth() * f;
            double h = g_bmp->GetHeight() * f;
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            RectF dst((REAL)g_offX, (REAL)g_offY, (REAL)w, (REAL)h);
            g.DrawImage(g_bmp, dst);
        } else if (g_rendering) {
            drawSpinner(g);
        } else {
            FontFamily ff(L"Segoe UI");
            Font font(&ff, (REAL)S(12), FontStyleRegular, UnitPixel);
            SolidBrush br(Color(255, 90, 90, 90));
            StringFormat sf;
            sf.SetAlignment(StringAlignmentCenter);
            sf.SetLineAlignment(StringAlignmentCenter);
            RectF box((REAL)g_view.left, (REAL)g_view.top,
                      (REAL)(g_view.right - g_view.left),
                      (REAL)(g_view.bottom - g_view.top));
            g.DrawString(Ls(L"prompt", L"Open or drop an image file here.").c_str(),
                         -1, &font, box, &sf, &br);
        }
    }

    if (g_hasImage && g_dirFiles.size() > 1) {
        SetBkMode(mem, TRANSPARENT);
        SetTextColor(mem, RGB(35, 35, 35));
        HFONT arrowFont = CreateFontW(-MulDiv(18, (int)g_dpi, 72), 0, 0, 0,
            FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
            L"Segoe UI Symbol");
        HFONT oldFont = (HFONT)SelectObject(mem, arrowFont);
        int d = arrowSize();
        int cy = (g_view.top + g_view.bottom) / 2;
        int pad = S(10);
        RECT leftRc{ g_view.left + pad, cy - d / 2,
                      g_view.left + pad + d, cy + d / 2 };
        RECT rightRc{ g_view.right - pad - d, cy - d / 2,
                       g_view.right - pad, cy + d / 2 };
        DrawTextW(mem, L"\u25C1", 1, &leftRc,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        DrawTextW(mem, L"\u25B7", 1, &rightRc,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(mem, oldFont);
        DeleteObject(arrowFont);
    }

    RECT statusRc{ 0, g_view.bottom, rc.right, rc.bottom };
    FillRect(mem, &statusRc, GetSysColorBrush(COLOR_BTNFACE));
    wchar_t statusText[128] = L"";
    if (g_mouseInView && g_hasImage) {
        if (!g_dirFiles.empty() && g_dirIndex >= 0)
            swprintf(statusText, 128, L"X: %d  Y: %d  —  %d/%d",
                     g_mouseStatusX, g_mouseStatusY,
                     g_dirIndex + 1, (int)g_dirFiles.size());
        else
            swprintf(statusText, 128, L"X: %d  Y: %d",
                     g_mouseStatusX, g_mouseStatusY);
    } else if (g_statusText[0]) {
        wcscpy_s(statusText, g_statusText);
    }
    if (statusText[0]) {
        SetBkMode(mem, TRANSPARENT);
        SetTextColor(mem, RGB(20, 20, 20));
        HFONT oldFont = (HFONT)SelectObject(mem, g_fontStatus);
        DrawTextW(mem, statusText, -1, &statusRc,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(mem, oldFont);
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);

    SelectObject(mem, omb);
    DeleteObject(mb);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
    refreshViewportArrows();
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
static void layout(HWND hwnd)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    int pad = S(6), gap = S(4);
    int btnH = measureButtonHeight();
    int comboH = S(28);
    int right = rc.right - pad;
    int comboW = g_rotateCombo ? S(180) : 0;
    int buttonRight = right;
    if (g_rotateCombo) buttonRight = right - comboW - gap;
    int x = pad, y = pad;
    // Greedy one-by-one reflow: wrap to a new row whenever the next button
    // would overflow, so the bar grows/shrinks a row at a time with the window.
    for (auto& b : g_btns) {
        int w = measureButton(b.text, b.icon >= 0);
        if (x > pad && x + w > buttonRight) {
            x = pad;
            y += btnH + gap;
        }
        MoveWindow(b.hwnd, x, y, w, btnH, TRUE);
        x += w + gap;
    }
    int lastH = btnH;
    if (g_rotateCombo) {
        // Keep the combo 2 px inside the right edge of the window.
        int comboX = (int)rc.right - comboW - S(2);
        if (comboX < pad) comboX = pad;

        // Anchor the combo to the Exit button's actual row so it drops down
        // beside Exit whenever the toolbar wraps to two or more lines.
        int exitTop = y;
        HWND exitBtn = GetDlgItem(hwnd, IDC_EXIT);
        RECT exitRc{};
        if (exitBtn && GetWindowRect(exitBtn, &exitRc)) {
            POINT pt{ exitRc.left, exitRc.top };
            ScreenToClient(hwnd, &pt);
            exitTop = pt.y;
        }

        int comboY;
        if (exitTop > pad) {
            // Wrapped toolbar: place the combo on the Exit row.
            comboY = exitTop + (btnH - comboH) / 2;
            if (comboY < exitTop) comboY = exitTop;
        } else {
            // Single line: vertically centre beside the buttons.
            comboY = pad + (btnH - comboH) / 2;
            if (comboY < pad) comboY = pad;
        }
        MoveWindow(g_rotateCombo, comboX, comboY, comboW, comboH, TRUE);
        lastH = std::max(lastH, comboH);
    }
    g_view.left = 0;
    g_view.top = y + lastH + pad;
    g_view.right = rc.right;
        g_view.bottom = rc.bottom - S(32);
    if (g_status)
                MoveWindow(g_status, 0, rc.bottom - S(32), rc.right, S(32), TRUE);
}

// ---------------------------------------------------------------------------
// Fonts
// ---------------------------------------------------------------------------
static HFONT makeFont(int pt, bool bold)
{
    int h = -MulDiv(pt, (int)g_dpi, 72);
    return CreateFontW(h, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

static HHOOK g_menuHook = nullptr;

// System menu font scaled up 15% on top of the previous 10% (≈26.5% over
// the system default).
static HFONT makeMenuFont()
{
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0)) {
        LOGFONTW lf = ncm.lfMenuFont;
        if (lf.lfHeight < 0)
            lf.lfHeight = -MulDiv(-lf.lfHeight, 1265, 1000);
        else
            lf.lfHeight = MulDiv(lf.lfHeight, 1265, 1000);
        return CreateFontIndirectW(&lf);
    }
    return makeFont(10, false);
}

// Applies g_fontMenu to every menu window (menu bar and popups).
static LRESULT CALLBACK menuFontHookProc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HCBT_CREATEWND && g_fontMenu) {
        wchar_t cls[16]{};
        if (GetClassNameW((HWND)wp, cls, 16) && lstrcmpW(cls, L"#32768") == 0) {
            SendMessageW((HWND)wp, WM_SETFONT, (WPARAM)g_fontMenu, TRUE);
            PostMessageW((HWND)wp, WM_SETFONT, (WPARAM)g_fontMenu, TRUE);
        }
    }
    return CallNextHookEx(g_menuHook, code, wp, lp);
}

// Rotates/flips current image and overwrites the file on disk.
static void applyRotation(const std::wstring& op)
{
    if (!g_hasImage) return;
    if (!g_magickOk) {
        MessageBoxW(g_hMain, Ls(L"err_no_magick",
            L"Rotation requires ImageMagick. Place a portable copy in a "
            L"\"magick\" folder next to Img-Viewer.exe (run add_magick.ps1).").c_str(),
            L"Img-Viewer", MB_ICONINFORMATION | MB_OK);
        return;
    }
    std::wstring backup = g_path + L".imgviewer.undo." +
                          std::to_wstring(g_undoBackups.size() + 1);
    DeleteFileW(backup.c_str());
    if (!CopyFileW(g_path.c_str(), backup.c_str(), FALSE)) {
        MessageBoxW(g_hMain, L"Undo setup failed: could not back up the file.",
                    L"Img-Viewer", MB_ICONERROR | MB_OK);
        return;
    }

    std::wstring tmp = g_path + L".imgviewer.tmp." + lowerExt(g_path);
    std::wstring cmd = quote(g_magick) + L" " + quote(g_path) + L" " + op + L" " + quote(tmp);
    if (runHidden(cmd)) {
        if (!MoveFileExW(tmp.c_str(), g_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmp.c_str());
            DeleteFileW(backup.c_str());
            MessageBoxW(g_hMain, Ls(L"rotate_fail", L"Could not replace the file on disk.").c_str(),
                        L"Img-Viewer", MB_ICONERROR | MB_OK);
            return;
        }
        g_undoBackups.push_back(backup);
        loadFile(g_path, true);
    } else {
        DeleteFileW(backup.c_str());
        MessageBoxW(g_hMain, Ls(L"rotate_fail", L"Rotation failed.").c_str(),
                    L"Img-Viewer", MB_ICONERROR | MB_OK);
    }
}

static void undoLastEdit()
{
    if (g_undoBackups.empty())
        return;
    std::wstring backup = g_undoBackups.back();
    if (backup.empty() || !fileExists(backup))
        return;

    std::wstring tmp = g_path + L".imgviewer.undo.tmp." + lowerExt(g_path);
    DeleteFileW(tmp.c_str());
    if (!CopyFileW(backup.c_str(), tmp.c_str(), FALSE)) {
        MessageBoxW(g_hMain, L"Undo failed: could not restore the file.",
                    L"Img-Viewer", MB_ICONERROR | MB_OK);
        return;
    }
    if (!MoveFileExW(tmp.c_str(), g_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        MessageBoxW(g_hMain, L"Undo failed: could not replace the file on disk.",
                    L"Img-Viewer", MB_ICONERROR | MB_OK);
        return;
    }
    DeleteFileW(backup.c_str());
    g_undoBackups.pop_back();
    loadFile(g_path, true);
}

static void handleRotateSelection(int index)
{
    switch (index) {
        case 1: applyRotation(L"-rotate 90"); break;
        case 2: applyRotation(L"-rotate -90"); break;
        case 3: applyRotation(L"-rotate 180"); break;
        case 4: applyRotation(L"-flop"); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------
// Command handling
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// About dialog
// ---------------------------------------------------------------------------
static HWND g_aboutRich = nullptr;
static HWND g_aboutOk = nullptr;

static void aboutAppend(HWND h, const wchar_t* text, int pt, COLORREF color, bool bold, bool italic = false)
{
    CHARFORMAT2W cf{};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BOLD | CFM_ITALIC;
    lstrcpynW(cf.szFaceName, L"Segoe UI", LF_FACESIZE);
    cf.yHeight = pt * 20;
    cf.crTextColor = color;
    cf.dwEffects = (bold ? CFE_BOLD : 0) | (italic ? CFE_ITALIC : 0);
    SendMessageW(h, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)text);
}

static void aboutFill(HWND h)
{
    CHARFORMAT2W cf{};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR;
    lstrcpynW(cf.szFaceName, L"Segoe UI", LF_FACESIZE);
    cf.yHeight = 10 * 20;
    cf.crTextColor = RGB(30, 30, 30);
    SendMessageW(h, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&cf);
    SendMessageW(h, EM_SETBKGNDCOLOR, 0, (LPARAM)RGB(248, 250, 252));

    aboutAppend(h, L"Img-Viewer\r\n", 24, RGB(0, 90, 170), true);
    aboutAppend(h, L"Version 2026.12.10.09\r\n\r\n", 12, RGB(0, 125, 80), true);
    aboutAppend(h, L"A small, portable Win32 image viewer.\r\n\r\n", 11, RGB(35, 35, 35), false);
    aboutAppend(h, L"Features\r\n", 12, RGB(150, 70, 0), true);
    aboutAppend(h, L"- Zoom and pan\r\n- Fit / 1:1 view\r\n- Background toggle\r\n- Automatic reload on disk change\r\n- Convert and save via ImageMagick\r\n\r\n", 10, RGB(45, 45, 45), false);
    aboutAppend(h, L"Rendering: ", 10, RGB(80, 80, 80), true);
    aboutAppend(h, L"bundled ImageMagick (librsvg) with nanosvg fallback.\r\n", 10, RGB(80, 80, 80), false);
    aboutAppend(h, L"Style: ", 10, RGB(80, 80, 80), true);
    aboutAppend(h, L"MyStyle owner-draw controls, DPI-aware sizing, GDI+ drawing.\r\n", 10, RGB(80, 80, 80), false);
}

static LRESULT CALLBACK AboutWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        g_aboutRich = CreateWindowExW(WS_EX_CLIENTEDGE, MSFTEDIT_CLASS, L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_NOHIDESEL,
            0, 0, 0, 0, hwnd, nullptr, g_hInst, nullptr);
        if (!g_aboutRich) return -1;
        aboutFill(g_aboutRich);
        SendMessageW(g_aboutRich, EM_SETREADONLY, TRUE, 0);
        g_aboutOk = CreateWindowExW(0, L"BUTTON", L"OK",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)IDOK, g_hInst, nullptr);
        if (g_aboutOk)
            SendMessageW(g_aboutOk, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        return 0;
    }
    case WM_SIZE: {
        RECT rc; GetClientRect(hwnd, &rc);
        int m = S(14), bh = S(30), bw = S(90);
        int richH = rc.bottom - m - bh - m;
        if (richH < S(60)) richH = S(60);
        if (g_aboutRich) MoveWindow(g_aboutRich, m, m, rc.right - 2 * m, richH, TRUE);
        if (g_aboutOk) MoveWindow(g_aboutOk, rc.right - m - bw, m + richH + m, bw, bh, TRUE);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        g_aboutRich = nullptr;
        g_aboutOk = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void showAboutDialog(HWND owner)
{
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = AboutWndProc;
        wc.hInstance = g_hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"ImgViewerAboutWnd";
        RegisterClassExW(&wc);
        registered = true;
    }
    LoadLibraryW(L"Msftedit.dll");
    int w = S(620), h = S(430);
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    if (owner) {
        RECT rc; GetWindowRect(owner, &rc);
        x = rc.left + ((rc.right - rc.left) - w) / 2;
        y = rc.top + ((rc.bottom - rc.top) - h) / 2;
    }
    if (owner) EnableWindow(owner, FALSE);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"ImgViewerAboutWnd", L"About Img-Viewer",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, w, h, owner, nullptr, g_hInst, nullptr);
    if (!dlg) {
        if (owner) EnableWindow(owner, TRUE);
        return;
    }
    MSG msg{};
    while (IsWindow(dlg) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (owner) {
        EnableWindow(owner, TRUE);
        SetForegroundWindow(owner);
    }
}

// ---------------------------------------------------------------------------
// Command handling
// ---------------------------------------------------------------------------
static void onCommand(HWND hwnd, int id)
{
    switch (id) {
    case IDC_OPEN:    openDialog(); break;
    case IDC_ABOUT:   showAboutDialog(hwnd); break;
    case IDC_PREVIOUS:
        previousImage();
        break;
    case IDC_NEXT:
        nextImage();
        break;
    case IDC_RELOAD:
        if (g_hasImage) {
            statFile(g_path, g_lastWrite, g_lastSize);
            loadFile(g_path, true);
        }
        break;
    case IDC_DELETE:  deleteCurrentImage(); break;
    case IDC_ZOOMOUT: zoomCenter(1.0 / 1.25); break;
    case IDC_ZOOMIN:  zoomCenter(1.25); break;
    case IDC_FIT:     fitView(); break;
    case IDC_ACTUAL:  actualSize(); break;
    case IDC_BG:
        g_bg = (g_bg + 1) % 3;
        for (auto& b : g_btns)
            if (b.id == IDC_BG) {
                const wchar_t* names[] = { L"Bg: None", L"Bg: White", L"Bg: Chequer" };
                SetWindowTextW(b.hwnd, names[g_bg]);
            }
        invalidateView();
        break;
    case IDC_SAVE:    saveCurrent(); break;
    case IDC_SAVEAS:  saveAs(); break;
    case IDC_CONVERT: showConvertMenu(hwnd, GetDlgItem(hwnd, IDC_CONVERT)); break;
    case IDC_PRINT:   printCurrentImage(); break;
    case IDC_AUTO:
        g_autoReload = !g_autoReload;
        for (auto& b : g_btns)
            if (b.id == IDC_AUTO)
                SetWindowTextW(b.hwnd, g_autoReload ? L"Auto: On" : L"Auto: Off");
        if (g_hMain) {
            HMENU hMainMenu = GetMenu(g_hMain);
            HMENU hEditMenu = hMainMenu ? GetSubMenu(hMainMenu, 1) : nullptr;
            if (hEditMenu)
                ModifyMenuW(hEditMenu, 5, MF_BYPOSITION | MF_STRING, IDC_AUTO,
                            g_autoReload ? L"Auto: On" : L"Auto: Off");
        }
        break;
    case IDM_ABOUT:   showAboutDialog(hwnd); break;
    case IDC_EXIT:    DestroyWindow(hwnd); break;
    }
}

// ---------------------------------------------------------------------------
// Window procedure
// ---------------------------------------------------------------------------
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        g_hMain = hwnd;
        HDC dc = GetDC(hwnd);
        g_dpi = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(hwnd, dc);
        g_fontBtn = makeFont(10, true);
        g_fontUI = makeFont(10, false);
        g_fontStatus = makeFont(16, true);
        g_fontArrow = makeFont(18, false);
        g_fontPrintLabel = makeFont(10, true);
        g_fontMenu = makeMenuFont();
        g_menuHook = SetWindowsHookExW(WH_CBT, menuFontHookProc, nullptr,
                                       GetCurrentThreadId());


        SendMessageW(hwnd, WM_SETICON, ICON_BIG,
            (LPARAM)LoadIconW(g_hInst, MAKEINTRESOURCEW(1)));
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL,
            (LPARAM)LoadImageW(g_hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));

        g_hTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASS, nullptr,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            hwnd, nullptr, g_hInst, nullptr);

        HMENU hFileMenu = CreatePopupMenu();
        AppendMenuW(hFileMenu, MF_STRING, IDC_OPEN, L"Open");
        AppendMenuW(hFileMenu, MF_STRING, IDC_SAVE, L"Save");
        AppendMenuW(hFileMenu, MF_STRING, IDC_SAVEAS, L"Save As\u2026");
        AppendMenuW(hFileMenu, MF_STRING, IDC_PRINT, L"Print");
        AppendMenuW(hFileMenu, MF_STRING, IDC_RELOAD, L"Reload");
        AppendMenuW(hFileMenu, MF_STRING, IDC_DELETE, L"Delete");
        AppendMenuW(hFileMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hFileMenu, MF_STRING, IDC_EXIT, L"Exit");
        HMENU hEditMenu = CreatePopupMenu();
        AppendMenuW(hEditMenu, MF_STRING, IDC_ZOOMOUT, L"Zoom \u2212");
        AppendMenuW(hEditMenu, MF_STRING, IDC_ZOOMIN, L"Zoom +");
        AppendMenuW(hEditMenu, MF_STRING, IDC_FIT, L"Fit");
        AppendMenuW(hEditMenu, MF_STRING, IDC_ACTUAL, L"1:1");
        AppendMenuW(hEditMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(hEditMenu, MF_STRING, IDC_AUTO, L"Auto: On");
        HMENU hHelpMenu = CreatePopupMenu();
        AppendMenuW(hHelpMenu, MF_STRING, IDC_ABOUT, L"About Img-Viewer\u2026");
        HMENU hMainMenu = CreateMenu();
        AppendMenuW(hMainMenu, MF_POPUP, (UINT_PTR)hFileMenu, L"File");
        AppendMenuW(hMainMenu, MF_POPUP, (UINT_PTR)hEditMenu, L"Edit");
        AppendMenuW(hMainMenu, MF_POPUP, (UINT_PTR)hHelpMenu, L"Help");
        SetMenu(hwnd, hMainMenu);

        g_btns = {
            { IDC_OPEN,    L"Open",       BtnColor::Blue,   4,  L"Open an SVG file (Ctrl+O)" },
            { IDC_RELOAD,  L"Reload",     BtnColor::Teal,  238, L"Reload the current file from disk (F5)" },
            { IDC_ZOOMOUT, L"Zoom \u2212",BtnColor::Purple, 22,  L"Zoom out (Ctrl+-, mouse wheel)" },
            { IDC_ZOOMIN,  L"Zoom +",     BtnColor::Purple, 22,  L"Zoom in (Ctrl++, mouse wheel)" },
            { IDC_FIT,     L"Fit",        BtnColor::Indigo, 21,  L"Fit the image to the window" },
            { IDC_ACTUAL,  L"1:1",        BtnColor::Blue,   22,  L"Show at actual size (100%)" },
            { IDC_BG,      L"Bg: None",   BtnColor::Orange, 23,  L"Cycle background: none / white / chequer" },
            { IDC_CONVERT, L"Convert",BtnColor::Pink,71, L"Convert this file to another format (saved in the current folder)" },
            { IDC_SAVEAS,  L"Save As\u2026",BtnColor::Green,6, L"Convert and save to PNG/JPEG/WebP/BMP/GIF/TIFF" },
            { IDC_PRINT,   L"Print",      BtnColor::Brown, 17,  L"Print the current image (native print dialog)" },
            { IDC_AUTO,    L"Auto: On",   BtnColor::Teal, 143, L"Auto-reload when the file changes on disk" },
            { IDC_DELETE,  L"Delete",     BtnColor::Red,   101, L"Move the current file to the Recycle Bin" },
            { IDC_EXIT,    L"Exit",       BtnColor::Red,  132, L"Close Img-Viewer" },
        };
        for (auto& b : g_btns) {
            b.hwnd = createButton(hwnd, b);
            addTooltip(hwnd, b.hwnd, b.tip);
        }
        g_rotateCombo = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST |
            CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
            0, 0, S(160), S(200),
            hwnd, (HMENU)(UINT_PTR)IDC_ROTATE_COMBO, g_hInst, nullptr);
        if (g_rotateCombo)
            SetWindowSubclass(g_rotateCombo, rotateComboSubclass, 1, 0);
        // Bold font on the combo itself so item height and closed-field text
        // match the black+bold owner-draw used in drawComboItem.
        SendMessageW(g_rotateCombo, WM_SETFONT, (WPARAM)g_fontBtn, TRUE);
        if (g_rotateCombo) {
            SendMessageW(g_rotateCombo, CB_SETITEMHEIGHT,
                         (WPARAM)-1, (LPARAM)S(20));
            SendMessageW(g_rotateCombo, CB_SETITEMHEIGHT,
                         (WPARAM)0, (LPARAM)S(20));
        }
        const wchar_t* rotateItems[] = {
            L"Flip/Turn/Mirror",
            L"Turn Right 90\u00b0",
            L"Turn Left 90\u00b0",
            L"Turn 180\u00b0",
            L"Mirror"
        };
        for (const wchar_t* item : rotateItems)
            SendMessageW(g_rotateCombo, CB_ADDSTRING, 0, (LPARAM)item);
        SendMessageW(g_rotateCombo, CB_SETCURSEL, 0, 0);
        layout(hwnd);
        createViewportArrows(hwnd);
        g_status = CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_CENTER, 0, 0, 0, 0,
            hwnd, nullptr, g_hInst, nullptr);
        if (g_status) ShowWindow(g_status, SW_HIDE);
        if (g_status && g_fontStatus)
            SendMessageW(g_status, WM_SETFONT,
                         (WPARAM)g_fontStatus, TRUE);
        layout(hwnd);
        updateImageStatus();
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, TID_POLL, 200, nullptr);
        return 0;
    }

    case WM_SIZE:
        layout(hwnd);
        layoutViewportArrows();
        if (g_hasImage)
            fitView();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_EXITSIZEMOVE:
        saveMainWindowGeometry(hwnd);
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = (MINMAXINFO*)lp;
        mmi->ptMinTrackSize.x = S(200);
        mmi->ptMinTrackSize.y = S(240);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        onPaint(hwnd);
        return 0;

    case WM_DRAWITEM: {
        LPDRAWITEMSTRUCT dis = (LPDRAWITEMSTRUCT)lp;
        if (dis->CtlType == ODT_BUTTON &&
            (dis->CtlID == IDC_PREVIOUS || dis->CtlID == IDC_NEXT)) {
            drawViewportArrow(dis);
            return TRUE;
        }
        if (dis->CtlType == ODT_BUTTON &&
            dis->CtlID >= IDC_FIRST && dis->CtlID <= IDC_LAST) {
            drawButton(dis);
            return TRUE;
        }
        if (dis->CtlType == ODT_COMBOBOX && dis->CtlID == IDC_ROTATE_COMBO) {
            drawComboItem(dis);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        if (HIWORD(wp) == CBN_SELCHANGE && LOWORD(wp) == IDC_ROTATE_COMBO) {
            int index = (int)SendMessageW(g_rotateCombo, CB_GETCURSEL, 0, 0);
            handleRotateSelection(index);
            SendMessageW(g_rotateCombo, CB_SETCURSEL, 0, 0);
            SendMessageW(g_rotateCombo, CB_SHOWDROPDOWN, FALSE, 0);
            return 0;
        }
        if (HIWORD(wp) == BN_CLICKED || HIWORD(wp) == 0)
            onCommand(hwnd, LOWORD(wp));
        return 0;

    case WM_MOUSEWHEEL: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        if (PtInRect(&g_view, pt)) {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            zoomCenter(delta > 0 ? 1.2 : 1.0 / 1.2);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (g_hasImage && g_dirFiles.size() > 1) {
            int d = S(44);
            int cy = (g_view.top + g_view.bottom) / 2;
            RECT leftArrow{
                g_view.left + S(12), cy - d / 2,
                g_view.left + S(12) + d, cy + d / 2
            };
            RECT rightArrow{
                g_view.right - d - S(12), cy - d / 2,
                g_view.right - S(12), cy + d / 2
            };
            if (PtInRect(&leftArrow, pt)) {
                previousImage();
                return 0;
            }
            if (PtInRect(&rightArrow, pt)) {
                nextImage();
                return 0;
            }
        }
        if (g_hasImage && PtInRect(&g_view, pt)) {
            g_panning = true;
            g_panStart = pt;
            g_panOffX = g_offX;
            g_panOffY = g_offY;
            SetCapture(hwnd);
        }
        return 0;
    }

    case WM_MOUSEMOVE:
        {
            TRACKMOUSEEVENT tm{ sizeof(tm), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tm);
        }
        if (g_hasImage) {
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            POINT pt{ mx, my };
            if (PtInRect(&g_view, pt))
                updateStatusCoordinates(mx, my);
            else
                updateImageStatus();
        }
        if (g_panning) {
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            g_offX = g_panOffX + (mx - g_panStart.x);
            g_offY = g_panOffY + (my - g_panStart.y);
            invalidateView();
        }
        return 0;

    case WM_MOUSELEAVE:
        updateImageStatus();
        return 0;

    case WM_LBUTTONUP:
        if (g_panning) {
            g_panning = false;
            ReleaseCapture();
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && g_hasImage) {
            POINT pt; GetCursorPos(&pt); ScreenToClient(hwnd, &pt);
            if (PtInRect(&g_view, pt)) {
                SetCursor(LoadCursor(nullptr, g_panning ? IDC_SIZEALL : IDC_HAND));
                return TRUE;
            }
        }
        break;

    case WM_DROPFILES: {
        HDROP hd = (HDROP)wp;
        wchar_t path[MAX_PATH];
        if (DragQueryFileW(hd, 0, path, MAX_PATH)) {
            std::wstring ext = lowerExt(path);
            if (imageFileName(path))
                loadFile(path, false);
            else
                MessageBoxW(hwnd, L"Only supported image files can be opened.",
                    L"Img-Viewer", MB_ICONWARNING | MB_OK);
        }
        DragFinish(hd);
        return 0;
    }

    case WM_APP_RENDERED: {
        RenderResult* res = (RenderResult*)lp;
        if (res->gen == g_latestGen) {
            if (res->bmp) {
                delete g_bmp;
                g_bmp = res->bmp;
                g_renderedScale = res->scale;
            }
            stopSpinner();
            invalidateView();
        } else {
            delete res->bmp;
        }
        delete res;
        return 0;
    }

    case WM_TIMER:
        if (wp == TID_RENDER) {
            KillTimer(hwnd, TID_RENDER);
            doRender();
        } else if (wp == TID_POLL) {
            if (g_hasImage && g_autoReload) {
                FILETIME wt; ULONGLONG sz;
                if (statFile(g_path, wt, sz) &&
                    (CompareFileTime(&wt, &g_lastWrite) != 0 || sz != g_lastSize)) {
                    g_lastWrite = wt;
                    g_lastSize = sz;
                    loadFile(g_path, true);
                }
            }
        } else if (wp == TID_SPIN) {
            g_spinAngle = (g_spinAngle + 30) % 360;
            if (!g_bmp) invalidateView();
        }
        return 0;

    case WM_KEYDOWN:
        if (wp == VK_LEFT) {
            previousImage();
            return 0;
        }
        if (wp == VK_RIGHT) {
            nextImage();
            return 0;
        }
        if (GetKeyState(VK_CONTROL) & 0x8000) {
            if (wp == 'O') { openDialog(); return 0; }
            if (wp == 'Z') { undoLastEdit(); return 0; }
            if (wp == VK_OEM_PLUS || wp == VK_ADD)      { zoomCenter(1.25); return 0; }
            if (wp == VK_OEM_MINUS || wp == VK_SUBTRACT){ zoomCenter(1.0 / 1.25); return 0; }
            if (wp == '0') { actualSize(); return 0; }
        }
        if (wp == VK_F5) { onCommand(hwnd, IDC_RELOAD); return 0; }
        return 0;

    case WM_DESTROY:
        saveMainWindowGeometry(hwnd);
        KillTimer(hwnd, TID_POLL);
        clearUndoBackup();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Entry point
// ---------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nShow)
{
    g_hInst = hInst;

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    HDC dcDpi = GetDC(nullptr);
    g_dpi = dcDpi ? (UINT)GetDeviceCaps(dcDpi, LOGPIXELSX) : 96;
    if (!g_dpi) g_dpi = 96;
    if (dcDpi) ReleaseDC(nullptr, dcDpi);
    g_dpiScale = g_dpi / 96.0f;
    InitTooltipSystem(hInst);

    GdiplusStartupInput gi;
    GdiplusStartup(&g_gdiplusToken, &gi, nullptr);

    resolveMagick();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"ImgViewerWindow";
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    RegisterClassExW(&wc);

    int windowX = CW_USEDEFAULT;
    int windowY = CW_USEDEFAULT;
    int windowWidth = 0;
    int windowHeight = 0;
    bool windowMaximized = false;
    loadMainWindowGeometry(windowX, windowY, windowWidth, windowHeight,
                           windowMaximized);

    HWND hwnd = CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, L"Img-Viewer",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        windowX, windowY, windowWidth, windowHeight,
        nullptr, nullptr, hInst, nullptr);

    g_worker = std::thread(workerMain);

    // Optional file argument.
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        if (argc > 1 && fileExists(argv[1]))
            loadFile(argv[1], false);
        LocalFree(argv);
    }

    ShowWindow(hwnd, windowMaximized ? SW_MAXIMIZE : nShow);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // Shut the worker down cleanly.
    { std::lock_guard<std::mutex> lk(g_mx); g_quit = true; }
    g_cv.notify_one();
    if (g_worker.joinable()) g_worker.join();

    delete g_bmp;
    delete g_checker;
    if (g_fontBtn) DeleteObject(g_fontBtn);
    if (g_fontUI)  DeleteObject(g_fontUI);
    if (g_fontStatus) DeleteObject(g_fontStatus);
    if (g_fontArrow) DeleteObject(g_fontArrow);
    if (g_fontPrintLabel) DeleteObject(g_fontPrintLabel);
    if (g_menuHook) {
        UnhookWindowsHookEx(g_menuHook);
        g_menuHook = nullptr;
    }
    if (g_fontMenu) {
        DeleteObject(g_fontMenu);
        g_fontMenu = nullptr;
    }
    CleanupTooltipSystem();
    GdiplusShutdown(g_gdiplusToken);
    return (int)msg.wParam;
}
