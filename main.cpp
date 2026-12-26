// Copyright (c) 2026 ShenxuZhang
// SPDX-License-Identifier: LicenseRef-MITNC-1.1
// Rights-Reserved: TDM reserved under EU 2019/790 Art. 4(3), subject to LICENSE

#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <windowsx.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shellscalingapi.h>
#include <commdlg.h>
#include <commctrl.h>
#include <imm.h>
#include <objidl.h>
#include <combaseapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace Gdiplus;

namespace {

constexpr wchar_t kMsgClass[] = L"WinIslandShotKeyMsgWnd";
constexpr wchar_t kOverlayClass[] = L"WinIslandShotKeyOverlay";
constexpr wchar_t kPinClass[] = L"WinIslandShotKeyPin";
constexpr wchar_t kRunValueName[] = L"WinIslandShotKey";
constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kMutexName[] = L"Local\\WinIslandShotKeySingleInstance";

constexpr UINT WM_TRAYICON = WM_APP + 1;
constexpr UINT WM_TRIGGER_SHOT = WM_APP + 2;
constexpr UINT WM_DELETE_OVERLAY_CHECK = WM_APP + 3;
constexpr UINT WM_TEXT_COMMIT_REQ = WM_APP + 20;
constexpr UINT WM_TEXT_CANCEL_REQ = WM_APP + 21;
constexpr UINT WM_TEXT_SAVE_REQ = WM_APP + 22;
constexpr UINT_PTR TIMER_DEFER_MSG = 2001;

constexpr int HOTKEY_ID = 1;
constexpr UINT_PTR TIMER_TOAST = 1001;
constexpr UINT_PTR TIMER_CURSOR = 1002;

constexpr COLORREF CLR_ACCENT = RGB(7, 193, 96);
constexpr COLORREF CLR_RED = RGB(250, 81, 81);
constexpr COLORREF CLR_ORANGE = RGB(255, 149, 0);
constexpr COLORREF CLR_YELLOW = RGB(255, 195, 0);
constexpr COLORREF CLR_BLUE = RGB(45, 140, 255);
constexpr COLORREF CLR_WHITE = RGB(255, 255, 255);
constexpr COLORREF CLR_BLACK = RGB(28, 28, 30);

const COLORREF kPalette[6] = {CLR_RED, CLR_ORANGE, CLR_ACCENT, CLR_BLUE, CLR_WHITE, CLR_BLACK};

enum Tool {
    T_SELECT = 0,
    T_RECT = 1,
    T_ELLIPSE = 2,
    T_ARROW = 3,
    T_PEN = 4,
    T_HIGHLIGHT = 5,
    T_MOSAIC = 6,
    T_TEXT = 7
};

enum ShapeType {
    S_RECT,
    S_ELLIPSE,
    S_ARROW,
    S_PEN,
    S_HIGHLIGHT,
    S_MOSAIC,
    S_TEXT
};

enum TbId {
    TB_SELECT = 1,
    TB_RECT = 2,
    TB_ELLIPSE = 3,
    TB_ARROW = 4,
    TB_PEN = 5,
    TB_HIGHLIGHT = 6,
    TB_MOSAIC = 7,
    TB_TEXT = 8,
    TB_UNDO = 9,
    TB_PIN = 10,
    TB_SAVE = 11,
    TB_CLOSE = 12,
    TB_OK = 13,
    TB_COLOR_BASE = 1000,
    TB_SIZE_BASE = 2000
};

enum DragMode {
    DM_NONE = 0,
    DM_NEW,
    DM_MOVE,
    DM_RESIZE
};

enum CtxCmd {
    CTX_COPY = 4001,
    CTX_SAVE = 4002,
    CTX_PIN = 4003,
    CTX_CLEAR = 4004,
    CTX_RESELECT = 4005,
    CTX_EXIT = 4006
};

struct Shape {
    ShapeType type = S_RECT;
    COLORREF color = CLR_RED;
    int stroke = 4;
    std::vector<POINT> pts;
    std::wstring text;
};

struct WinCandidate {
    RECT localRc;
    std::wstring title;
};

HINSTANCE g_hInst = nullptr;
ULONG_PTR g_gdipToken = 0;
HICON g_appIcon = nullptr;
HWND g_msgHwnd = nullptr;
std::wstring g_exePath;
std::wstring g_dirPath;
std::wstring g_iniPath;
HHOOK g_kbHook = nullptr;
bool g_hookSuppressUp = false;
bool g_hookDown = false;
int g_hookVk = 'A';
int g_hookMods = MOD_ALT;
std::vector<HWND> g_pins;

struct Overlay;
Overlay* g_ov = nullptr;
int g_modalDepth = 0;
struct ModalGuard {
    ModalGuard() { ++g_modalDepth; }
    ~ModalGuard() { --g_modalDepth; }
};
std::vector<Overlay*> g_pendingDeletes;
bool g_pendingShotToggle = false;
bool g_pendingExit = false;


// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

bool PtInRectL(const POINT& p, const RECT& r) {
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

int RectW(const RECT& r) { return r.right - r.left; }
int RectH(const RECT& r) { return r.bottom - r.top; }

RECT MakeRectL(int x, int y, int w, int h) {
    RECT r = {x, y, x + w, y + h};
    return r;
}

RECT NormalizeRectL(int x1, int y1, int x2, int y2) {
    RECT r = {std::min(x1, x2), std::min(y1, y2), std::max(x1, x2), std::max(y1, y2)};
    return r;
}

RECT ClampRectToSize(RECT r, int maxW, int maxH) {
    int w = RectW(r), h = RectH(r);
    if (w > maxW) w = maxW;
    if (h > maxH) h = maxH;
    int x = std::max(0, std::min(static_cast<int>(r.left), maxW - w));
    int y = std::max(0, std::min(static_cast<int>(r.top), maxH - h));
    return MakeRectL(x, y, w, h);
}

Color GColor(COLORREF c, BYTE alpha = 255) {
    return Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

std::wstring ExeDirectory() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf);
    size_t pos = p.find_last_of(L"\\/");
    if (pos != std::wstring::npos) p.resize(pos);
    return p;
}

std::wstring IniStr(const wchar_t* key, const wchar_t* def = L"") {
    wchar_t buf[1024] = {};
    GetPrivateProfileStringW(L"General", key, def, buf, 1024, g_iniPath.c_str());
    return buf;
}

int IniInt(const wchar_t* key, int def) {
    return GetPrivateProfileIntW(L"General", key, def, g_iniPath.c_str());
}

void WriteIniStr(const wchar_t* key, const std::wstring& val) {
    WritePrivateProfileStringW(L"General", key, val.c_str(), g_iniPath.c_str());
}

void EnsureDirectory(const std::wstring& path) {
    if (path.size() < 4) return;
    for (size_t i = 3; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == L'\\') {
            std::wstring sub = path.substr(0, i);
            CreateDirectoryW(sub.c_str(), nullptr);
        }
    }
}

std::wstring DefaultSaveDir() {
    std::wstring configured = IniStr(L"SaveDir", L"");
    if (!configured.empty()) return configured;
    wchar_t pic[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_MYPICTURES, nullptr, SHGFP_TYPE_CURRENT, pic))) {
        return std::wstring(pic) + L"\\Screenshots";
    }
    return g_dirPath + L"\\Screenshots";
}

bool IsAutoStartEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    wchar_t value[1024] = {};
    DWORD size = sizeof(value);
    DWORD type = 0;
    LONG rc = RegQueryValueExW(key, kRunValueName, nullptr, &type, reinterpret_cast<LPBYTE>(value), &size);
    RegCloseKey(key);
    return rc == ERROR_SUCCESS && type == REG_SZ && value[0] != 0;
}

bool SetAutoStart(bool enable) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
    LONG rc;
    if (enable) {
        std::wstring cmd = L"\"" + g_exePath + L"\" --tray";
        rc = RegSetValueExW(key, kRunValueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        rc = RegDeleteValueW(key, kRunValueName);
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

void GetHotkeySpec(int mode, UINT& mods, UINT& vk, std::wstring& label) {
    switch (mode) {
        case 1: mods = MOD_CONTROL | MOD_ALT; vk = 'A'; label = L"Ctrl+Alt+A"; break;
        case 2: mods = 0; vk = VK_F1; label = L"F1"; break;
        case 3: mods = 0; vk = VK_SNAPSHOT; label = L"PrintScreen"; break;
        default: mods = MOD_ALT; vk = 'A'; label = L"Alt+A"; break;
    }
}

std::wstring CurrentHotkeyLabel() {
    UINT m, v; std::wstring s;
    GetHotkeySpec(IniInt(L"HotKeyMode", 0), m, v, s);
    return s;
}

void ShowTrayBalloon(const std::wstring& title, const std::wstring& text, DWORD icon = NIIF_INFO) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_msgHwnd;
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = icon;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, text.c_str(), _TRUNCATE);
    nid.uTimeout = 4500;
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void AddRoundRect(GraphicsPath& path, const RectF& r, REAL radius) {
    REAL d = std::min(radius * 2.0f, std::min(r.Width, r.Height));
    if (d <= 0.5f) { path.AddRectangle(r); return; }
    REAL x = r.X, y = r.Y, w = r.Width, h = r.Height;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRound(Graphics& g, const RectF& r, REAL radius, const Color& c) {
    GraphicsPath p;
    AddRoundRect(p, r, radius);
    SolidBrush b(c);
    g.FillPath(&b, &p);
}

void StrokeRound(Graphics& g, const RectF& r, REAL radius, const Pen& pen) {
    GraphicsPath p;
    AddRoundRect(p, r, radius);
    g.DrawPath(&pen, &p);
}

void DrawTextBox(Graphics& g, const std::wstring& text, REAL px, const Color& color,
                 const RectF& box, StringAlignment align = StringAlignmentCenter,
                 FontStyle style = FontStyleRegular) {
    FontFamily fam(L"Microsoft YaHei UI");
    Font font(&fam, px, style, UnitPixel);
    SolidBrush brush(color);
    StringFormat fmt(StringFormat::GenericTypographic());
    fmt.SetAlignment(align);
    fmt.SetLineAlignment(StringAlignmentCenter);
    g.DrawString(text.c_str(), -1, &font, box, &fmt, &brush);
}

float MeasureTextW(Graphics& g, const std::wstring& text, REAL px, FontStyle style = FontStyleRegular) {
    FontFamily fam(L"Microsoft YaHei UI");
    Font font(&fam, px, style, UnitPixel);
    StringFormat fmt(StringFormat::GenericTypographic());
    RectF b;
    g.MeasureString(text.c_str(), -1, &font, PointF(0, 0), &fmt, &b);
    return b.Width;
}

// ---------------------------------------------------------------------------
// Screen capture (GDI BitBlt with CAPTUREBLT, verified on this machine)
// ---------------------------------------------------------------------------

struct CaptureData {
    int vx = 0, vy = 0, w = 0, h = 0;
    HDC screenDC = nullptr, srcDC = nullptr, dimDC = nullptr;
    HBITMAP srcBmp = nullptr, dimBmp = nullptr;
    HGDIOBJ srcOld = nullptr, dimOld = nullptr;
    uint32_t* srcBits = nullptr;
    uint32_t* dimBits = nullptr;
    std::unique_ptr<Bitmap> baseImage;

    ~CaptureData() { Release(); }

    void Release() {
        baseImage.reset();
        if (srcDC) {
            if (srcOld) SelectObject(srcDC, srcOld);
            DeleteDC(srcDC); srcDC = nullptr; srcOld = nullptr;
        }
        if (dimDC) {
            if (dimOld) SelectObject(dimDC, dimOld);
            DeleteDC(dimDC); dimDC = nullptr; dimOld = nullptr;
        }
        if (srcBmp) { DeleteObject(srcBmp); srcBmp = nullptr; }
        if (dimBmp) { DeleteObject(dimBmp); dimBmp = nullptr; }
        if (screenDC) { ReleaseDC(nullptr, screenDC); screenDC = nullptr; }
        srcBits = nullptr; dimBits = nullptr;
    }

    bool CreateDib(HDC& dc, HBITMAP& bmp, HGDIOBJ& oldObj, uint32_t*& bits) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;  // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* p = nullptr;
        bmp = CreateDIBSection(screenDC, &bmi, DIB_RGB_COLORS, &p, nullptr, 0);
        if (!bmp || !p) return false;
        dc = CreateCompatibleDC(screenDC);
        if (!dc) return false;
        oldObj = SelectObject(dc, bmp);
        bits = static_cast<uint32_t*>(p);
        return true;
    }

    bool Capture() {
        Release();
        vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (w <= 0 || h <= 0) return false;
        screenDC = GetDC(nullptr);
        if (!screenDC) return false;
        if (!CreateDib(srcDC, srcBmp, srcOld, srcBits) || !CreateDib(dimDC, dimBmp, dimOld, dimBits)) return false;
        if (!BitBlt(srcDC, 0, 0, w, h, screenDC, vx, vy, SRCCOPY | CAPTUREBLT)) return false;
        size_t count = static_cast<size_t>(w) * h;
        for (size_t i = 0; i < count; ++i) srcBits[i] |= 0xFF000000u;
        BitBlt(dimDC, 0, 0, w, h, srcDC, 0, 0, SRCCOPY);
        {
            Graphics g(dimDC);
            SolidBrush b(Color(118, 0, 0, 0));
            g.FillRectangle(&b, 0, 0, w, h);
        }
        for (size_t i = 0; i < count; ++i) dimBits[i] |= 0xFF000000u;
        baseImage = std::make_unique<Bitmap>(srcBmp, nullptr);
        return true;
    }

    COLORREF PixelAt(int x, int y) const {
        x = std::max(0, std::min(w - 1, x));
        y = std::max(0, std::min(h - 1, y));
        uint32_t v = srcBits[static_cast<size_t>(y) * w + x];
        return RGB(v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF);
    }
};

// ---------------------------------------------------------------------------
// Shape rendering (shared by preview, annotation layer, pin, and export)
// ---------------------------------------------------------------------------

void RenderMosaic(Graphics& g, const Shape& s, const CaptureData& cap) {
    if (s.pts.empty()) return;
    int diameter = std::max(16, s.stroke);
    int radius = diameter / 2;
    int block = std::max(8, diameter / 6);

    std::unordered_set<uint64_t> cells;
    auto stamp = [&](int cx, int cy) {
        int gx0 = (cx - radius) / block;
        int gx1 = (cx + radius) / block;
        int gy0 = (cy - radius) / block;
        int gy1 = (cy + radius) / block;
        for (int gy = gy0; gy <= gy1; ++gy) {
            for (int gx = gx0; gx <= gx1; ++gx) {
                int bx = gx * block + block / 2;
                int by = gy * block + block / 2;
                long long ddx = bx - cx, ddy = by - cy;
                if (ddx * ddx + ddy * ddy <= static_cast<long long>(radius) * radius) {
                    cells.insert((static_cast<uint64_t>(static_cast<uint32_t>(gx)) << 32) |
                                 static_cast<uint32_t>(gy));
                }
            }
        }
    };

    stamp(s.pts[0].x, s.pts[0].y);
    for (size_t i = 1; i < s.pts.size(); ++i) {
        float x0 = static_cast<float>(s.pts[i - 1].x), y0 = static_cast<float>(s.pts[i - 1].y);
        float x1 = static_cast<float>(s.pts[i].x), y1 = static_cast<float>(s.pts[i].y);
        float dist = std::hypot(x1 - x0, y1 - y0);
        int steps = std::max(1, static_cast<int>(dist / (block * 0.5f)));
        for (int k = 1; k <= steps; ++k) {
            float t = static_cast<float>(k) / steps;
            stamp(static_cast<int>(x0 + (x1 - x0) * t), static_cast<int>(y0 + (y1 - y0) * t));
        }
    }

    for (uint64_t key : cells) {
        int gx = static_cast<int32_t>(key >> 32);
        int gy = static_cast<int32_t>(key & 0xFFFFFFFFu);
        int x0 = std::max(0, gx * block), y0 = std::max(0, gy * block);
        int x1 = std::min(cap.w, (gx + 1) * block), y1 = std::min(cap.h, (gy + 1) * block);
        if (x1 <= x0 || y1 <= y0) continue;
        uint64_t r = 0, gg = 0, b = 0, n = 0;
        for (int yy = y0; yy < y1; yy += 2) {
            for (int xx = x0; xx < x1; xx += 2) {
                uint32_t px = cap.srcBits[static_cast<size_t>(yy) * cap.w + xx];
                b += (px & 0xFF); gg += ((px >> 8) & 0xFF); r += ((px >> 16) & 0xFF);
                ++n;
            }
        }
        if (n == 0) continue;
        Color c(255, static_cast<BYTE>(r / n), static_cast<BYTE>(gg / n), static_cast<BYTE>(b / n));
        SolidBrush br(c);
        g.FillRectangle(&br, static_cast<INT>(gx * block), static_cast<INT>(gy * block), block, block);
    }
}

void DrawArrow(Graphics& g, const Pen& pen, SolidBrush& brush, const POINT& a, const POINT& b) {
    float dx = static_cast<float>(b.x - a.x), dy = static_cast<float>(b.y - a.y);
    float len = std::hypot(dx, dy);
    if (len < 1.0f) return;
    float ux = dx / len, uy = dy / len;
    REAL strokeW = pen.GetWidth();
    float headLen = std::min(len * 0.55f, 15.0f + strokeW * 2.2f);
    float halfW = headLen * 0.44f;
    PointF p0(static_cast<REAL>(a.x), static_cast<REAL>(a.y));
    PointF shaftEnd(static_cast<REAL>(b.x - ux * headLen * 0.72f), static_cast<REAL>(b.y - uy * headLen * 0.72f));
    g.DrawLine(&pen, p0, shaftEnd);
    PointF tip(static_cast<REAL>(b.x), static_cast<REAL>(b.y));
    PointF l(static_cast<REAL>(b.x - ux * headLen - uy * halfW), static_cast<REAL>(b.y - uy * headLen + ux * halfW));
    PointF r(static_cast<REAL>(b.x - ux * headLen + uy * halfW), static_cast<REAL>(b.y - uy * headLen - ux * halfW));
    PointF tri[3] = {tip, l, r};
    g.FillPolygon(&brush, tri, 3);
}

void RenderShape(Graphics& g, const Shape& s, float offX, float offY, const RectF& clipRect, const CaptureData& cap) {
    if (s.pts.empty()) return;
    GraphicsState state = g.Save();
    g.SetClip(clipRect);
    g.TranslateTransform(offX, offY);
    g.SetSmoothingMode(SmoothingModeAntiAlias);

    if (s.type == S_MOSAIC) {
        RenderMosaic(g, s, cap);
        g.Restore(state);
        return;
    }

    if (s.type == S_TEXT) {
        FontFamily fam(L"Microsoft YaHei UI");
        Font font(&fam, static_cast<REAL>(s.stroke), FontStyleBold, UnitPixel);
        SolidBrush brush(GColor(s.color));
        StringFormat fmt(StringFormat::GenericTypographic());
        g.DrawString(s.text.c_str(), -1, &font,
                     PointF(static_cast<REAL>(s.pts[0].x), static_cast<REAL>(s.pts[0].y)), &fmt, &brush);
        g.Restore(state);
        return;
    }

    int alpha = (s.type == S_HIGHLIGHT) ? 115 : 255;
    REAL width = (s.type == S_HIGHLIGHT) ? s.stroke * 2.6f : static_cast<REAL>(s.stroke);
    Pen pen(GColor(s.color, static_cast<BYTE>(alpha)), width);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    pen.SetLineJoin(LineJoinRound);
    SolidBrush brush(GColor(s.color));

    if (s.type == S_PEN || s.type == S_HIGHLIGHT) {
        if (s.pts.size() == 1) {
            REAL r = width * 0.5f;
            g.FillEllipse(&brush, static_cast<REAL>(s.pts[0].x) - r, static_cast<REAL>(s.pts[0].y) - r, r * 2, r * 2);
        } else {
            std::vector<PointF> pts;
            pts.reserve(s.pts.size());
            for (auto& p : s.pts) pts.emplace_back(static_cast<REAL>(p.x), static_cast<REAL>(p.y));
            g.DrawLines(&pen, pts.data(), static_cast<INT>(pts.size()));
        }
    } else if (s.pts.size() >= 2) {
        POINT p0 = s.pts[0], p1 = s.pts[1];
        if (s.type == S_RECT) {
            RECT r = NormalizeRectL(p0.x, p0.y, p1.x, p1.y);
            g.DrawRectangle(&pen, r.left, r.top, RectW(r), RectH(r));
        } else if (s.type == S_ELLIPSE) {
            RECT r = NormalizeRectL(p0.x, p0.y, p1.x, p1.y);
            g.DrawEllipse(&pen, r.left, r.top, RectW(r), RectH(r));
        } else if (s.type == S_ARROW) {
            DrawArrow(g, pen, brush, p0, p1);
        }
    }
    g.Restore(state);
}

// ---------------------------------------------------------------------------
// Window auto-detection
// ---------------------------------------------------------------------------

struct EnumCtx {
    int vx, vy, vw, vh;
    std::vector<WinCandidate>* out;
};

BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lp) {
    EnumCtx* ctx = reinterpret_cast<EnumCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return TRUE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

    wchar_t cls[256] = {};
    GetClassNameW(hwnd, cls, 256);
    if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0) return TRUE;

    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;

    if (GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) {
        COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
        if (GetLayeredWindowAttributes(hwnd, &key, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 20) return TRUE;
    }

    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) return TRUE;
    if (RectW(rc) < 24 || RectH(rc) < 24) return TRUE;
    RECT lr = {rc.left - ctx->vx, rc.top - ctx->vy, rc.right - ctx->vx, rc.bottom - ctx->vy};
    if (lr.right <= 0 || lr.bottom <= 0 || lr.left >= ctx->vw || lr.top >= ctx->vh) return TRUE;
    lr.left = std::max(0, static_cast<int>(lr.left)); lr.top = std::max(0, static_cast<int>(lr.top));
    lr.right = std::min(ctx->vw, static_cast<int>(lr.right)); lr.bottom = std::min(ctx->vh, static_cast<int>(lr.bottom));
    if (RectW(lr) < 24 || RectH(lr) < 24) return TRUE;

    wchar_t title[256] = {};
    GetWindowTextW(hwnd, title, 256);
    ctx->out->push_back({lr, title});
    return TRUE;
}

std::vector<WinCandidate> EnumerateCandidates(int vx, int vy, int vw, int vh) {
    std::vector<WinCandidate> list;
    EnumCtx ctx{vx, vy, vw, vh, &list};
    EnumWindows(EnumWindowsProc, reinterpret_cast<LPARAM>(&ctx));
    return list;
}

// ---------------------------------------------------------------------------
// Clipboard and PNG saving
// ---------------------------------------------------------------------------

bool GetPngClsid(CLSID& clsid) {
    UINT num = 0, bytes = 0;
    GetImageEncodersSize(&num, &bytes);
    if (!bytes) return false;
    std::vector<BYTE> buf(bytes);
    ImageCodecInfo* info = reinterpret_cast<ImageCodecInfo*>(buf.data());
    if (GetImageEncoders(num, bytes, info) != Ok) return false;
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(info[i].MimeType, L"image/png") == 0) {
            clsid = info[i].Clsid;
            return true;
        }
    }
    return false;
}

HBITMAP BitmapToHBitmap(Bitmap* bmp) {
    HBITMAP hbmp = nullptr;
    if (bmp && bmp->GetHBITMAP(Color(255, 255, 255, 255), &hbmp) != Ok) return nullptr;
    return hbmp;
}

bool PutHBitmapToClipboard(HBITMAP hbmp, HWND owner) {
    if (!hbmp) return false;
    BITMAP bm{};
    if (!GetObjectW(hbmp, sizeof(bm), &bm)) return false;
    int w = bm.bmWidth, h = bm.bmHeight;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    SIZE_T dibBytes = sizeof(BITMAPINFOHEADER) + static_cast<SIZE_T>(w) * h * 4;
    HGLOBAL hDib = GlobalAlloc(GMEM_MOVEABLE, dibBytes);
    if (!hDib) return false;
    void* ptr = GlobalLock(hDib);
    if (!ptr) { GlobalFree(hDib); return false; }
    memcpy(ptr, &bmi.bmiHeader, sizeof(BITMAPINFOHEADER));
    HDC hdc = GetDC(owner);
    if (!hdc) { GlobalUnlock(hDib); GlobalFree(hDib); return false; }
    int lines = GetDIBits(hdc, hbmp, 0, h, static_cast<BYTE*>(ptr) + sizeof(BITMAPINFOHEADER), &bmi, DIB_RGB_COLORS);
    ReleaseDC(owner, hdc);
    if (lines != h) { GlobalUnlock(hDib); GlobalFree(hDib); return false; }
    uint32_t* px = reinterpret_cast<uint32_t*>(static_cast<BYTE*>(ptr) + sizeof(BITMAPINFOHEADER));
    for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) px[i] |= 0xFF000000u;
    GlobalUnlock(hDib);

    HGLOBAL hPng = nullptr;
    CLSID pngClsid{};
    if (GetPngClsid(pngClsid)) {
        IStream* stream = nullptr;
        if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) && stream) {
            Bitmap tmp(hbmp, nullptr);
            if (tmp.Save(stream, &pngClsid, nullptr) == Ok) {
                STATSTG st{};
                if (SUCCEEDED(stream->Stat(&st, STATFLAG_NONAME)) && st.cbSize.QuadPart > 0) {
                    SIZE_T len = static_cast<SIZE_T>(st.cbSize.QuadPart);
                    HGLOBAL srcHg = nullptr;
                    if (SUCCEEDED(GetHGlobalFromStream(stream, &srcHg)) && srcHg) {
                        void* src = GlobalLock(srcHg);
                        hPng = GlobalAlloc(GMEM_MOVEABLE, len);
                        if (hPng && src) {
                            void* dst = GlobalLock(hPng);
                            if (dst) {
                                memcpy(dst, src, len);
                                GlobalUnlock(hPng);
                            } else {
                                GlobalFree(hPng); hPng = nullptr;
                            }
                        } else if (hPng) {
                            GlobalFree(hPng); hPng = nullptr;
                        }
                        GlobalUnlock(srcHg);
                    }
                }
            }
            stream->Release();
        }
    }

    if (!OpenClipboard(owner)) {
        GlobalFree(hDib);
        if (hPng) GlobalFree(hPng);
        return false;
    }
    EmptyClipboard();
    bool okDib = (SetClipboardData(CF_DIB, hDib) != nullptr);
    if (!okDib) GlobalFree(hDib);
    if (hPng) {
        static UINT cfPng = RegisterClipboardFormatW(L"PNG");
        if (okDib && cfPng) {
            if (!SetClipboardData(cfPng, hPng)) GlobalFree(hPng);
        } else {
            GlobalFree(hPng);
        }
    }
    CloseClipboard();
    return okDib;
}

bool SaveBitmapPng(Bitmap* bmp, const std::wstring& path) {
    CLSID clsid{};
    if (!GetPngClsid(clsid)) return false;
    EnsureDirectory(path.substr(0, path.find_last_of(L"\\/")));
    return bmp->Save(path.c_str(), &clsid, nullptr) == Ok;
}

bool PromptSaveBitmap(Bitmap* bmp, HWND owner) {
    wchar_t dirBuf[MAX_PATH] = {};
    std::wstring dir = DefaultSaveDir();
    EnsureDirectory(dir);
    wcsncpy_s(dirBuf, dir.c_str(), _TRUNCATE);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t defName[128];
    swprintf_s(defName, L"Screenshot_%04d%02d%02d_%02d%02d%02d.png",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    wchar_t file[MAX_PATH] = {};
    wcsncpy_s(file, defName, _TRUNCATE);
    wchar_t filter[] = L"PNG 图片 (*.png)\0*.png\0所有文件 (*.*)\0*.*\0\0";

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrInitialDir = dirBuf;
    ofn.lpstrDefExt = L"png";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_PATHMUSTEXIST;
    int savedOk = 0;
    { ModalGuard mg; savedOk = GetSaveFileNameW(&ofn) ? 1 : 0; }
    if (!savedOk) return false;

    std::wstring full(file);
    size_t slash = full.find_last_of(L"\\/");
    if (slash != std::wstring::npos) WriteIniStr(L"SaveDir", full.substr(0, slash));
    return SaveBitmapPng(bmp, full);
}

// ---------------------------------------------------------------------------
// Pin-to-screen floating windows
// ---------------------------------------------------------------------------

struct PinData {
    std::unique_ptr<Bitmap> bmp;
    float scale = 1.0f;
    bool topmost = true;
    bool dragging = false;
    POINT dragStart{};
    RECT winStart{};
};

std::vector<std::unique_ptr<PinData>> g_pinStore;

// Erases by pointer identity without dereferencing p (safe if already destroyed).
void RemovePinData(PinData* p) {
    for (auto it = g_pinStore.begin(); it != g_pinStore.end(); ++it) {
        if (it->get() == p) { g_pinStore.erase(it); return; }
    }
}

std::wstring UniqueHotkeyToolTip() {
    return L"轻截图 ShotKey（" + CurrentHotkeyLabel() + L"）";
}

LRESULT CALLBACK PinWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    PinData* d = reinterpret_cast<PinData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        d = static_cast<PinData*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(d));
    }
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{}; GetClientRect(hwnd, &rc);
            int w = RectW(rc), h = RectH(rc);
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ old = SelectObject(mem, bmp);
            {
                Graphics g(mem);
                g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
                if (d && d->bmp) {
                    g.Clear(Color(255, 30, 30, 32));
                    g.DrawImage(d->bmp.get(), RectF(0, 0, static_cast<REAL>(w), static_cast<REAL>(h)));
                    Pen border(Color(200, 7, 193, 96), 1.5f);
                    g.DrawRectangle(&border, 0.75f, 0.75f, w - 1.5f, h - 1.5f);
                }
            }
            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN:
            if (d) {
                d->dragging = true;
                GetCursorPos(&d->dragStart);
                GetWindowRect(hwnd, &d->winStart);
                SetCapture(hwnd);
            }
            SetForegroundWindow(hwnd);
            return 0;
        case WM_MOUSEMOVE:
            if (d && d->dragging && (wp & MK_LBUTTON)) {
                POINT cur{}; GetCursorPos(&cur);
                int nx = d->winStart.left + (cur.x - d->dragStart.x);
                int ny = d->winStart.top + (cur.y - d->dragStart.y);
                SetWindowPos(hwnd, nullptr, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (d && d->dragging) { d->dragging = false; if (GetCapture() == hwnd) ReleaseCapture(); }
            return 0;
        case WM_CAPTURECHANGED:
            if (d) d->dragging = false;
            return 0;
        case WM_MOUSEWHEEL:
            if (d && d->bmp) {
                float factor = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1.1f : (1.0f / 1.1f);
                float next = std::max(0.12f, std::min(5.0f, d->scale * factor));
                RECT rc{}; GetWindowRect(hwnd, &rc);
                int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
                int nw = std::max(48, static_cast<int>(d->bmp->GetWidth() * next));
                int nh = std::max(32, static_cast<int>(d->bmp->GetHeight() * next));
                d->scale = next;
                SetWindowPos(hwnd, d->topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                             cx - nw / 2, cy - nh / 2, nw, nh, SWP_NOACTIVATE);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDBLCLK:
        case WM_MBUTTONDOWN:
            DestroyWindow(hwnd);
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) { DestroyWindow(hwnd); return 0; }
            break;
        case WM_RBUTTONUP: {
            POINT sp{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &sp);
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, L"复制图片");
            AppendMenuW(menu, MF_STRING, 2, L"保存为 PNG…");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING | ((d && d->topmost) ? MF_CHECKED : 0), 3, L"始终置顶");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, 4, L"关闭贴图（双击也可关闭）");
            SetForegroundWindow(hwnd);
            int cmd = 0;
            { ModalGuard mg; cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, sp.x, sp.y, 0, hwnd, nullptr); }
            DestroyMenu(menu);
            if (!IsWindow(hwnd)) return 0;
            PostMessageW(hwnd, WM_NULL, 0, 0);
            d = reinterpret_cast<PinData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (cmd == 1 && d && d->bmp) {
                HBITMAP h = BitmapToHBitmap(d->bmp.get());
                PutHBitmapToClipboard(h, hwnd);
                if (h) DeleteObject(h);
            } else if (cmd == 2 && d && d->bmp) {
                PromptSaveBitmap(d->bmp.get(), hwnd);
            } else if (cmd == 3 && d) {
                d->topmost = !d->topmost;
                SetWindowPos(hwnd, d->topmost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            } else if (cmd == 4) {
                DestroyWindow(hwnd);
            }
            return 0;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_NCDESTROY: {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            RemovePinData(d);
            auto it = std::find(g_pins.begin(), g_pins.end(), hwnd);
            if (it != g_pins.end()) g_pins.erase(it);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool CreatePinWindow(std::unique_ptr<Bitmap> image, int screenX, int screenY) {
    if (!image || !g_hInst) return false;
    auto d = std::make_unique<PinData>();
    int iw = static_cast<int>(image->GetWidth()), ih = static_cast<int>(image->GetHeight());
    int cx = screenX + iw / 2, cy = screenY + ih / 2;
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(MonitorFromPoint(POINT{cx, cy}, MONITOR_DEFAULTTONEAREST), &mi)) {
        int maxW = static_cast<int>((mi.rcWork.right - mi.rcWork.left) * 0.7);
        int maxH = static_cast<int>((mi.rcWork.bottom - mi.rcWork.top) * 0.7);
        if (iw > maxW || ih > maxH) {
            float s = std::min(static_cast<float>(maxW) / iw, static_cast<float>(maxH) / ih);
            iw = static_cast<int>(iw * s); ih = static_cast<int>(ih * s);
            d->scale = s;
        }
    }
    d->bmp = std::move(image);
    PinData* raw = d.get();
    g_pinStore.push_back(std::move(d));  // store owns PinData; stable heap address
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kPinClass, L"ShotKey Pin",
                                WS_POPUP, screenX, screenY, iw, ih, nullptr, nullptr, g_hInst, raw);
    if (!hwnd) { RemovePinData(raw); return false; }  // no-op if WM_NCDESTROY already removed it
    g_pins.push_back(hwnd);
    ShowWindow(hwnd, SW_SHOW);
    InvalidateRect(hwnd, nullptr, FALSE);
    return true;
}

// ---------------------------------------------------------------------------
// Overlay (fullscreen interactive screenshot editor)
// ---------------------------------------------------------------------------

struct ToolbarLayout {
    RECT bar{};
    RECT optBar{};
    bool hasOpt = false;
    std::vector<std::pair<int, RECT>> cells;
    std::vector<int> seps;
};

std::wstring ToolTipText(int id) {
    switch (id) {
        case TB_SELECT: return L"选择 / 移动 (V)";
        case TB_RECT: return L"矩形 (R)";
        case TB_ELLIPSE: return L"椭圆 (O)";
        case TB_ARROW: return L"箭头 (A)";
        case TB_PEN: return L"画笔 (P)";
        case TB_HIGHLIGHT: return L"高亮 (H)";
        case TB_MOSAIC: return L"马赛克 (M)";
        case TB_TEXT: return L"文字 (T)";
        case TB_UNDO: return L"撤销 (Ctrl+Z)";
        case TB_PIN: return L"贴到屏幕";
        case TB_SAVE: return L"保存为 PNG (Ctrl+S)";
        case TB_CLOSE: return L"取消截图 (Esc)";
        case TB_OK: return L"完成并复制 (Enter)";
        default: return L"";
    }
}

void DrawToolIcon(Graphics& g, int id, REAL cx, REAL cy, REAL scale, const Color& color, bool active) {
    (void)active;
    GraphicsState st = g.Save();
    g.TranslateTransform(cx, cy);
    g.ScaleTransform(scale, scale);
    Pen pen(color, 2.0f);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    pen.SetLineJoin(LineJoinRound);
    SolidBrush brush(color);

    switch (id) {
        case TB_SELECT: {
            PointF pts[7] = {PointF(-7, -9), PointF(-7, 8), PointF(-2, 3), PointF(2, 9),
                             PointF(5, 7), PointF(1, 1), PointF(8, 1)};
            g.FillPolygon(&brush, pts, 7);
            break;
        }
        case TB_RECT: g.DrawRectangle(&pen, -8.5f, -6.5f, 17.0f, 13.0f); break;
        case TB_ELLIPSE: g.DrawEllipse(&pen, -9.0f, -6.5f, 18.0f, 13.0f); break;
        case TB_ARROW: {
            g.DrawLine(&pen, -8.0f, 7.0f, 7.0f, -7.0f);
            g.DrawLine(&pen, -1.0f, -7.0f, 7.0f, -7.0f);
            g.DrawLine(&pen, 7.0f, -7.0f, 7.0f, 1.0f);
            break;
        }
        case TB_PEN: {
            PointF pts[3] = {PointF(-8, 7), PointF(-2, -1), PointF(7, -8)};
            g.DrawCurve(&pen, pts, 3, 0.4f);
            g.DrawLine(&pen, -8.0f, 7.0f, -2.5f, 5.5f);
            break;
        }
        case TB_HIGHLIGHT: {
            Pen mp(color, 5.5f); mp.SetStartCap(LineCapRound); mp.SetEndCap(LineCapRound);
            g.DrawLine(&mp, -7.0f, 6.0f, 5.0f, -6.0f);
            g.DrawLine(&pen, 4.0f, -8.0f, 8.0f, -4.0f);
            break;
        }
        case TB_MOSAIC: {
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    if ((r + c) % 2 == 0) g.FillRectangle(&brush, -8.0f + c * 5.4f, -8.0f + r * 5.4f, 5.4f, 5.4f);
                    else {
                        SolidBrush faint(Color(color.GetA(), color.GetR(), color.GetG(), color.GetB()));
                        // subtle alternate blocks
                        Pen p2(color, 1.0f);
                        RectF rr(-8.0f + c * 5.4f, -8.0f + r * 5.4f, 5.4f, 5.4f);
                        FillRound(g, rr, 0.5f, Color(color.GetA() * 35 / 100, color.GetR(), color.GetG(), color.GetB()));
                        (void)faint; (void)p2;
                    }
                }
            }
            break;
        }
        case TB_TEXT:
            g.DrawLine(&pen, -7.5f, -7.5f, 7.5f, -7.5f);
            g.DrawLine(&pen, 0.0f, -7.5f, 0.0f, 8.5f);
            g.DrawLine(&pen, -3.0f, 8.5f, 3.0f, 8.5f);
            break;
        case TB_UNDO: {
            g.DrawArc(&pen, -8.0f, -7.5f, 16.0f, 15.0f, -55.0f, 230.0f);
            g.DrawLine(&pen, -8.5f, -8.5f, -8.5f, -1.5f);
            g.DrawLine(&pen, -8.5f, -2.0f, -1.5f, -2.0f);
            break;
        }
        case TB_PIN: {
            g.DrawEllipse(&pen, -4.5f, -8.5f, 9.0f, 7.0f);
            g.DrawLine(&pen, -1.5f, -2.0f, -5.0f, 4.5f);
            g.DrawLine(&pen, 3.5f, -0.5f, 0.5f, 6.0f);
            g.DrawLine(&pen, -4.5f, 4.5f, 3.5f, 7.5f);
            g.DrawLine(&pen, -3.0f, 6.0f, -7.5f, 10.5f);
            break;
        }
        case TB_SAVE:
            g.DrawLine(&pen, 0.0f, -8.5f, 0.0f, 2.5f);
            g.DrawLine(&pen, -4.5f, -1.0f, 0.0f, 3.5f);
            g.DrawLine(&pen, 4.5f, -1.0f, 0.0f, 3.5f);
            g.DrawLine(&pen, -8.0f, 3.5f, -8.0f, 8.0f);
            g.DrawLine(&pen, -8.0f, 8.0f, 8.0f, 8.0f);
            g.DrawLine(&pen, 8.0f, 8.0f, 8.0f, 3.5f);
            break;
        case TB_CLOSE:
            g.DrawLine(&pen, -6.5f, -6.5f, 6.5f, 6.5f);
            g.DrawLine(&pen, 6.5f, -6.5f, -6.5f, 6.5f);
            break;
        case TB_OK: {
            Pen cp(Color(255, 255, 255, 255), 2.6f);
            cp.SetStartCap(LineCapRound); cp.SetEndCap(LineCapRound); cp.SetLineJoin(LineJoinRound);
            g.DrawLine(&cp, -7.0f, 0.5f, -2.0f, 5.5f);
            g.DrawLine(&cp, -2.0f, 5.5f, 7.5f, -5.0f);
            break;
        }
    }
    g.Restore(st);
}

struct Overlay {
    HWND hwnd = nullptr;
    CaptureData cap;
    int vx = 0, vy = 0, vw = 0, vh = 0;
    float scale = 1.0f;

    HDC memDC = nullptr;
    HBITMAP memBmp = nullptr;
    HGDIOBJ memOld = nullptr;

    std::unique_ptr<Bitmap> layerBmp;
    std::unique_ptr<Graphics> layerG;
    std::vector<Shape> shapes;

    Tool tool = T_SELECT;
    COLORREF color = CLR_RED;
    int strokeIdx = 1;
    std::vector<WinCandidate> wins;
    int hoverWin = -1;

    bool hasSel = false;
    RECT sel{};
    DragMode dragMode = DM_NONE;
    int resizeHandle = -1;
    POINT dragStart{};
    RECT origSel{};
    bool drawingShape = false;
    Shape curShape{};
    POINT mouse{};

    int pressedCell = 0;
    bool closeOnNextUp = false;
    HWND textEdit = nullptr;
    HIMC textImc = nullptr;
    POINT textOrigin{};
    int textFontSize = 24;
    COLORREF textColor = CLR_RED;
    bool suppressKillCommit = false;
    bool closing = false;
    bool internalRelease = false;

    void ReleaseMyCapture() {
        if (GetCapture() == hwnd && hwnd) {
            internalRelease = true;
            ReleaseCapture();
            internalRelease = false;
        }
    }

    std::wstring toast;
    DWORD toastUntil = 0;

    bool HasSel() const { return hasSel && RectW(sel) > 1 && RectH(sel) > 1; }

    bool HasOptBar() const {
        return tool == T_RECT || tool == T_ELLIPSE || tool == T_ARROW || tool == T_PEN ||
               tool == T_HIGHLIGHT || tool == T_MOSAIC || tool == T_TEXT;
    }

    int StrokeValue() const {
        if (tool == T_MOSAIC) { const int v[3] = {34, 56, 84}; return v[strokeIdx]; }
        if (tool == T_TEXT) { const int v[3] = {18, 26, 36}; return v[strokeIdx]; }
        const int v[3] = {3, 5, 9};
        return v[strokeIdx];
    }

    ToolbarLayout BuildToolbar() const {
        ToolbarLayout tb{};
        float s = scale;
        auto sr = [](int x, int y, int w, int h, float sc) {
            return MakeRectL(static_cast<int>(std::round(x * sc)), static_cast<int>(std::round(y * sc)),
                             static_cast<int>(std::round(w * sc)), static_cast<int>(std::round(h * sc)));
        };
        const int mainIds[13] = {TB_SELECT, TB_RECT, TB_ELLIPSE, TB_ARROW, TB_PEN, TB_HIGHLIGHT, TB_MOSAIC,
                                 TB_TEXT, TB_UNDO, TB_PIN, TB_SAVE, TB_CLOSE, TB_OK};
        int barW = static_cast<int>((13 * 40 + 2 * 10 + 16) * s);
        int barH = static_cast<int>(50 * s);
        bool opt = HasOptBar();
        int optW = static_cast<int>(320 * s);
        int optH = static_cast<int>(38 * s);
        int gap = static_cast<int>(8 * s);
        int groupH = barH + (opt ? optH + gap : 0);

        int x = static_cast<int>(sel.left + (RectW(sel) - barW) / 2.0f);
        x = std::max(static_cast<int>(8 * s), std::min(x, vw - barW - static_cast<int>(8 * s)));
        int mainY = 0, optY = 0;
        int belowOptY = sel.bottom + static_cast<int>(10 * s);
        int belowMainY = opt ? (belowOptY + optH + gap) : belowOptY;
        if (belowMainY + barH <= vh - static_cast<int>(8 * s)) {
            optY = belowOptY;
            mainY = belowMainY;
        } else {
            int blockTop = sel.top - static_cast<int>(10 * s) - groupH;
            if (blockTop >= static_cast<int>(8 * s)) {
                optY = blockTop;
                mainY = blockTop + (opt ? optH + gap : 0);
            } else {
                mainY = std::min(vh - barH - static_cast<int>(8 * s),
                                 std::max(static_cast<int>(8 * s), static_cast<int>(sel.bottom) - barH - static_cast<int>(10 * s)));
                optY = std::max(static_cast<int>(8 * s), mainY - gap - optH);
            }
        }
        tb.bar = MakeRectL(x, mainY, barW, barH);
        if (opt) {
            int ox = static_cast<int>(sel.left + (RectW(sel) - optW) / 2.0f);
            ox = std::max(static_cast<int>(8 * s), std::min(ox, vw - optW - static_cast<int>(8 * s)));
            tb.optBar = MakeRectL(ox, optY, optW, optH);
            tb.hasOpt = true;
            int cy = optY + optH / 2;
            int sx = ox + static_cast<int>(28 * s);
            for (int i = 0; i < 6; ++i) {
                int cx = sx + static_cast<int>(i * 32 * s);
                int r = static_cast<int>(14 * s);
                tb.cells.push_back({TB_COLOR_BASE + i, MakeRectL(cx - r, cy - r, r * 2, r * 2)});
            }
            int startSize = ox + static_cast<int>(222 * s);
            for (int i = 0; i < 3; ++i) {
                int cx = startSize + static_cast<int>(i * 38 * s);
                int r = static_cast<int>(16 * s);
                tb.cells.push_back({TB_SIZE_BASE + i, MakeRectL(cx - r, cy - r, r * 2, r * 2)});
            }
        }

        int cx0 = tb.bar.left + static_cast<int>(8 * s);
        int cy0 = tb.bar.top + static_cast<int>(4 * s);
        int cellH = static_cast<int>(42 * s);
        for (int i = 0; i < 13; ++i) {
            int cw = static_cast<int>(40 * s);
            if (i == 8 || i == 11) cx0 += static_cast<int>(10 * s);
            tb.cells.push_back({mainIds[i], MakeRectL(cx0, cy0, cw, cellH)});
            if (i == 7 || i == 10) tb.seps.push_back(cx0 + cw + static_cast<int>(5 * s));
            cx0 += cw;
        }
        (void)sr;
        return tb;
    }

    int HitCell(POINT pt, RECT* outRc = nullptr) const {
        ToolbarLayout tb = BuildToolbar();
        for (auto& kv : tb.cells) {
            if (PtInRectL(pt, kv.second)) {
                if (outRc) *outRc = kv.second;
                return kv.first;
            }
        }
        return 0;
    }

    int HitHandle(POINT pt) const {
        if (!HasSel()) return -1;
        int hs = std::max(7, static_cast<int>(7 * scale));
        int l = sel.left, t = sel.top, r = sel.right, b = sel.bottom;
        int cx = (l + r) / 2, cy = (t + b) / 2;
        POINT pts[8] = {{l, t}, {cx, t}, {r, t}, {r, cy}, {r, b}, {cx, b}, {l, b}, {l, cy}};
        for (int i = 0; i < 8; ++i) {
            RECT box = MakeRectL(pts[i].x - hs, pts[i].y - hs, hs * 2, hs * 2);
            if (PtInRectL(pt, box)) return i;
        }
        return -1;
    }

    int FindWindowAt(POINT pt) const {
        for (size_t i = 0; i < wins.size(); ++i) {
            if (PtInRectL(pt, wins[i].localRc)) return static_cast<int>(i);
        }
        return -1;
    }

    void SetCursorFor(POINT pt) {
        if (!hwnd) return;
        LPCWSTR id = IDC_CROSS;
        int cell = HitCell(pt);
        if (cell || PtInRectL(pt, BuildToolbar().bar) || (HasOptBar() && PtInRectL(pt, BuildToolbar().optBar))) {
            id = IDC_ARROW;
        } else if (HasSel()) {
            int h = HitHandle(pt);
            switch (h) {
                case 0: case 4: id = IDC_SIZENWSE; break;
                case 1: case 5: id = IDC_SIZENS; break;
                case 2: case 6: id = IDC_SIZENESW; break;
                case 3: case 7: id = IDC_SIZEWE; break;
                default:
                    if (PtInRectL(pt, sel)) id = (tool == T_SELECT) ? IDC_SIZEALL : (tool == T_TEXT ? IDC_IBEAM : IDC_CROSS);
                    break;
            }
        }
        SetCursor(LoadCursorW(nullptr, id));
    }

    void InitLayer() {
        layerBmp = std::make_unique<Bitmap>(vw, vh, PixelFormat32bppPARGB);
        layerG = std::make_unique<Graphics>(layerBmp.get());
        layerG->SetSmoothingMode(SmoothingModeAntiAlias);
        layerG->SetCompositingQuality(CompositingQualityHighQuality);
        layerG->Clear(Color(0, 0, 0, 0));
    }

    void RebuildLayer() {
        if (!layerG) return;
        layerG->Clear(Color(0, 0, 0, 0));
        for (const Shape& s : shapes) {
            RenderShape(*layerG, s, 0.0f, 0.0f, RectF(0, 0, static_cast<REAL>(vw), static_cast<REAL>(vh)), cap);
        }
        layerG->ResetClip();
    }

    Shape EffectiveShape() const {
        Shape s = curShape;
        if (s.pts.size() >= 2 && ((GetKeyState(VK_SHIFT) | GetAsyncKeyState(VK_SHIFT)) & 0x8000)) {
            int dx = s.pts[1].x - s.pts[0].x, dy = s.pts[1].y - s.pts[0].y;
            if (s.type == S_RECT || s.type == S_ELLIPSE) {
                int m = std::max(std::abs(dx), std::abs(dy));
                s.pts[1].x = s.pts[0].x + (dx >= 0 ? m : -m);
                s.pts[1].y = s.pts[0].y + (dy >= 0 ? m : -m);
            } else if (s.type == S_ARROW) {
                float ang = std::atan2(static_cast<double>(dy), static_cast<double>(dx));
                float snap = std::round(ang / (3.14159265f / 12.0f)) * (3.14159265f / 12.0f);
                float len = std::hypot(static_cast<float>(dx), static_cast<float>(dy));
                s.pts[1].x = s.pts[0].x + static_cast<int>(std::round(std::cos(snap) * len));
                s.pts[1].y = s.pts[0].y + static_cast<int>(std::round(std::sin(snap) * len));
            }
        }
        return s;
    }

    std::unique_ptr<Bitmap> RenderExport() {
        if (!HasSel()) return nullptr;
        int w = RectW(sel), h = RectH(sel);
        auto out = std::make_unique<Bitmap>(w, h, PixelFormat32bppARGB);
        Graphics g(out.get());
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetInterpolationMode(InterpolationModeHighQuality);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.DrawImage(cap.baseImage.get(), RectF(0, 0, static_cast<REAL>(w), static_cast<REAL>(h)),
                    static_cast<REAL>(sel.left), static_cast<REAL>(sel.top),
                    static_cast<REAL>(w), static_cast<REAL>(h), UnitPixel);
        g.SetPixelOffsetMode(PixelOffsetModeDefault);
        RectF clip(0, 0, static_cast<REAL>(w), static_cast<REAL>(h));
        for (const Shape& s : shapes) {
            RenderShape(g, s, static_cast<float>(-sel.left), static_cast<float>(-sel.top), clip, cap);
        }
        return out;
    }

    bool CopyAndClose() {
        CommitTextEdit();
        if (!HasSel()) {
            if (hoverWin >= 0 && hoverWin < static_cast<int>(wins.size())) {
                sel = ClampRectToSize(wins[hoverWin].localRc, vw, vh);
                hasSel = true;
            } else return false;
        }
        auto bmp = RenderExport();
        HBITMAP hb = BitmapToHBitmap(bmp.get());
        bool ok = PutHBitmapToClipboard(hb, hwnd);
        if (hb) DeleteObject(hb);
        if (ok) Close();
        else ShowToast(L"无法访问剪贴板，请再试一次");
        return ok;
    }

    bool SaveAs() {
        CommitTextEdit();
        if (!HasSel()) return false;
        auto bmp = RenderExport();
        if (!bmp) return false;
        if (PromptSaveBitmap(bmp.get(), hwnd)) {
            ShowToast(L"截图已保存到所选位置");
            return true;
        }
        return false;
    }

    bool PinToScreen() {
        CommitTextEdit();
        if (!HasSel()) return false;
        int px = vx + sel.left, py = vy + sel.top;
        auto bmp = RenderExport();
        if (!bmp) return false;
        // Convert ARGB bitmap into standalone pixels without sharing lifetime.
        auto clone = std::make_unique<Bitmap>(static_cast<INT>(bmp->GetWidth()), static_cast<INT>(bmp->GetHeight()), PixelFormat32bppPARGB);
        {
            Graphics g(clone.get());
            g.DrawImage(bmp.get(), 0, 0, static_cast<INT>(bmp->GetWidth()), static_cast<INT>(bmp->GetHeight()));
        }
        bool ok = CreatePinWindow(std::move(clone), px, py);
        if (ok) Close();
        return ok;
    }

    void Undo() {
        if (textEdit) return;
        if (!shapes.empty()) {
            shapes.pop_back();
            RebuildLayer();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void OffsetAllShapes(int dx, int dy) {
        for (Shape& s : shapes) {
            for (POINT& p : s.pts) { p.x += dx; p.y += dy; }
        }
    }

    void ClearAnnotations() {
        shapes.clear();
        RebuildLayer();
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void ShowToast(const std::wstring& msg) {
        toast = msg;
        toastUntil = GetTickCount() + 2200;
        if (hwnd) {
            SetTimer(hwnd, TIMER_TOAST, 80, nullptr);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    // ---------------- Text input ----------------

    void CommitTextEdit() {
        if (!textEdit) return;
        int len = GetWindowTextLengthW(textEdit);
        std::wstring txt;
        if (len > 0) {
            txt.resize(static_cast<size_t>(len) + 1);
            int got = GetWindowTextW(textEdit, &txt[0], len + 1);
            txt.resize(std::max(0, got));
        }
        while (!txt.empty() && (txt.back() == L'\r' || txt.back() == L'\n' || txt.back() == L' ')) txt.pop_back();
        HWND ed = textEdit;
        textEdit = nullptr;
        HIMC imc = textImc;
        textImc = nullptr;
        suppressKillCommit = true;
        ImmAssociateContext(ed, nullptr);
        DestroyWindow(ed);
        suppressKillCommit = false;
        if (imc) ImmDestroyContext(imc);
        if (!txt.empty()) {
            Shape s;
            s.type = S_TEXT;
            s.color = textColor;
            s.stroke = textFontSize;
            s.text = txt;
            s.pts.push_back(textOrigin);
            shapes.push_back(s);
            if (layerG) {
                RenderShape(*layerG, s, 0.0f, 0.0f,
                            RectF(sel.left, sel.top, static_cast<REAL>(RectW(sel)), static_cast<REAL>(RectH(sel))), cap);
                layerG->ResetClip();
            }
            if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void CancelTextEdit() {
        if (!textEdit) return;
        HWND ed = textEdit;
        textEdit = nullptr;
        HIMC imc = textImc;
        textImc = nullptr;
        suppressKillCommit = true;
        ImmAssociateContext(ed, nullptr);
        DestroyWindow(ed);
        suppressKillCommit = false;
        if (imc) ImmDestroyContext(imc);
        if (hwnd) ::InvalidateRect(hwnd, nullptr, FALSE);
    }

    void BeginTextEdit(POINT pt) {
        CommitTextEdit();
        textOrigin = pt;
        textOrigin.x = std::max(sel.left + 4, std::min(textOrigin.x, std::max(sel.left + 4, sel.right - 60)));
        textOrigin.y = std::max(sel.top + 4, std::min(textOrigin.y, std::max(sel.top + 4, sel.bottom - 40)));
        textFontSize = StrokeValue();
        textColor = color;
        int availW = std::max(160, std::min(520, static_cast<int>(sel.right) - static_cast<int>(textOrigin.x) - 12));
        int boxH = static_cast<int>(textFontSize * 3.6f);
        boxH = std::min(boxH, std::max(44, static_cast<int>(sel.bottom) - static_cast<int>(textOrigin.y) - 8));
        textEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                   WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_LEFT | ES_NOHIDESEL,
                                   textOrigin.x, textOrigin.y, availW, boxH,
                                   hwnd, reinterpret_cast<HMENU>(77), g_hInst, nullptr);
        if (textEdit) {
            textImc = ImmCreateContext();
            if (textImc) {
                ImmSetOpenStatus(textImc, TRUE);
                ImmAssociateContext(textEdit, textImc);
            }
            int lfH = -textFontSize;  // physical pixels, matches GDI+ UnitPixel export size
            HFONT hf = CreateFontW(lfH, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
            SendMessageW(textEdit, WM_SETFONT, reinterpret_cast<WPARAM>(hf), TRUE);
            SetWindowLongPtrW(textEdit, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(hf));
            SetWindowSubclass(textEdit, EditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
            SetFocus(textEdit);
        }
    }

    static LRESULT CALLBACK EditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR refData) {
        Overlay* ov = reinterpret_cast<Overlay*>(refData);
        if (!ov) ov = g_ov;
        // Never DestroyWindow or open modal dialogs inside subclass callbacks; post to parent instead.
        if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
            if (wp == VK_ESCAPE) {
                if (ov && ov->hwnd) PostMessageW(ov->hwnd, WM_TEXT_CANCEL_REQ, 0, 0);
                return 0;
            }
            if (wp == VK_RETURN && !((GetKeyState(VK_SHIFT) | GetAsyncKeyState(VK_SHIFT)) & 0x8000)) {
                if (ov && ov->hwnd) PostMessageW(ov->hwnd, WM_TEXT_COMMIT_REQ, 0, 0);
                return 0;
            }
            if (wp == 'Z' && ((GetKeyState(VK_CONTROL) | GetAsyncKeyState(VK_CONTROL)) & 0x8000)) {
                return DefSubclassProc(hwnd, msg, wp, lp);
            }
            if (wp == 'S' && ((GetKeyState(VK_CONTROL) | GetAsyncKeyState(VK_CONTROL)) & 0x8000)) {
                if (ov && ov->hwnd) PostMessageW(ov->hwnd, WM_TEXT_SAVE_REQ, 0, 0);
                return 0;
            }
        } else if (msg == WM_KILLFOCUS) {
            if (ov && !ov->suppressKillCommit && ov->textEdit == hwnd && ov->hwnd) {
                PostMessageW(ov->hwnd, WM_TEXT_COMMIT_REQ, 0, 0);
            }
            return 0;
        } else if (msg == WM_NCDESTROY) {
            HFONT hf = reinterpret_cast<HFONT>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (hf) { DeleteObject(hf); SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0); }
        }
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    // ---------------- Actions ----------------

    void ExecuteCell(int id) {
        if (id >= TB_COLOR_BASE && id < TB_COLOR_BASE + 6) {
            color = kPalette[id - TB_COLOR_BASE];
            if (textEdit) {
                // Keep committed text style consistent for future inputs.
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if (id >= TB_SIZE_BASE && id < TB_SIZE_BASE + 3) {
            strokeIdx = id - TB_SIZE_BASE;
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        switch (id) {
            case TB_SELECT: tool = T_SELECT; break;
            case TB_RECT: tool = T_RECT; break;
            case TB_ELLIPSE: tool = T_ELLIPSE; break;
            case TB_ARROW: tool = T_ARROW; break;
            case TB_PEN: tool = T_PEN; break;
            case TB_HIGHLIGHT: tool = T_HIGHLIGHT; break;
            case TB_MOSAIC: tool = T_MOSAIC; break;
            case TB_TEXT: tool = T_TEXT; break;
            case TB_UNDO: Undo(); return;
            case TB_PIN: PinToScreen(); return;
            case TB_SAVE: SaveAs(); return;
            case TB_CLOSE: Close(); return;
            case TB_OK: CopyAndClose(); return;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    bool SelectHotkeyTool(WPARAM vk) {
        Tool next;
        switch (vk) {
            case 'V': next = T_SELECT; break;
            case 'R': next = T_RECT; break;
            case 'O': next = T_ELLIPSE; break;
            case 'A': next = T_ARROW; break;
            case 'P': next = T_PEN; break;
            case 'H': next = T_HIGHLIGHT; break;
            case 'M': next = T_MOSAIC; break;
            case 'T': next = T_TEXT; break;
            default: return false;
        }
        tool = next;
        InvalidateRect(hwnd, nullptr, FALSE);
        return true;
    }

    void ShowContextMenu(POINT clientPt) {
        POINT sp = clientPt;
        ClientToScreen(hwnd, &sp);
        HMENU m = CreatePopupMenu();
        AppendMenuW(m, MF_STRING | (HasSel() ? 0 : MF_GRAYED), CTX_COPY, L"完成并复制到剪贴板    Enter");
        AppendMenuW(m, MF_STRING | (HasSel() ? 0 : MF_GRAYED), CTX_SAVE, L"保存为 PNG…    Ctrl+S");
        AppendMenuW(m, MF_STRING | (HasSel() ? 0 : MF_GRAYED), CTX_PIN, L"贴到屏幕");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | (!shapes.empty() ? 0 : MF_GRAYED), CTX_CLEAR, L"清除全部标注");
        AppendMenuW(m, MF_STRING, CTX_RESELECT, L"重新框选");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, CTX_EXIT, L"退出截图    Esc");
        SetForegroundWindow(hwnd);
        int cmd = 0;
        { ModalGuard mg; cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, sp.x, sp.y, 0, hwnd, nullptr); }
        DestroyMenu(m);
        if (!hwnd || !IsWindow(hwnd)) return;
        PostMessageW(hwnd, WM_NULL, 0, 0);
        switch (cmd) {
            case CTX_COPY: CopyAndClose(); break;
            case CTX_SAVE: SaveAs(); break;
            case CTX_PIN: PinToScreen(); break;
            case CTX_CLEAR: ClearAnnotations(); break;
            case CTX_RESELECT:
                CancelTextEdit();
                hasSel = false; shapes.clear(); RebuildLayer();
                InvalidateRect(hwnd, nullptr, FALSE);
                break;
            case CTX_EXIT: Close(); break;
        }
    }

    // ---------------- Painting ----------------

    void DrawBadge(Graphics& g, RECT r, const std::wstring& label, bool accentFill) {
        float s = scale;
        REAL fs = 12.5f * s;
        REAL tw = 0;
        {
            FontFamily fam(L"Microsoft YaHei UI");
            Font f(&fam, fs, FontStyleBold, UnitPixel);
            StringFormat fmt(StringFormat::GenericTypographic());
            RectF b; g.MeasureString(label.c_str(), -1, &f, PointF(0, 0), &fmt, &b);
            tw = b.Width;
        }
        REAL bw = tw + 20 * s, bh = 25 * s;
        REAL bx = r.left, by = r.top - bh - 6 * s;
        if (by < 4) by = r.top + 6 * s;
        FillRound(g, RectF(bx, by, bw, bh), 5 * s,
                  accentFill ? GColor(CLR_ACCENT) : Color(230, 30, 30, 32));
        DrawTextBox(g, label, fs, Color(255, 255, 255, 255), RectF(bx, by - 0.5f, bw, bh),
                    StringAlignmentCenter, FontStyleBold);
    }

    void DrawMagnifier(Graphics& g, POINT p) {
        float s = std::max(1.0f, std::min(1.5f, scale));
        const int N = 13, half = N / 2, cell = static_cast<int>(12 * s);
        int inner = N * cell;
        int bw = inner + static_cast<int>(24 * s);
        int bh = inner + static_cast<int>(82 * s);
        int bx = p.x + static_cast<int>(26 * s), by = p.y + static_cast<int>(24 * s);
        if (bx + bw > vw - 6) bx = p.x - bw - static_cast<int>(26 * s);
        if (by + bh > vh - 6) by = p.y - bh - static_cast<int>(24 * s);
        bx = std::max(6, std::min(bx, vw - bw - 6));
        by = std::max(6, std::min(by, vh - bh - 6));

        FillRound(g, RectF(static_cast<REAL>(bx) + 2, static_cast<REAL>(by) + 4, static_cast<REAL>(bw), static_cast<REAL>(bh)),
                  10 * s, Color(80, 0, 0, 0));
        FillRound(g, RectF(static_cast<REAL>(bx), static_cast<REAL>(by), static_cast<REAL>(bw), static_cast<REAL>(bh)),
                  10 * s, Color(245, 28, 29, 32));
        Pen outline(Color(85, 255, 255, 255), 1.0f);
        StrokeRound(g, RectF(static_cast<REAL>(bx), static_cast<REAL>(by), static_cast<REAL>(bw), static_cast<REAL>(bh)), 10 * s, outline);

        int ix = bx + static_cast<int>(12 * s), iy = by + static_cast<int>(12 * s);
        for (int j = 0; j < N; ++j) {
            for (int i = 0; i < N; ++i) {
                COLORREF c = cap.PixelAt(p.x + (i - half), p.y + (j - half));
                SolidBrush b(GColor(c));
                g.FillRectangle(&b, ix + i * cell, iy + j * cell, cell, cell);
            }
        }
        Pen gridPen(Color(32, 255, 255, 255), 1.0f);
        for (int i = 1; i < N; ++i) {
            g.DrawLine(&gridPen, ix + i * cell, iy, ix + i * cell, iy + inner);
            g.DrawLine(&gridPen, ix, iy + i * cell, ix + inner, iy + i * cell);
        }
        Pen centerPen(GColor(CLR_ACCENT), 2.0f);
        g.DrawRectangle(&centerPen, ix + half * cell - 1, iy + half * cell - 1, cell + 2, cell + 2);

        COLORREF center = cap.PixelAt(p.x, p.y);
        wchar_t hex[16]; swprintf_s(hex, L"#%02X%02X%02X", GetRValue(center), GetGValue(center), GetBValue(center));
        wchar_t coords[64]; swprintf_s(coords, L"X %d   Y %d", vx + p.x, vy + p.y);
        int infoY = iy + inner + static_cast<int>(8 * s);
        SolidBrush swb(GColor(center));
        REAL sw = 16 * s;
        g.FillRectangle(&swb, static_cast<REAL>(bx + 12 * s), static_cast<REAL>(infoY + 2 * s), sw, sw);
        DrawTextBox(g, hex, 12.5f * s, Color(245, 245, 245, 245),
                    RectF(static_cast<REAL>(bx + 34 * s), static_cast<REAL>(infoY),
                          static_cast<REAL>(bw - 42 * s), 22 * s), StringAlignmentNear, FontStyleBold);
        DrawTextBox(g, coords, 12.0f * s, Color(195, 205, 210, 210),
                    RectF(static_cast<REAL>(bx + 12 * s), static_cast<REAL>(infoY + 23 * s),
                          static_cast<REAL>(bw - 24 * s), 22 * s), StringAlignmentNear);
    }

    void Render() {
        if (!hwnd || !memDC) return;
        HDC hdc = GetDC(hwnd);
        if (!hdc) return;

        BitBlt(memDC, 0, 0, vw, vh, cap.dimDC, 0, 0, SRCCOPY);
        bool brightCandidate = (!hasSel && dragMode == DM_NONE && hoverWin >= 0 && hoverWin < static_cast<int>(wins.size()));
        if (HasSel()) {
            BitBlt(memDC, sel.left, sel.top, RectW(sel), RectH(sel), cap.srcDC, sel.left, sel.top, SRCCOPY);
        } else if (brightCandidate) {
            RECT r = wins[hoverWin].localRc;
            BitBlt(memDC, r.left, r.top, RectW(r), RectH(r), cap.srcDC, r.left, r.top, SRCCOPY);
        }

        {
            Graphics g(memDC);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
            float s = scale;

            // Subtle full-screen crosshair while hovering.
            if (!HasSel() && mouse.x >= 0 && mouse.y >= 0 && mouse.x < vw && mouse.y < vh) {
                Pen cp(Color(100, 7, 193, 96), 1.0f);
                g.DrawLine(&cp, 0, mouse.y, vw, mouse.y);
                g.DrawLine(&cp, mouse.x, 0, mouse.x, vh);
            }

            // Committed annotation layer (clipped to current selection).
            if (HasSel() && layerBmp) {
                GraphicsState st = g.Save();
                g.SetClip(RectF(static_cast<REAL>(sel.left), static_cast<REAL>(sel.top),
                                static_cast<REAL>(RectW(sel)), static_cast<REAL>(RectH(sel))));
                int dx = (dragMode == DM_MOVE) ? (sel.left - origSel.left) : 0;
                int dy = (dragMode == DM_MOVE) ? (sel.top - origSel.top) : 0;
                g.TranslateTransform(static_cast<REAL>(dx), static_cast<REAL>(dy));
                g.DrawImage(layerBmp.get(), 0, 0, vw, vh);
                g.Restore(st);
            }

            // In-progress annotation preview.
            if (drawingShape && HasSel()) {
                Shape es = EffectiveShape();
                RenderShape(g, es, 0.0f, 0.0f,
                            RectF(static_cast<REAL>(sel.left), static_cast<REAL>(sel.top),
                                  static_cast<REAL>(RectW(sel)), static_cast<REAL>(RectH(sel))), cap);
            }

            // Candidate window highlight.
            if (brightCandidate) {
                RECT r = wins[hoverWin].localRc;
                Pen bp(GColor(CLR_ACCENT), 2.0f);
                g.DrawRectangle(&bp, r.left, r.top, RectW(r), RectH(r));
                std::wstring lbl = std::to_wstring(RectW(r)) + L" × " + std::to_wstring(RectH(r));
                DrawBadge(g, r, lbl, true);
            }

            // Selection frame, size badge and handles.
            if (HasSel()) {
                Pen bp(GColor(CLR_ACCENT), 2.0f);
                g.DrawRectangle(&bp, sel.left, sel.top, RectW(sel), RectH(sel));
                std::wstring lbl = std::to_wstring(RectW(sel)) + L" × " + std::to_wstring(RectH(sel));
                DrawBadge(g, sel, lbl, true);

                if (dragMode == DM_NONE) {
                    int hs = std::max(6, static_cast<int>(8 * s));
                    int l = sel.left, t = sel.top, r = sel.right, b = sel.bottom;
                    int cx = (l + r) / 2, cy = (t + b) / 2;
                    POINT pts[8] = {{l, t}, {cx, t}, {r, t}, {r, cy}, {r, b}, {cx, b}, {l, b}, {l, cy}};
                    SolidBrush wb(Color(255, 255, 255, 255));
                    Pen hp(GColor(CLR_ACCENT), 1.5f);
                    for (auto& p : pts) {
                        g.FillRectangle(&wb, p.x - hs / 2, p.y - hs / 2, hs, hs);
                        g.DrawRectangle(&hp, p.x - hs / 2, p.y - hs / 2, hs, hs);
                    }
                }

                if (dragMode == DM_NONE && !drawingShape && !textEdit) {
                    ToolbarLayout tb = BuildToolbar();
                    if (tb.hasOpt) {
                        RectF optR(static_cast<REAL>(tb.optBar.left), static_cast<REAL>(tb.optBar.top),
                                   static_cast<REAL>(RectW(tb.optBar)), static_cast<REAL>(RectH(tb.optBar)));
                        FillRound(g, RectF(optR.X, optR.Y + 3 * s, optR.Width, optR.Height), 10 * s, Color(50, 0, 0, 0));
                        FillRound(g, optR, 10 * s, Color(240, 38, 39, 43));
                        Pen op(Color(55, 255, 255, 255), 1.0f); StrokeRound(g, optR, 10 * s, op);

                        int cy = tb.optBar.top + RectH(tb.optBar) / 2;
                        // separator in options bar
                        Pen optSepPen(Color(60, 255, 255, 255), 1.0f);
                        int sepX = tb.optBar.left + static_cast<int>(206 * s);
                        g.DrawLine(&optSepPen, sepX, tb.optBar.top + static_cast<int>(9 * s), sepX, tb.optBar.bottom - static_cast<int>(9 * s));

                        for (int i = 0; i < 6; ++i) {
                            int ox = tb.optBar.left + static_cast<int>((28 + i * 32) * s);
                            REAL rr = (color == kPalette[i]) ? 9.5f * s : 7.5f * s;
                            if (color == kPalette[i]) {
                                Pen ring(GColor(kPalette[i]), 1.5f);
                                g.DrawEllipse(&ring, ox - 12 * s, cy - 12 * s, 24 * s, 24 * s);
                            }
                            SolidBrush cb(GColor(kPalette[i]));
                            g.FillEllipse(&cb, ox - rr, cy - rr, rr * 2, rr * 2);
                            if (kPalette[i] == CLR_WHITE) {
                                Pen wp(Color(110, 0, 0, 0), 1.0f);
                                g.DrawEllipse(&wp, ox - rr, cy - rr, rr * 2, rr * 2);
                            }
                        }
                        for (int i = 0; i < 3; ++i) {
                            int ox = tb.optBar.left + static_cast<int>((222 + i * 38) * s);
                            if (strokeIdx == i) {
                                FillRound(g, RectF(ox - 15 * s, cy - 14 * s, 30 * s, 28 * s), 7 * s, Color(55, 255, 255, 255));
                            }
                            REAL dotR = (i == 0 ? 3.5f : (i == 1 ? 5.0f : 7.0f)) * s;
                            SolidBrush db(Color(strokeIdx == i ? 255 : 175, strokeIdx == i ? 7 : 235,
                                               strokeIdx == i ? 193 : 235, strokeIdx == i ? 96 : 235));
                            if (tool == T_TEXT) {
                                REAL fs[3] = {13, 17, 21};
                                DrawTextBox(g, L"A", fs[i] * s, Color(255, strokeIdx == i ? 7 : 235,
                                              strokeIdx == i ? 193 : 235, strokeIdx == i ? 96 : 235),
                                            RectF(ox - 16 * s, cy - 15 * s, 32 * s, 30 * s), StringAlignmentCenter, FontStyleBold);
                            } else {
                                g.FillEllipse(&db, ox - dotR, cy - dotR, dotR * 2, dotR * 2);
                            }
                        }
                    }

                    RectF barR(static_cast<REAL>(tb.bar.left), static_cast<REAL>(tb.bar.top),
                               static_cast<REAL>(RectW(tb.bar)), static_cast<REAL>(RectH(tb.bar)));
                    FillRound(g, RectF(barR.X, barR.Y + 5 * s, barR.Width, barR.Height), 12 * s, Color(45, 0, 0, 0));
                    FillRound(g, RectF(barR.X, barR.Y + 2 * s, barR.Width, barR.Height), 12 * s, Color(45, 0, 0, 0));
                    FillRound(g, barR, 12 * s, Color(242, 38, 39, 43));
                    Pen bpen(Color(55, 255, 255, 255), 1.0f);
                    StrokeRound(g, barR, 12 * s, bpen);

                    Pen sepPen(Color(60, 255, 255, 255), 1.0f);
                    for (int sepX : tb.seps) {
                        g.DrawLine(&sepPen, static_cast<REAL>(sepX), static_cast<REAL>(tb.bar.top) + 13 * s, static_cast<REAL>(sepX), static_cast<REAL>(tb.bar.bottom) - 13 * s);
                    }

                    POINT cursorPt = mouse;
                    RECT hoverRc{};
                    int hoverCell = HitCell(cursorPt, &hoverRc);
                    int curToolTbId = TB_SELECT + static_cast<int>(tool);
                    for (auto& kv : tb.cells) {
                        int id = kv.first;
                        if (id >= TB_COLOR_BASE) continue;
                        RECT r = kv.second;
                        float cx = (r.left + r.right) * 0.5f, cy = (r.top + r.bottom) * 0.5f;
                        if (id == TB_OK) {
                            Color bg = (pressedCell == id) ? Color(255, 5, 155, 76) :
                                       ((hoverCell == id) ? Color(255, 14, 214, 110) : GColor(CLR_ACCENT));
                            FillRound(g, RectF(cx - 18 * s, cy - 17 * s, 36 * s, 34 * s), 9 * s, bg);
                            DrawToolIcon(g, id, cx, cy, s, Color(255, 255, 255, 255), false);
                            continue;
                        }
                        bool active = (id == curToolTbId && tool != T_SELECT) || (id == TB_SELECT && tool == T_SELECT);
                        bool hovered = (hoverCell == id);
                        if (active) {
                            FillRound(g, RectF(cx - 19 * s, cy - 18 * s, 38 * s, 36 * s), 9 * s, GColor(CLR_ACCENT));
                        } else if (hovered && id != TB_UNDO) {
                            Color hc = (id == TB_CLOSE) ? Color(70, 250, 81, 81) : Color(32, 255, 255, 255);
                            if (pressedCell == id) hc = Color(58, 255, 255, 255);
                            FillRound(g, RectF(cx - 19 * s, cy - 18 * s, 38 * s, 36 * s), 9 * s, hc);
                        }
                        bool dis = (id == TB_UNDO && shapes.empty());
                        Color ic = dis ? Color(95, 225, 225, 225)
                                       : (active ? Color(255, 255, 255, 255) : Color(232, 232, 235, 235));
                        DrawToolIcon(g, id, cx, cy, s, ic, active);
                    }

                    // Tooltips for toolbar controls.
                    std::wstring tip;
                    if (hoverCell >= TB_COLOR_BASE && hoverCell < TB_COLOR_BASE + 6) tip = L"标注颜色";
                    else if (hoverCell >= TB_SIZE_BASE && hoverCell < TB_SIZE_BASE + 3) {
                        if (tool == T_TEXT) tip = (hoverCell == TB_SIZE_BASE) ? L"字号：小" : ((hoverCell == TB_SIZE_BASE + 1) ? L"字号：中" : L"字号：大");
                        else tip = (hoverCell == TB_SIZE_BASE) ? L"粗细：细" : ((hoverCell == TB_SIZE_BASE + 1) ? L"粗细：中" : L"粗细：粗");
                    } else tip = ToolTipText(hoverCell);
                    if (!tip.empty() && hoverCell != 0) {
                        REAL tw = MeasureTextW(g, tip, 12.5f * s) + 24 * s;
                        REAL tx = (hoverRc.left + hoverRc.right) * 0.5f - tw * 0.5f;
                        tx = std::max(8.0f * s, std::min(tx, vw - tw - 8.0f * s));
                        REAL ty = tb.hasOpt ? (tb.optBar.top - 34 * s) : (tb.bar.top - 34 * s);
                        if (ty < 6 * s) ty = tb.bar.bottom + 6 * s;
                        FillRound(g, RectF(tx, ty, tw, 28 * s), 6 * s, Color(245, 24, 24, 27));
                        DrawTextBox(g, tip, 12.5f * s, Color(245, 245, 245, 245), RectF(tx, ty, tw, 28 * s));
                    }
                }
            }

            // Compact keyboard shortcut bar at top center.
            {
                std::wstring hint = HasSel()
                    ? L"Enter 复制   Ctrl+S 保存   Ctrl+Z 撤销   V/R/O/A/P/H/M/T 工具   滚轮调粗细   Esc 退出"
                    : L"拖拽框选   ·   单击窗口自动识别   ·   滚轮调画笔粗细   ·   右键菜单   ·   Esc 退出";
                REAL fs = 12.0f * s;
                REAL tw = MeasureTextW(g, hint, fs) + 28 * s;
                REAL hx = (vw - tw) * 0.5f;
                REAL hy = 10 * s;
                FillRound(g, RectF(hx, hy + 2 * s, tw, 30 * s), 15 * s, Color(50, 0, 0, 0));
                FillRound(g, RectF(hx, hy, tw, 30 * s), 15 * s, Color(205, 28, 29, 32));
                DrawTextBox(g, hint, fs, Color(238, 238, 240, 240), RectF(hx, hy, tw, 30 * s));
            }

            // Save/operation toast (never appears in exported image).
            if (!toast.empty() && static_cast<long long>(toastUntil) - static_cast<long long>(GetTickCount()) > 0) {
                REAL fs = 13.0f * s;
                REAL tw = MeasureTextW(g, toast, fs, FontStyleBold) + 34 * s;
                REAL tx = (vw - tw) * 0.5f;
                REAL ty = 50 * s;
                FillRound(g, RectF(tx, ty, tw, 36 * s), 18 * s, Color(242, 7, 165, 84));
                DrawTextBox(g, toast, fs, Color(255, 255, 255, 255), RectF(tx, ty, tw, 36 * s), StringAlignmentCenter, FontStyleBold);
            }

            // Pixel magnifier before and during initial region selection.
            if (!textEdit && (!HasSel() || dragMode == DM_NEW)) {
                DrawMagnifier(g, mouse);
            }
        }

        BitBlt(hdc, 0, 0, vw, vh, memDC, 0, 0, SRCCOPY);
        ReleaseDC(hwnd, hdc);
    }

    // ---------------- Mouse & keyboard ----------------

    static POINT ClientPoint(LPARAM lp) {
        return POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    }

    POINT ClampPoint(POINT p) const {
        p.x = std::max(0, std::min(vw - 1, static_cast<int>(p.x)));
        p.y = std::max(0, std::min(vh - 1, static_cast<int>(p.y)));
        return p;
    }

    void OnLeftDown(POINT pt, bool dblclk) {
        pt = ClampPoint(pt);
        mouse = pt;

        if (HasSel()) {
            // Toolbar controls take priority even in fallback layouts overlapping the selection.
            int cell = HitCell(pt);
            if (cell != 0) {
                pressedCell = cell;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                return;
            }
            if (PtInRectL(pt, BuildToolbar().bar) || tbOptContains(pt)) return;

            if (dblclk && PtInRectL(pt, sel)) {
                if (tool == T_SELECT) {
                    closeOnNextUp = true;
                    return;
                }
                if (tool == T_TEXT) {
                    if (!textEdit) BeginTextEdit(pt);
                    return;
                }
            }

            int h = HitHandle(pt);
            if (h >= 0) {
                dragMode = DM_RESIZE;
                resizeHandle = h;
                origSel = sel;
                dragStart = pt;
                SetCapture(hwnd);
                return;
            }
            if (PtInRectL(pt, sel)) {
                if (tool == T_SELECT) {
                    dragMode = DM_MOVE;
                    origSel = sel;
                    dragStart = pt;
                    SetCapture(hwnd);
                } else if (tool == T_TEXT) {
                    BeginTextEdit(pt);
                } else {
                    CommitTextEdit();
                    drawingShape = true;
                    curShape = Shape{};
                    curShape.type = static_cast<ShapeType>(tool - 1); // T_RECT=1 -> S_RECT=0
                    curShape.color = color;
                    curShape.stroke = StrokeValue();
                    curShape.pts.push_back(pt);
                    curShape.pts.push_back(pt);
                    SetCapture(hwnd);
                }
                return;
            }
        }

        // Start new selection.
        CommitTextEdit();
        shapes.clear();
        RebuildLayer();
        hasSel = true;
        sel = MakeRectL(pt.x, pt.y, 1, 1);
        dragMode = DM_NEW;
        origSel = sel;
        dragStart = pt;
        SetCapture(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    bool tbOptContains(POINT pt) const {
        ToolbarLayout tb = BuildToolbar();
        return tb.hasOpt && PtInRectL(pt, tb.optBar);
    }

    void OnMouseMove(POINT rawPt) {
        POINT pt = ClampPoint(rawPt);
        mouse = pt;
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tme);

        if (dragMode == DM_NEW) {
            sel = NormalizeRectL(dragStart.x, dragStart.y, pt.x, pt.y);
            hasSel = true;
        } else if (dragMode == DM_MOVE) {
            int dx = pt.x - dragStart.x, dy = pt.y - dragStart.y;
            dx = std::max(-static_cast<int>(origSel.left), std::min(vw - static_cast<int>(origSel.right), dx));
            dy = std::max(-static_cast<int>(origSel.top), std::min(vh - static_cast<int>(origSel.bottom), dy));
            sel = MakeRectL(origSel.left + dx, origSel.top + dy, RectW(origSel), RectH(origSel));
        } else if (dragMode == DM_RESIZE) {
            int l = origSel.left, t = origSel.top, r = origSel.right, b = origSel.bottom;
            int minS = 12;
            switch (resizeHandle) {
                case 0: l += (pt.x - dragStart.x); t += (pt.y - dragStart.y); break;
                case 1: t += (pt.y - dragStart.y); break;
                case 2: r += (pt.x - dragStart.x); t += (pt.y - dragStart.y); break;
                case 3: r += (pt.x - dragStart.x); break;
                case 4: r += (pt.x - dragStart.x); b += (pt.y - dragStart.y); break;
                case 5: b += (pt.y - dragStart.y); break;
                case 6: l += (pt.x - dragStart.x); b += (pt.y - dragStart.y); break;
                case 7: l += (pt.x - dragStart.x); break;
            }
            if (resizeHandle == 0 || resizeHandle == 6 || resizeHandle == 7) l = std::min(l, r - minS);
            if (resizeHandle == 2 || resizeHandle == 3 || resizeHandle == 4) r = std::max(r, l + minS);
            if (resizeHandle == 0 || resizeHandle == 1 || resizeHandle == 2) t = std::min(t, b - minS);
            if (resizeHandle == 4 || resizeHandle == 5 || resizeHandle == 6) b = std::max(b, t + minS);
            l = std::max(0, std::min(l, vw - 1)); r = std::max(l + 1, std::min(r, vw));
            t = std::max(0, std::min(t, vh - 1)); b = std::max(t + 1, std::min(b, vh));
            sel = {l, t, r, b};
        } else if (drawingShape) {
            if (curShape.type == S_PEN || curShape.type == S_HIGHLIGHT || curShape.type == S_MOSAIC) {
                POINT last = curShape.pts.back();
                if (std::abs(pt.x - last.x) + std::abs(pt.y - last.y) >= 2) curShape.pts.push_back(pt);
            } else if (curShape.pts.size() >= 2) {
                curShape.pts[1] = pt;
            }
        } else if (hoverWin != FindWindowAt(pt)) {
            hoverWin = FindWindowAt(pt);
        }
        SetCursorFor(pt);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void OnLeftUp(POINT pt) {
        pt = ClampPoint(pt);
        ReleaseMyCapture();

        if (closeOnNextUp) {
            closeOnNextUp = false;
            CopyAndClose();
            return;
        }

        if (pressedCell != 0) {
            int id = pressedCell;
            pressedCell = 0;
            int hit = HitCell(pt);
            if (hit == id) ExecuteCell(id);
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }

        if (dragMode == DM_NEW) {
            int w = RectW(sel), h = RectH(sel);
            if (w < 4 && h < 4) {
                int cand = FindWindowAt(pt);
                if (cand >= 0) sel = ClampRectToSize(wins[cand].localRc, vw, vh);
                else hasSel = false;
            }
            if (hasSel) sel = ClampRectToSize(sel, vw, vh);
            dragMode = DM_NONE;
        } else if (dragMode == DM_MOVE) {
            OffsetAllShapes(sel.left - origSel.left, sel.top - origSel.top);
            RebuildLayer();
            dragMode = DM_NONE;
        } else if (dragMode == DM_RESIZE) {
            dragMode = DM_NONE;
        }

        if (drawingShape) {
            Shape s = EffectiveShape();
            drawingShape = false;
            bool valid = false;
            if (s.type == S_RECT || s.type == S_ELLIPSE || s.type == S_ARROW) {
                valid = (std::abs(s.pts[1].x - s.pts[0].x) >= 2 || std::abs(s.pts[1].y - s.pts[0].y) >= 2);
            } else {
                valid = true;
            }
            if (valid) {
                shapes.push_back(s);
                RenderShape(*layerG, s, 0.0f, 0.0f,
                            RectF(sel.left, sel.top, static_cast<REAL>(RectW(sel)), static_cast<REAL>(RectH(sel))), cap);
                layerG->ResetClip();
            }
        }
        SetCursorFor(pt);
        InvalidateRect(hwnd, nullptr, FALSE);
    }

    void OnRightUp(POINT pt) {
        if (drawingShape || dragMode != DM_NONE) return;
        if (HasSel() && PtInRectL(pt, sel)) ShowContextMenu(pt);
        else Close();
    }

    void OnKeyDown(WPARAM vk) {
        if (textEdit && GetFocus() == textEdit) return;
        bool ctrl = ((GetKeyState(VK_CONTROL) | GetAsyncKeyState(VK_CONTROL)) & 0x8000) != 0;
        if (vk == VK_ESCAPE) {
            if (textEdit) { CancelTextEdit(); return; }
            Close(); return;
        }
        if (ctrl && (vk == 'Z' || vk == VK_BACK)) { Undo(); return; }
        if (vk == VK_RETURN) { CopyAndClose(); return; }
        if (ctrl && (vk == 'S')) { SaveAs(); return; }
        if (vk == VK_DELETE && !shapes.empty()) { Undo(); return; }
        if (!ctrl && SelectHotkeyTool(vk)) return;
    }

    void Cleanup() {
        closing = true;
        if (textEdit) { CancelTextEdit(); }
        if (textImc) { ImmDestroyContext(textImc); textImc = nullptr; }
        ReleaseMyCapture();
        layerG.reset();
        layerBmp.reset();
        if (memDC) {
            if (memOld) SelectObject(memDC, memOld);
            DeleteDC(memDC); memDC = nullptr; memOld = nullptr;
        }
        if (memBmp) { DeleteObject(memBmp); memBmp = nullptr; }
        cap.Release();
        shapes.clear();
        wins.clear();
        hasSel = false; drawingShape = false; dragMode = DM_NONE;
    }

    bool Start() {
        vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
        vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
        vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (!cap.Capture()) return false;

        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kOverlayClass,
                               L"轻截图 ShotKey", WS_POPUP, vx, vy, vw, vh,
                               nullptr, nullptr, g_hInst, this);
        if (!hwnd) { cap.Release(); return false; }
        ImmAssociateContext(hwnd, nullptr);  // keep R/O/A/T/Ctrl+Z free from IME interception
        g_ov = this;
        vx = cap.vx; vy = cap.vy; vw = cap.w; vh = cap.h;
        SetWindowPos(hwnd, nullptr, vx, vy, vw, vh, SWP_NOZORDER | SWP_NOACTIVATE);

        POINT sp{}; GetCursorPos(&sp);
        mouse = {sp.x - vx, sp.y - vy};
        UINT dpi = GetDpiForWindow(hwnd);
        if (dpi >= 96 && dpi <= 384) scale = static_cast<float>(dpi) / 96.0f;

        HDC screen = GetDC(hwnd);
        HBITMAP bmp = CreateCompatibleBitmap(screen, vw, vh);
        memDC = CreateCompatibleDC(screen);
        memOld = SelectObject(memDC, bmp);
        memBmp = bmp;
        ReleaseDC(hwnd, screen);

        InitLayer();
        wins = EnumerateCandidates(vx, vy, vw, vh);
        hoverWin = FindWindowAt(mouse);

        ShowWindow(hwnd, SW_SHOW);
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        BringWindowToTop(hwnd);
        DWORD fgThread = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
        DWORD myThread = GetCurrentThreadId();
        if (fgThread != myThread) {
            AttachThreadInput(myThread, fgThread, TRUE);
            SetForegroundWindow(hwnd);
            SetActiveWindow(hwnd);
            SetFocus(hwnd);
            AttachThreadInput(myThread, fgThread, FALSE);
        } else {
            SetForegroundWindow(hwnd);
            SetFocus(hwnd);
        }
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        SetTimer(hwnd, TIMER_CURSOR, 250, nullptr);
        InvalidateRect(hwnd, nullptr, FALSE);
        return true;
    }

    void Close() {
        if (hwnd) DestroyWindow(hwnd);
    }

    static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Overlay* o = reinterpret_cast<Overlay*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            o = static_cast<Overlay*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(o));
            o->hwnd = h;
            ImmAssociateContext(h, nullptr);
        }
        if (o) {
            switch (msg) {
                case WM_ERASEBKGND: return 1;
                case WM_PAINT: {
                    PAINTSTRUCT ps;
                    BeginPaint(h, &ps);
                    o->Render();
                    EndPaint(h, &ps);
                    return 0;
                }
                case WM_SETCURSOR:
                    if (LOWORD(lp) == HTCLIENT) { o->SetCursorFor(o->mouse); return TRUE; }
                    break;
                case WM_MOUSEMOVE: o->OnMouseMove(ClientPoint(lp)); return 0;
                case WM_MOUSELEAVE:
                    o->hoverWin = -1;
                    InvalidateRect(h, nullptr, FALSE);
                    return 0;
                case WM_LBUTTONDOWN:
                    if (!textFocusOn(o)) SetFocus(h);
                    o->OnLeftDown(ClientPoint(lp), false); return 0;
                case WM_LBUTTONDBLCLK: o->OnLeftDown(ClientPoint(lp), true); return 0;
                case WM_LBUTTONUP: o->OnLeftUp(ClientPoint(lp)); return 0;
                case WM_RBUTTONUP: o->OnRightUp(ClientPoint(lp)); return 0;
                case WM_MBUTTONUP:
                    if (o->HasSel()) o->PinToScreen();
                    return 0;
                case WM_MOUSEWHEEL:
                    if (o->HasSel() && o->HasOptBar() && !o->textEdit) {
                        int d = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1;
                        o->strokeIdx = std::max(0, std::min(2, o->strokeIdx + d));
                        InvalidateRect(h, nullptr, FALSE);
                    }
                    return 0;
                case WM_KEYDOWN: o->OnKeyDown(wp); return 0;
                case WM_SYSKEYDOWN:
                    if (wp == VK_F10) return 0;
                    if (wp == VK_F4) { o->Close(); return 0; }  // Alt+F4 closes screenshot cleanly
                    // User may still be releasing Alt from Alt+A when pressing R/O/A etc.
                    o->OnKeyDown(wp);
                    return 0;
                case WM_CAPTURECHANGED:
                    if (!o->internalRelease) {
                        if (o->dragMode == DM_MOVE) o->sel = o->origSel;
                        o->dragMode = DM_NONE;
                        o->drawingShape = false;
                        o->pressedCell = 0;
                        o->closeOnNextUp = false;
                        o->RebuildLayer();
                        InvalidateRect(h, nullptr, FALSE);
                    }
                    return 0;
                case WM_TEXT_COMMIT_REQ:
                    if (o->textEdit) {
                        o->CommitTextEdit();
                        if (o->hwnd && !o->closing) SetFocus(o->hwnd);
                    }
                    return 0;
                case WM_TEXT_CANCEL_REQ:
                    if (o->textEdit) {
                        o->CancelTextEdit();
                        if (o->hwnd && !o->closing) SetFocus(o->hwnd);
                    }
                    return 0;
                case WM_TEXT_SAVE_REQ:
                    o->CommitTextEdit();
                    if (o->hwnd) { SetFocus(o->hwnd); o->SaveAs(); }
                    return 0;
                case WM_SYSKEYUP:
                    if (wp == VK_MENU) return 0;
                    break;
                case WM_SYSCHAR: return 0;
                case WM_CHAR:
                    // Suppress Alt+letter menu beep while overlay has focus.
                    if (o->HasSel()) return 0;
                    break;
                case WM_TIMER:
                    if (wp == TIMER_TOAST) {
                        if (GetTickCount() >= o->toastUntil) {
                            KillTimer(h, TIMER_TOAST);
                            o->toast.clear();
                        }
                        InvalidateRect(h, nullptr, FALSE);
                    } else if (wp == TIMER_CURSOR) {
                        // Keep overlay above desktop widgets without stealing focus.
                        if (IsWindowEnabled(h)) {
                            SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                        }
                    }
                    return 0;
                case WM_CLOSE:
                    DestroyWindow(h);  // Cleanup runs once in WM_NCDESTROY
                    return 0;
                case WM_NCDESTROY: {
                    Overlay* dying = o;
                    if (o->hwnd) { o->Cleanup(); o->hwnd = nullptr; }
                    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
                    PostMessageW(g_msgHwnd, WM_DELETE_OVERLAY_CHECK, reinterpret_cast<WPARAM>(dying), 0);
                    return 0;
                }
            }
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    static bool textFocusOn(Overlay* o) { return o && o->textEdit && GetFocus() == o->textEdit; }
};

// ---------------------------------------------------------------------------
// Hotkeys, tray, and main message window
// ---------------------------------------------------------------------------

LRESULT CALLBACK LowLevelKeyProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode == HC_ACTION && g_kbHook) {
        KBDLLHOOKSTRUCT* k = reinterpret_cast<KBDLLHOOKSTRUCT*>(lp);
        bool isDown = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
        bool isUp = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
        if (isDown && k->vkCode == static_cast<DWORD>(g_hookVk) && !(k->flags & LLKHF_INJECTED)) {
            bool altDown = (k->flags & LLKHF_ALTDOWN) != 0;
            bool ctrlDown = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shiftDown = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            bool winDown = (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 || (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0;
            bool matchMod = (altDown == ((g_hookMods & MOD_ALT) != 0)) &&
                            (ctrlDown == ((g_hookMods & MOD_CONTROL) != 0)) && !shiftDown && !winDown;
            if (matchMod) {
                if (!g_hookDown) {
                    g_hookDown = true;
                    g_hookSuppressUp = true;
                    PostMessageW(g_msgHwnd, WM_TRIGGER_SHOT, 0, 0);
                }
                return 1;  // also suppress auto-repeat while held
            }
        } else if (isUp && k->vkCode == static_cast<DWORD>(g_hookVk)) {
            bool wasChordDown = g_hookDown;
            g_hookDown = false;
            if (g_hookSuppressUp || wasChordDown) {
                g_hookSuppressUp = false;
                return 1;
            }
        }
    }
    return CallNextHookEx(g_kbHook, nCode, wp, lp);
}

bool RegisterGlobalHotkey() {
    if (g_msgHwnd) {
        UnregisterHotKey(g_msgHwnd, HOTKEY_ID);
        if (g_kbHook) { UnhookWindowsHookEx(g_kbHook); g_kbHook = nullptr; }
    }
    int mode = IniInt(L"HotKeyMode", 0);
    UINT mods = 0, vk = 'A';
    std::wstring label;
    GetHotkeySpec(mode, mods, vk, label);
    if (RegisterHotKey(g_msgHwnd, HOTKEY_ID, mods | MOD_NOREPEAT, vk)) return true;

    // Fallback for occupied Alt+A (e.g. WeChat running): low-level hook wins the chord.
    g_hookVk = static_cast<int>(vk);
    g_hookMods = static_cast<int>(mods);
    g_hookSuppressUp = false;
    g_hookDown = false;
    g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyProc, g_hInst, 0);
    return g_kbHook != nullptr;
}

void ToggleOverlay() {
    if (g_ov && g_ov->hwnd) {
        if (!IsWindowEnabled(g_ov->hwnd)) return;  // modal Save As dialog is open
        g_ov->Close();
        return;
    }
    Overlay* next = new Overlay();
    if (!next->Start()) {
        MessageBoxW(nullptr, L"无法捕获当前屏幕画面。", L"轻截图 ShotKey", MB_ICONERROR | MB_OK);
        delete next;
        return;
    }
    g_ov = next;
}

void DrainPendingDeletes() {
    if (g_modalDepth > 0 || g_pendingDeletes.empty()) return;
    std::vector<Overlay*> items;
    items.swap(g_pendingDeletes);
    for (Overlay* p : items) {
        if (g_ov == p) g_ov = nullptr;
        delete p;
    }
}

void RequestDeferredFlush() {
    if (g_msgHwnd) SetTimer(g_msgHwnd, TIMER_DEFER_MSG, 120, nullptr);
}

void RequestShotToggle() {
    if (g_modalDepth > 0) {
        g_pendingShotToggle = true;
        RequestDeferredFlush();
    } else {
        ToggleOverlay();
    }
}

void UpdateTrayIconText() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_msgHwnd;
    nid.uID = 1;
    nid.uFlags = NIF_TIP;
    wcsncpy_s(nid.szTip, UniqueHotkeyToolTip().c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void ShowHotkeyHelp(HWND owner) {
    std::wstring hk = CurrentHotkeyLabel();
    std::wstring msg =
        L"轻截图 ShotKey — 类微信截图工具\n\n"
        L"• " + hk + L"：开始截图（再按一次取消）；点击托盘图标也可截图\n"
        L"• 拖拽框选区域；鼠标悬停窗口时单击自动选中该窗口\n"
        L"• 双击选区内部或按 Enter：完成并复制到剪贴板\n"
        L"• Ctrl+S：另存为 PNG；右键选区：更多操作\n"
        L"• 工具快捷键：V 选择移动 / R 矩形 / O 椭圆 / A 箭头 / P 画笔 / H 高亮 / M 马赛克 / T 文字\n"
        L"• Shift 绘制正方形/正圆/水平垂直箭头；滚轮调整粗细；Ctrl+Z 撤销\n"
        L"• 贴图：点图钉或选中时按鼠标中键。贴图可拖动、滚轮缩放、双击关闭\n"
        L"• Esc：退出截图。与 WinWidget 独立运行，互不修改。";
    { ModalGuard mg; MessageBoxW(owner, msg.c_str(), L"轻截图使用帮助", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND); }
}

void OpenSaveDirectory() {
    std::wstring dir = DefaultSaveDir();
    EnsureDirectory(dir);
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void ChooseSaveDirectory() {
    BROWSEINFOW bi{};
    bi.hwndOwner = g_msgHwnd;
    bi.lpszTitle = L"选择截图默认保存目录";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = nullptr;
    { ModalGuard mg; pidl = SHBrowseForFolderW(&bi); }
    if (pidl) {
        wchar_t path[MAX_PATH] = {};
        if (SHGetPathFromIDListW(pidl, path)) WriteIniStr(L"SaveDir", path);
        CoTaskMemFree(pidl);
    }
}

void ShowLicense() {
    std::wstring path = g_dirPath + L"\\LICENSE";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // Fall back to the copy embedded inside ShotKey.exe (RCDATA 102).
        HRSRC hr = FindResourceW(g_hInst, MAKEINTRESOURCEW(102), RT_RCDATA);
        if (!hr) return;
        HGLOBAL hg = LoadResource(g_hInst, hr);
        DWORD sz = SizeofResource(g_hInst, hr);
        const void* data = hg ? LockResource(hg) : nullptr;
        if (!data || !sz) return;
        wchar_t tmpDir[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tmpDir);
        path = std::wstring(tmpDir) + L"ShotKey-MITNC-1.1-LICENSE.txt";
        HANDLE hf = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf == INVALID_HANDLE_VALUE) return;
        DWORD written = 0;
        WriteFile(hf, data, sz, &written, nullptr);
        CloseHandle(hf);
    }
    // Open in Notepad so extensionless LICENSE always displays cleanly as UTF-8.
    std::wstring arg = L"\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"notepad.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
}

void ShowTrayMenu(POINT pt) {
    HMENU menu = CreatePopupMenu();
    std::wstring shotLabel = L"立即截图    " + CurrentHotkeyLabel();
    AppendMenuW(menu, MF_STRING, 1001, shotLabel.c_str());
    AppendMenuW(menu, MF_STRING, 1002, L"贴图：关闭所有贴图");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU subHk = CreatePopupMenu();
    int mode = IniInt(L"HotKeyMode", 0);
    const wchar_t* hkNames[4] = {L"Alt+A（默认）", L"Ctrl+Alt+A", L"F1", L"PrintScreen"};
    for (int i = 0; i < 4; ++i) {
        AppendMenuW(subHk, MF_STRING | (mode == i ? MF_CHECKED : 0), 1100 + i, hkNames[i]);
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(subHk), L"修改全局快捷键");

    HMENU subSave = CreatePopupMenu();
    AppendMenuW(subSave, MF_STRING, 1201, L"更改默认保存目录…");
    AppendMenuW(subSave, MF_STRING, 1202, L"打开截图保存目录");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(subSave), L"保存位置");

    AppendMenuW(menu, MF_STRING | (IsAutoStartEnabled() ? MF_CHECKED : 0), 1301, L"开机自动启动");
    AppendMenuW(menu, MF_STRING, 1401, L"使用帮助与快捷键说明");
    AppendMenuW(menu, MF_STRING, 1402, L"查看许可证（MITNC-1.1）");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 1900, L"退出轻截图");

    SetForegroundWindow(g_msgHwnd);
    int cmd = 0;
    { ModalGuard mg; cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_msgHwnd, nullptr); }
    DestroyMenu(menu);  // also destroys submenus
    PostMessageW(g_msgHwnd, WM_NULL, 0, 0);

    if (cmd == 1001) ToggleOverlay();
    else if (cmd == 1002) {
        std::vector<HWND> copy = g_pins;
        for (HWND h : copy) if (IsWindow(h)) DestroyWindow(h);
    } else if (cmd >= 1100 && cmd < 1104) {
        WritePrivateProfileStringW(L"General", L"HotKeyMode", std::to_wstring(cmd - 1100).c_str(), g_iniPath.c_str());
        bool ok = RegisterGlobalHotkey();
        UpdateTrayIconText();
        if (!ok) ShowTrayBalloon(L"快捷键注册失败", L"请换一个快捷键或检查安全软件拦截。", NIIF_WARNING);
        else if (g_kbHook) ShowTrayBalloon(L"已启用兼容热键模式", L"检测到快捷键被其他软件占用，已通过兼容模式接管 " + CurrentHotkeyLabel());
    } else if (cmd == 1201) ChooseSaveDirectory();
    else if (cmd == 1202) OpenSaveDirectory();
    else if (cmd == 1301) {
        bool next = !IsAutoStartEnabled();
        if (SetAutoStart(next)) ShowTrayBalloon(next ? L"已开启开机自启" : L"已关闭开机自启",
                                                next ? L"下次登录 Windows 后会自动在后台待命。" : L"本次仍会保持运行直到你退出。");
    } else if (cmd == 1401) ShowHotkeyHelp(g_msgHwnd);
    else if (cmd == 1402) ShowLicense();
    else if (cmd == 1900) PostMessageW(g_msgHwnd, WM_CLOSE, 0, 0);
}

LRESULT CALLBACK MsgWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_HOTKEY:
            if (wp == HOTKEY_ID) RequestShotToggle();
            return 0;
        case WM_TRIGGER_SHOT:
            RequestShotToggle();
            return 0;
        case WM_DELETE_OVERLAY_CHECK:
            // Never delete an Overlay inside a nested modal pump stack frame.
            g_pendingDeletes.push_back(reinterpret_cast<Overlay*>(wp));
            if (g_modalDepth > 0) RequestDeferredFlush();
            else DrainPendingDeletes();
            return 0;
        case WM_TIMER:
            if (wp == TIMER_DEFER_MSG) {
                if (g_modalDepth > 0) { RequestDeferredFlush(); return 0; }
                KillTimer(hwnd, TIMER_DEFER_MSG);
                DrainPendingDeletes();
                if (g_pendingExit) {
                    g_pendingExit = false;
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                } else if (g_pendingShotToggle) {
                    g_pendingShotToggle = false;
                    ToggleOverlay();
                }
                return 0;
            }
            break;
        case WM_TRAYICON:
            if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == NIN_SELECT || LOWORD(lp) == NIN_KEYSELECT) {
                RequestShotToggle();
            } else if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
                POINT pt{}; GetCursorPos(&pt);
                ShowTrayMenu(pt);
            }
            return 0;
        case WM_COMMAND:
            return 0;
        case WM_CLOSE: {
            if (g_modalDepth > 0) {
                g_pendingExit = true;
                RequestDeferredFlush();
                return 0;
            }
            if (g_ov) { g_ov->Close(); }
            std::vector<HWND> copy = g_pins;
            for (HWND h : copy) if (IsWindow(h)) DestroyWindow(h);
            DestroyWindow(hwnd);
            return 0;
        }
        case WM_DESTROY:
            UnregisterHotKey(hwnd, HOTKEY_ID);
            if (g_kbHook) { UnhookWindowsHookEx(g_kbHook); g_kbHook = nullptr; }
            {
                NOTIFYICONDATAW nid{sizeof(nid)};
                nid.hWnd = hwnd; nid.uID = 1;
                Shell_NotifyIconW(NIM_DELETE, &nid);
            }
            g_msgHwnd = nullptr;
            DrainPendingDeletes();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void RegisterWindowClasses() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = g_hInst;
    wc.lpszClassName = kMsgClass;
    wc.lpfnWndProc = MsgWndProc;
    RegisterClassExW(&wc);

    WNDCLASSEXW ov{};
    ov.cbSize = sizeof(ov);
    ov.hInstance = g_hInst;
    ov.lpszClassName = kOverlayClass;
    ov.lpfnWndProc = Overlay::WndProc;
    ov.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    ov.hIcon = g_appIcon;
    ov.style = CS_DBLCLKS;
    RegisterClassExW(&ov);

    WNDCLASSEXW pw{};
    pw.cbSize = sizeof(pw);
    pw.hInstance = g_hInst;
    pw.lpszClassName = kPinClass;
    pw.lpfnWndProc = PinWndProc;
    pw.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    pw.style = CS_DBLCLKS;
    RegisterClassExW(&pw);
}

// Non-interactive smoke test for capture, shape compositing, and PNG encoding.
int RunSelfTest() {
    CaptureData cap;
    std::wstring result;
    bool ok = cap.Capture();
    if (!ok) result = L"FAIL: screen capture failed\r\n";
    else {
        // Verify captured image has real content variety.
        std::unordered_set<uint32_t> colors;
        for (int y = 0; y < cap.h; y += 17) {
            for (int x = 0; x < cap.w; x += 17) {
                colors.insert(cap.srcBits[static_cast<size_t>(y) * cap.w + x] & 0x00FFFFFFu);
                if (colors.size() > 500) break;
            }
        }
        int w = cap.w / 2, h = cap.h / 2;
        RECT crop = MakeRectL((cap.w - w) / 2, (cap.h - h) / 2, w, h);
        Bitmap img(w, h, PixelFormat32bppARGB);
        {
            Graphics g(&img);
            g.DrawImage(cap.baseImage.get(), RectF(0, 0, static_cast<REAL>(w), static_cast<REAL>(h)),
                        static_cast<REAL>(crop.left), static_cast<REAL>(crop.top), static_cast<REAL>(w), static_cast<REAL>(h), UnitPixel);
        }
        std::vector<Shape> shapes;
        Shape r; r.type = S_RECT; r.color = CLR_RED; r.stroke = 6;
        r.pts = {POINT{crop.left + 40, crop.top + 40}, POINT{crop.left + 320, crop.top + 240}};
        shapes.push_back(r);
        Shape a; a.type = S_ARROW; a.color = CLR_BLUE; a.stroke = 7;
        a.pts = {POINT{crop.left + 60, crop.top + 330}, POINT{crop.left + 360, crop.top + 170}};
        shapes.push_back(a);
        Shape m; m.type = S_MOSAIC; m.stroke = 56;
        for (int i = 0; i <= 12; ++i) m.pts.push_back(POINT{crop.left + 400 + i * 22, crop.top + 110 + (i % 2) * 20});
        shapes.push_back(m);
        Shape t; t.type = S_TEXT; t.color = CLR_YELLOW; t.stroke = 30; t.text = L"ShotKey SelfTest OK";
        t.pts = {POINT{crop.left + 60, crop.top + 370}};
        shapes.push_back(t);

        {
            Graphics g(&img);
            for (auto& s : shapes) {
                RenderShape(g, s, static_cast<float>(-crop.left), static_cast<float>(-crop.top),
                            RectF(0, 0, static_cast<REAL>(w), static_cast<REAL>(h)), cap);
            }
        }
        // Check red rectangle border actually rendered at expected position.
        Color probe;
        img.GetPixel(40, 40, &probe);
        bool redHit = probe.GetR() > 220 && probe.GetG() < 120;

        std::wstring out = g_dirPath + L"\\_selftest.png";
        CLSID png{}; GetPngClsid(png);
        bool saved = (img.Save(out.c_str(), &png, nullptr) == Ok);
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        bool exists = GetFileAttributesExW(out.c_str(), GetFileExInfoStandard, &fad) != 0;
        ULONGLONG fsize = exists ? ((static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow) : 0;

        // Test clipboard on the rendered crop, then leave the self-test screenshot in clipboard (non-destructive).
        HBITMAP hb = BitmapToHBitmap(&img);
        bool clip = PutHBitmapToClipboard(hb, nullptr);
        if (hb) DeleteObject(hb);
        bool hasCfDib = false;
        if (clip && OpenClipboard(nullptr)) {
            hasCfDib = GetClipboardData(CF_DIB) != nullptr;
            CloseClipboard();
        }

        ok = redHit && saved && exists && fsize > 50000 && colors.size() > 64 && clip && hasCfDib;
        wchar_t line[512];
        swprintf_s(line, L"%s colors=%zu redHit=%d pngBytes=%llu clipboard=%d/%d\r\n",
                   ok ? L"OK" : L"FAIL", colors.size(), redHit ? 1 : 0, fsize, clip ? 1 : 0, hasCfDib ? 1 : 0);
        result = line;
    }
    cap.Release();
    std::wstring logPath = g_dirPath + L"\\selftest_result.txt";
    HANDLE hf = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf != INVALID_HANDLE_VALUE) {
        int bytes = WideCharToMultiByte(CP_UTF8, 0, result.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::vector<char> u8(bytes);
        WideCharToMultiByte(CP_UTF8, 0, result.c_str(), -1, u8.data(), bytes, nullptr, nullptr);
        DWORD written = 0;
        WriteFile(hf, u8.data(), static_cast<DWORD>(bytes - 1), &written, nullptr);
        CloseHandle(hf);
    }
    return ok ? 0 : 2;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    g_hInst = hInst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    GdiplusStartupInput gsi;
    GdiplusStartup(&g_gdipToken, &gsi, nullptr);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    g_dirPath = ExeDirectory();
    g_exePath = g_dirPath + L"\\ShotKey.exe";
    g_iniPath = g_dirPath + L"\\ShotKey.ini";
    g_appIcon = static_cast<HICON>(LoadImageW(g_hInst, MAKEINTRESOURCEW(101), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool wantShot = false, forceTray = false, selfTest = false, requestExit = false;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--shot") wantShot = true;
        else if (a == L"--selftest") selfTest = true;
        else if (a == L"--tray") forceTray = true;
        else if (a == L"--exit") requestExit = true;
    }
    if (argv) LocalFree(argv);

    if (selfTest) {
        int rc = RunSelfTest();
        GdiplusShutdown(g_gdipToken);
        CoUninitialize();
        return rc;
    }

    if (requestExit) {
        HWND msg = FindWindowW(kMsgClass, nullptr);
        if (msg) PostMessageW(msg, WM_CLOSE, 0, 0);
        GdiplusShutdown(g_gdipToken);
        CoUninitialize();
        return 0;
    }

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    bool already = (GetLastError() == ERROR_ALREADY_EXISTS);
    if (already) {
        HWND msg = FindWindowW(kMsgClass, nullptr);
        if (wantShot && msg) PostMessageW(msg, WM_TRIGGER_SHOT, 0, 0);
        GdiplusShutdown(g_gdipToken);
        CoUninitialize();
        if (mutex) CloseHandle(mutex);
        return 0;
    }
    (void)forceTray;

    RegisterWindowClasses();
    g_msgHwnd = CreateWindowExW(0, kMsgClass, L"ShotKeyMessageHost", WS_POPUP, 0, 0, 0, 0,
                               nullptr, nullptr, g_hInst, nullptr);

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_msgHwnd;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = g_appIcon ? g_appIcon : LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy_s(nid.szTip, UniqueHotkeyToolTip().c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_ADD, &nid);

    bool hkOk = RegisterGlobalHotkey();
    SetAutoStart(IsAutoStartEnabled());  // keep run path normalized if already enabled

    if (!IniInt(L"Welcomed", 0)) {
        WritePrivateProfileStringW(L"General", L"Welcomed", L"1", g_iniPath.c_str());
        SetAutoStart(true);
        if (hkOk) {
            ShowTrayBalloon(L"轻截图已就绪",
                            L"按 " + CurrentHotkeyLabel() + L" 或点击右下角托盘图标即可截图。左键托盘也可截图。");
        } else {
            ShowTrayBalloon(L"快捷键被占用", L"请点击托盘图标立即截图，或在托盘右键菜单里更换快捷键。", NIIF_WARNING);
        }
    }
    if (!hkOk) {
        ShowTrayBalloon(L"全局快捷键冲突", L"快捷键已被其他程序占用，已尝试兼容模式；仍可从托盘菜单更换。", NIIF_WARNING);
    }

    if (wantShot) PostMessageW(g_msgHwnd, WM_TRIGGER_SHOT, 0, 0);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_appIcon) { DestroyIcon(g_appIcon); g_appIcon = nullptr; }
    if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    GdiplusShutdown(g_gdipToken);
    CoUninitialize();
    return 0;
}
