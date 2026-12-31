// Build from Windows/ with Zig: zig cc -target x86_64-windows-gnu -Os -s
//   -Wl,--subsystem,windows DimLid.c DimLid.rc -luser32 -lshell32 -ladvapi32 -ldwmapi -luxtheme -lPowrProf -o DimLid.exe
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <winreg.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <powrprof.h>
#include <math.h>
#include "resource.h"

enum { TRAY_EVENT = WM_APP + 1, ENABLE = WM_APP + 2, TOGGLE = 1, QUIT = 2,
       CUSTOM = 3, SYSTEM_DEFAULT = 4, KEEP_ON = 5, PRESET = 10,
       IDLE_TIMER = 1, MAX_MINUTES = 1440 };
static const DWORD alwaysOn = MAXDWORD;
static const WCHAR settingsKey[] = L"Software\\DimLid";
static const WCHAR timeoutValue[] = L"DisplayIdleMinutes";
static DWORD minutes;
static DWORD lastInput;
static ULONGLONG idleSince;
static HANDLE displayRequest = INVALID_HANDLE_VALUE;
static const WCHAR windowClass[] = L"DimLid.Tray";
static const WCHAR panelClass[] = L"DimLid.Panel";
static const WCHAR title[] = L"息幕 · DimLid";
static HANDLE request = INVALID_HANDLE_VALUE;
static NOTIFYICONDATAW tray;
static UINT taskbarCreated;
static HICON activeIcon, idleIcon;
static HWND panel;
static int panelMode;
static int panelHover = -1;
static int panelPressed = -1;
static BOOL panelTracking;
static BOOL startupEnabled;
static UINT panelDpi = 96;
static RECT trayIconRect;
static RECT trayMonitorRect;

static void toggleStartup(void);

enum { PANEL_MAIN, PANEL_TIMEOUT };
enum {
    PANEL_WIDTH = 268,
    PANEL_MAIN_HEIGHT = 222,
    PANEL_TIMEOUT_HEIGHT = 292,
    PANEL_PAD_X = 6,
    PANEL_INSET_X = 16,
    PANEL_DIVIDER_X = 14
};

static int px(int value) {
    return MulDiv(value, (int)panelDpi, 96);
}

static float pxf(float value) {
    return value * (float)panelDpi / 96.0f;
}

static BOOL darkTheme(void) {
    DWORD value = 1;
    DWORD size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER,
                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &value, &size);
    return value == 0;
}

typedef struct {
    COLORREF bg;
    COLORREF border;
    COLORREF text;
    COLORREF secondary;
    COLORREF icon;
    COLORREF divider;
    COLORREF hover;
    COLORREF pressed;
    COLORREF accent;
    COLORREF accentText;
    COLORREF inactiveDot;
    COLORREF trackOff;
    COLORREF thumb;
} PanelTheme;

static PanelTheme panelTheme(void) {
    if (darkTheme()) {
        PanelTheme theme = {
            RGB(36, 37, 41),
            RGB(58, 60, 67),
            RGB(242, 244, 248),
            RGB(166, 172, 184),
            RGB(154, 160, 172),
            RGB(54, 56, 62),
            RGB(50, 52, 58),
            RGB(60, 63, 71),
            RGB(48, 198, 118),
            RGB(78, 214, 140),
            RGB(118, 124, 136),
            RGB(74, 78, 88),
            RGB(246, 248, 250)
        };
        return theme;
    }
    PanelTheme theme = {
        RGB(252, 252, 253),
        RGB(226, 229, 235),
        RGB(24, 26, 31),
        RGB(95, 102, 114),
        RGB(116, 123, 135),
        RGB(233, 235, 240),
        RGB(240, 242, 246),
        RGB(231, 234, 240),
        RGB(30, 168, 96),
        RGB(22, 134, 75),
        RGB(164, 170, 180),
        RGB(208, 213, 222),
        RGB(255, 255, 255)
    };
    return theme;
}

static BOOL active(void) {
    return request != INVALID_HANDLE_VALUE;
}

static void releaseDisplay(void) {
    if (displayRequest != INVALID_HANDLE_VALUE) {
        PowerClearRequest(displayRequest, PowerRequestDisplayRequired);
        CloseHandle(displayRequest);
        displayRequest = INVALID_HANDLE_VALUE;
    }
}

static void stopDisplayMode(void) {
    KillTimer(tray.hWnd, IDLE_TIMER);
    releaseDisplay();
}

static void releaseRequest(void) {
    stopDisplayMode();
    if (active()) {
        PowerClearRequest(request, PowerRequestSystemRequired);
        CloseHandle(request);
        request = INVALID_HANDLE_VALUE;
    }
}

static HANDLE acquireRequest(POWER_REQUEST_TYPE type) {
    REASON_CONTEXT reason = {0};
    reason.Version = POWER_REQUEST_CONTEXT_VERSION;
    reason.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
    reason.Reason.SimpleReasonString = type == PowerRequestSystemRequired
        ? L"息幕 · 防止电脑自动睡眠" : L"息幕 · 保持屏幕常亮";
    HANDLE handle = PowerCreateRequest(&reason);
    if (handle != INVALID_HANDLE_VALUE && !PowerSetRequest(handle, type)) {
        CloseHandle(handle);
        return INVALID_HANDLE_VALUE;
    }
    return handle;
}

static BOOL registerTray(void) {
    // Explorer can retain the first tooltip as part of the accessible name.
    // Keep that label independent of power state, including after a shell restart.
    tray.hIcon = active() ? activeIcon : idleIcon;
    lstrcpyW(tray.szTip, title);
    if (!Shell_NotifyIconW(NIM_ADD, &tray)) return FALSE;
    tray.uVersion = NOTIFYICON_VERSION_4;
    return Shell_NotifyIconW(NIM_SETVERSION, &tray);
}

static BOOL refreshTrayStatus(void) {
    tray.hIcon = active() ? activeIcon : idleIcon;
    if (active() && minutes == alwaysOn) {
        lstrcpyW(tray.szTip, L"息幕 · 防休眠已开启，保持屏幕常亮");
    } else if (active() && minutes) {
        wsprintfW(tray.szTip, L"息幕 · 防休眠已开启，空闲 %lu 分钟后熄屏", minutes);
    } else {
        lstrcpyW(tray.szTip, active() ? L"息幕 · 防休眠已开启，熄屏跟随系统"
                                     : L"息幕 · 防休眠已关闭");
    }
    return Shell_NotifyIconW(NIM_MODIFY, &tray);
}

static void trayUnavailable(void) {
    // Do not hold a request that the user cannot reach from the taskbar.
    releaseRequest();
    MessageBoxW(NULL, L"无法显示托盘图标。息幕已停止防休眠，请重新打开。", title, MB_ICONERROR);
    DestroyWindow(tray.hWnd);
}

static void updateTray(BOOL add) {
    if (!add && refreshTrayStatus()) return;
    if (!registerTray() || !refreshTrayStatus()) trayUnavailable();
}

static void displayModeFailed(void) {
    stopDisplayMode();
    minutes = 0;
    updateTray(FALSE);
    MessageBoxW(NULL, L"无法应用熄屏设置，已暂时跟随系统。", title, MB_ICONWARNING);
}

static void holdDisplay(void) {
    displayRequest = acquireRequest(PowerRequestDisplayRequired);
    if (displayRequest == INVALID_HANDLE_VALUE) displayModeFailed();
}

static void startDisplayMode(void) {
    if (!active() || !minutes) return;
    LASTINPUTINFO input = {sizeof(input), 0};
    if (!GetLastInputInfo(&input) || !SetTimer(tray.hWnd, IDLE_TIMER, 1000, NULL)) {
        displayModeFailed();
        return;
    }
    lastInput = input.dwTime;
    idleSince = GetTickCount64();
    // Allow a custom interval longer than the system's display timeout.
    holdDisplay();
}

static void turnOffDisplay(void) {
    releaseDisplay();
    DefWindowProcW(tray.hWnd, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
}

static void displayOffNow(void) {
    if (active() && minutes) SetTimer(tray.hWnd, IDLE_TIMER, 1000, NULL);
    turnOffDisplay();
}

static void checkIdle(void) {
    if (!active() || !minutes) return;
    LASTINPUTINFO input = {sizeof(input), 0};
    if (!GetLastInputInfo(&input)) {
        displayModeFailed();
        return;
    }
    ULONGLONG now = GetTickCount64();
    if (input.dwTime != lastInput) {
        // Input timestamps can wrap or move backwards. Any change means activity.
        lastInput = input.dwTime;
        idleSince = now;
        if (displayRequest == INVALID_HANDLE_VALUE) holdDisplay();
    } else if (minutes != alwaysOn && displayRequest != INVALID_HANDLE_VALUE &&
               now - idleSince >= minutes * 60000ULL) {
        // Only turn off the monitors once per idle period. Keep the system request.
        turnOffDisplay();
    }
}

static void setEnabled(BOOL enable) {
    releaseRequest();
    if (enable) request = acquireRequest(PowerRequestSystemRequired);
    startDisplayMode();
    updateTray(FALSE);
    if (enable && !active()) {
        MessageBoxW(NULL, L"Windows 未接受防休眠请求。请从托盘菜单重试。", title, MB_ICONERROR);
    }
}

static HBRUSH customDialogBrush;
static COLORREF customDialogBackground;
static COLORREF customDialogText;
static COLORREF customDialogSecondary;

static void configureCustomDialogTheme(HWND dialog) {
    BOOL dark = darkTheme();
    customDialogBackground = dark ? RGB(36, 37, 41) : RGB(252, 252, 253);
    customDialogText = dark ? RGB(242, 244, 248) : RGB(24, 26, 31);
    customDialogSecondary = dark ? RGB(166, 172, 184) : RGB(95, 102, 114);

    if (customDialogBrush) DeleteObject(customDialogBrush);
    customDialogBrush = CreateSolidBrush(customDialogBackground);

    // The standard dialog is retained for accessibility and keyboard behavior,
    // while its client area and controls follow the same theme as the tray panel.
    DwmSetWindowAttribute(dialog, DWMWA_USE_IMMERSIVE_DARK_MODE,
                          &dark, sizeof(dark));
    SetWindowTheme(GetDlgItem(dialog, IDC_MINUTES), L"", L"");
    SetWindowTheme(GetDlgItem(dialog, IDOK), L"", L"");
    SetWindowTheme(GetDlgItem(dialog, IDCANCEL), L"", L"");
    InvalidateRect(dialog, NULL, TRUE);
}

static INT_PTR CALLBACK customDialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    (void)lParam;
    if (message == WM_INITDIALOG) {
        configureCustomDialogTheme(dialog);
        DWORD initial = minutes && minutes != alwaysOn ? minutes : 15;
        SetDlgItemInt(dialog, IDC_MINUTES, initial, FALSE);
        SendDlgItemMessageW(dialog, IDC_MINUTES, EM_SETSEL, 0, -1);
        return TRUE;
    }
    if (message == WM_CTLCOLORDLG) {
        SetBkColor((HDC)wParam, customDialogBackground);
        return (INT_PTR)customDialogBrush;
    }
    if (message == WM_CTLCOLORSTATIC || message == WM_CTLCOLOREDIT ||
        message == WM_CTLCOLORBTN) {
        HDC dc = (HDC)wParam;
        HWND control = (HWND)lParam;
        BOOL secondary = control != NULL && GetDlgCtrlID(control) == -1;
        SetTextColor(dc, secondary ? customDialogSecondary : customDialogText);
        SetBkColor(dc, customDialogBackground);
        return (INT_PTR)customDialogBrush;
    }
    if (message == WM_DRAWITEM) {
        DRAWITEMSTRUCT *item = (DRAWITEMSTRUCT *)lParam;
        if (item && (item->CtlID == IDOK || item->CtlID == IDCANCEL)) {
            BOOL dark = darkTheme();
            COLORREF fill = item->CtlID == IDOK
                ? (dark ? RGB(48, 198, 118) : RGB(30, 168, 96))
                : (dark ? RGB(60, 63, 71) : RGB(231, 234, 240));
            COLORREF text = item->CtlID == IDOK
                ? (dark ? RGB(16, 28, 20) : RGB(255, 255, 255))
                : (dark ? RGB(242, 244, 248) : RGB(24, 26, 31));
            COLORREF border = dark ? RGB(82, 86, 96) : RGB(210, 214, 222);
            RECT rect = item->rcItem;
            InflateRect(&rect, -1, -1);
            HBRUSH brush = CreateSolidBrush(fill);
            if (brush) {
                HPEN pen = CreatePen(PS_SOLID, 1, border);
                HGDIOBJ oldBrush = SelectObject(item->hDC, brush);
                HGDIOBJ oldPen = SelectObject(item->hDC, pen);
                RoundRect(item->hDC, rect.left, rect.top, rect.right, rect.bottom, 8, 8);
                SelectObject(item->hDC, oldPen);
                SelectObject(item->hDC, oldBrush);
                if (pen) DeleteObject(pen);
                DeleteObject(brush);
            }
            SetBkMode(item->hDC, TRANSPARENT);
            SetTextColor(item->hDC, text);
            DrawTextW(item->hDC, item->CtlID == IDOK ? L"确定" : L"取消",
                      -1, &item->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (item->itemState & ODS_FOCUS) {
                RECT focus = item->rcItem;
                InflateRect(&focus, -3, -3);
                DrawFocusRect(item->hDC, &focus);
            }
            return TRUE;
        }
    }
    if (message == WM_DESTROY) {
        if (customDialogBrush) {
            DeleteObject(customDialogBrush);
            customDialogBrush = NULL;
        }
        return FALSE;
    }
    if (message != WM_COMMAND) return FALSE;
    switch (LOWORD(wParam)) {
    case IDOK: {
        WCHAR text[6];
        int count = GetDlgItemTextW(dialog, IDC_MINUTES, text, ARRAYSIZE(text));
        UINT value = 0;
        for (int i = 0; i < count; ++i) {
            if (text[i] < L'0' || text[i] > L'9') {
                value = 0;
                break;
            }
            value = value * 10 + (text[i] - L'0');
        }
        if (!value || value > MAX_MINUTES || count > 4) {
            MessageBoxW(dialog, L"请输入 1 到 1440 之间的整数。", title, MB_ICONWARNING);
            SetFocus(GetDlgItem(dialog, IDC_MINUTES));
            SendDlgItemMessageW(dialog, IDC_MINUTES, EM_SETSEL, 0, -1);
            return TRUE;
        }
        EndDialog(dialog, value);
        return TRUE;
    }
    case IDCANCEL:
        EndDialog(dialog, 0);
        return TRUE;
    }
    return FALSE;
}

static void setMinutes(DWORD value) {
    stopDisplayMode();
    minutes = value;
    startDisplayMode();
    if (minutes != value) return;
    updateTray(FALSE);
    if (RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey, timeoutValue, REG_DWORD,
                        &minutes, sizeof(minutes)) != ERROR_SUCCESS) {
        MessageBoxW(NULL, L"设置仅本次有效，无法保存到当前账户。", title, MB_ICONWARNING);
    }
}

static const WCHAR startupRunKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const WCHAR startupRunName[] = L"DimLid";

static BOOL startupCommand(WCHAR command[512]) {
    WCHAR path[480];
    DWORD length = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path) - 2) return FALSE;
    int written = wsprintfW(command, L"\"%s\"", path);
    return written > 0 && written < 512;
}

static BOOL startupRegistered(void) {
    WCHAR expected[512], actual[512];
    DWORD bytes = sizeof(actual);
    return startupCommand(expected) &&
           RegGetValueW(HKEY_CURRENT_USER, startupRunKey, startupRunName,
                        RRF_RT_REG_SZ, NULL, actual, &bytes) == ERROR_SUCCESS &&
           lstrcmpiW(actual, expected) == 0;
}

static void toggleStartup(void) {
    WCHAR command[512];
    BOOL enable = !startupEnabled;
    LSTATUS status;

    if (enable) {
        if (!startupCommand(command)) {
            MessageBoxW(NULL, L"无法获取息幕的启动路径，请把程序移到路径较短的文件夹后重试。",
                        title, MB_ICONWARNING);
            return;
        }
        DWORD bytes = (lstrlenW(command) + 1) * sizeof(WCHAR);
        status = RegSetKeyValueW(HKEY_CURRENT_USER, startupRunKey, startupRunName,
                                 REG_SZ, command, bytes);
    } else {
        status = RegDeleteKeyValueW(HKEY_CURRENT_USER, startupRunKey, startupRunName);
        if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    }

    startupEnabled = startupRegistered();
    if (status != ERROR_SUCCESS || startupEnabled != enable) {
        MessageBoxW(NULL, L"无法更改开机自启动，请检查当前账户的启动应用设置。",
                    title, MB_ICONWARNING);
    }
}

enum {
    ACT_TOGGLE_AWAKE,
    ACT_OPEN_TIMEOUT,
    ACT_TOGGLE_STARTUP,
    ACT_DISPLAY_OFF,
    ACT_QUIT,
    ACT_BACK,
    ACT_TIMEOUT_PRESET,
    ACT_TIMEOUT_CUSTOM
};

typedef struct {
    int action;
    int top;
    int bottom;
    const WCHAR *label;
    DWORD value;
} PanelRow;

static const PanelRow mainRows[] = {
    { ACT_TOGGLE_AWAKE,    6,  60, L"防休眠",     0 },
    { ACT_OPEN_TIMEOUT,   70, 104, L"自动熄屏",   0 },
    { ACT_TOGGLE_STARTUP, 104, 138, L"开机自启动", 0 },
    { ACT_DISPLAY_OFF,    138, 172, L"立即熄屏",   0 },
    { ACT_QUIT,           182, 216, L"退出息幕",   0 }
};
static const int mainDividers[] = { 65, 177 };

static const PanelRow timeoutRows[] = {
    { ACT_BACK,            6,  42, L"自动熄屏",     0 },
    { ACT_TIMEOUT_PRESET, 52,  84, L"15 分钟",      15 },
    { ACT_TIMEOUT_PRESET, 84, 116, L"30 分钟",      30 },
    { ACT_TIMEOUT_PRESET, 116, 148, L"1 小时",      60 },
    { ACT_TIMEOUT_PRESET, 148, 180, L"3 小时",      180 },
    { ACT_TIMEOUT_CUSTOM, 180, 212, L"自定义…",     0 },
    { ACT_TIMEOUT_PRESET, 222, 254, L"跟随系统",     0 },
    { ACT_TIMEOUT_PRESET, 254, 286, L"保持屏幕常亮", MAXDWORD }
};
static const int timeoutDividers[] = { 47, 217 };

static const PanelRow *panelRowsForMode(int mode, int *count) {
    if (mode == PANEL_TIMEOUT) {
        *count = ARRAYSIZE(timeoutRows);
        return timeoutRows;
    }
    *count = ARRAYSIZE(mainRows);
    return mainRows;
}

typedef struct {
    DWORD *pixels;
    int width;
    int height;
} PanelSurface;

typedef struct {
    float x;
    float y;
} PointF;

static DWORD colorToBgra(COLORREF color) {
    return ((DWORD)GetRValue(color) << 16) |
           ((DWORD)GetGValue(color) << 8) |
           (DWORD)GetBValue(color);
}

static void blendPixel(PanelSurface *s, int x, int y, COLORREF color, int alpha) {
    if (x < 0 || y < 0 || x >= s->width || y >= s->height || alpha <= 0) return;
    DWORD *dst = &s->pixels[y * s->width + x];
    int sr = GetRValue(color), sg = GetGValue(color), sb = GetBValue(color);
    if (alpha >= 255) {
        *dst = ((DWORD)sr << 16) | ((DWORD)sg << 8) | (DWORD)sb;
        return;
    }
    DWORD d = *dst;
    int dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;
    int inv = 255 - alpha;
    int r = (sr * alpha + dr * inv + 127) / 255;
    int g = (sg * alpha + dg * inv + 127) / 255;
    int b = (sb * alpha + db * inv + 127) / 255;
    *dst = ((DWORD)r << 16) | ((DWORD)g << 8) | (DWORD)b;
}

static void fillRoundRectAA(PanelSurface *s, float x, float y, float w, float h,
                            float r, COLORREF color) {
    if (w <= 0.0f || h <= 0.0f) return;
    float hx = w * 0.5f, hy = h * 0.5f;
    float cx = x + hx, cy = y + hy;
    if (r > hx) r = hx;
    if (r > hy) r = hy;
    if (r < 0.0f) r = 0.0f;

    int x0 = (int)floorf(x) - 1, y0 = (int)floorf(y) - 1;
    int x1 = (int)ceilf(x + w) + 1, y1 = (int)ceilf(y + h) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->width) x1 = s->width;
    if (y1 > s->height) y1 = s->height;

    for (int py = y0; py < y1; ++py) {
        float dy = fabsf((float)py + 0.5f - cy) - (hy - r);
        for (int pxPos = x0; pxPos < x1; ++pxPos) {
            float dx = fabsf((float)pxPos + 0.5f - cx) - (hx - r);
            float ox = dx > 0.0f ? dx : 0.0f;
            float oy = dy > 0.0f ? dy : 0.0f;
            float inside = dx > dy ? dx : dy;
            if (inside > 0.0f) inside = 0.0f;
            float dist = sqrtf(ox * ox + oy * oy) + inside - r;
            float cov = 0.5f - dist;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blendPixel(s, pxPos, py, color, (int)(cov * 255.0f + 0.5f));
        }
    }
}

static void drawPolylineAA(PanelSurface *s, const PointF *pts, int count,
                           float thickness, COLORREF color) {
    if (count < 2) return;
    float minX = pts[0].x, maxX = pts[0].x;
    float minY = pts[0].y, maxY = pts[0].y;
    for (int i = 1; i < count; ++i) {
        if (pts[i].x < minX) minX = pts[i].x;
        if (pts[i].x > maxX) maxX = pts[i].x;
        if (pts[i].y < minY) minY = pts[i].y;
        if (pts[i].y > maxY) maxY = pts[i].y;
    }
    float pad = thickness * 0.5f + 1.5f;
    int x0 = (int)floorf(minX - pad), y0 = (int)floorf(minY - pad);
    int x1 = (int)ceilf(maxX + pad), y1 = (int)ceilf(maxY + pad);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->width) x1 = s->width;
    if (y1 > s->height) y1 = s->height;

    float half = thickness * 0.5f;
    for (int py = y0; py < y1; ++py) {
        float sy = (float)py + 0.5f;
        for (int pxPos = x0; pxPos < x1; ++pxPos) {
            float sx = (float)pxPos + 0.5f;
            float minDist = 1e9f;
            for (int i = 0; i + 1 < count; ++i) {
                float vx = pts[i + 1].x - pts[i].x;
                float vy = pts[i + 1].y - pts[i].y;
                float len2 = vx * vx + vy * vy;
                float t = len2 > 0.0f ? ((sx - pts[i].x) * vx + (sy - pts[i].y) * vy) / len2 : 0.0f;
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                float dx = sx - (pts[i].x + vx * t);
                float dy = sy - (pts[i].y + vy * t);
                float d = sqrtf(dx * dx + dy * dy);
                if (d < minDist) minDist = d;
            }
            float cov = 0.5f - (minDist - half);
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            blendPixel(s, pxPos, py, color, (int)(cov * 255.0f + 0.5f));
        }
    }
}

static void drawToggleSwitch(PanelSurface *s, float rightEdge, float centerY,
                             BOOL on, const PanelTheme *theme) {
    float tw = pxf(30.0f), th = pxf(16.0f);
    float x = rightEdge - tw;
    float y = centerY - th * 0.5f;
    fillRoundRectAA(s, x, y, tw, th, th * 0.5f, on ? theme->accent : theme->trackOff);

    float inset = pxf(2.0f);
    float knob = th - inset * 2.0f;
    float kx = on ? (x + tw - inset - knob) : (x + inset);
    fillRoundRectAA(s, kx, y + inset, knob, knob, knob * 0.5f, theme->thumb);
}

static void drawChevronRight(PanelSurface *s, float rightEdge, float centerY, COLORREF color) {
    float w = pxf(4.2f), h = pxf(4.2f);
    PointF pts[3] = {
        { rightEdge - w, centerY - h },
        { rightEdge,     centerY     },
        { rightEdge - w, centerY + h }
    };
    drawPolylineAA(s, pts, 3, pxf(1.35f), color);
}

static void drawChevronLeft(PanelSurface *s, float leftEdge, float centerY, COLORREF color) {
    float w = pxf(4.2f), h = pxf(4.2f);
    PointF pts[3] = {
        { leftEdge + w, centerY - h },
        { leftEdge,     centerY     },
        { leftEdge + w, centerY + h }
    };
    drawPolylineAA(s, pts, 3, pxf(1.35f), color);
}

static void drawCheckmark(PanelSurface *s, float leftEdge, float centerY, COLORREF color) {
    PointF pts[3] = {
        { leftEdge,             centerY + pxf(0.3f) },
        { leftEdge + pxf(3.2f), centerY + pxf(3.5f) },
        { leftEdge + pxf(9.4f), centerY - pxf(3.2f) }
    };
    drawPolylineAA(s, pts, 3, pxf(1.55f), color);
}

static void drawDividerLine(PanelSurface *s, int logicalY, COLORREF color) {
    int y0 = px(logicalY);
    int h = panelDpi >= 192 ? 2 : 1;
    int x0 = px(PANEL_DIVIDER_X);
    int x1 = px(PANEL_WIDTH - PANEL_DIVIDER_X);
    if (x0 < 0) x0 = 0;
    if (x1 > s->width) x1 = s->width;
    DWORD pxColor = colorToBgra(color);
    for (int y = y0; y < y0 + h && y < s->height; ++y) {
        if (y < 0) continue;
        for (int x = x0; x < x1; ++x) s->pixels[y * s->width + x] = pxColor;
    }
}

static HFONT createPanelFont(int logicalSize, int weight) {
    return CreateFontW(-px(logicalSize), 0, 0, 0, weight,
                       FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}

static void drawTextRect(HDC dc, HFONT font, COLORREF color, const WCHAR *text,
                         int left, int top, int right, int bottom, UINT align) {
    RECT r = { left, top, right, bottom };
    SelectObject(dc, font);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | align);
}

static BOOL isCustomTimeout(void) {
    return minutes && minutes != alwaysOn &&
           minutes != 15 && minutes != 30 && minutes != 60 && minutes != 180;
}

static const WCHAR *timeoutValueLabel(void) {
    static WCHAR text[32];
    if (minutes == 0) return L"跟随系统";
    if (minutes == alwaysOn) return L"保持常亮";
    if (minutes == 60) return L"1 小时";
    if (minutes == 180) return L"3 小时";
    wsprintfW(text, L"%lu 分钟", minutes);
    return text;
}

static int panelHeight(void) {
    return panelMode == PANEL_TIMEOUT ? PANEL_TIMEOUT_HEIGHT : PANEL_MAIN_HEIGHT;
}

static void drawPanel(HWND window, HDC dc) {
    RECT client;
    GetClientRect(window, &client);
    int width = client.right - client.left;
    int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;

    BITMAPINFO bmi = {0};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    DWORD *pixels = NULL;
    HDC memDc = CreateCompatibleDC(dc);
    HBITMAP bmp = memDc ? CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS,
                                           (void **)&pixels, NULL, 0) : NULL;
    if (!memDc || !bmp || !pixels) {
        if (bmp) DeleteObject(bmp);
        if (memDc) DeleteDC(memDc);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    PanelTheme theme = panelTheme();
    PanelSurface surface = { pixels, width, height };
    DWORD bgPixel = colorToBgra(theme.bg);
    for (int i = 0; i < width * height; ++i) pixels[i] = bgPixel;

    int rowCount = 0;
    const PanelRow *rows = panelRowsForMode(panelMode, &rowCount);
    const int *dividers = panelMode == PANEL_TIMEOUT ? timeoutDividers : mainDividers;
    int dividerCount = panelMode == PANEL_TIMEOUT ? ARRAYSIZE(timeoutDividers) : ARRAYSIZE(mainDividers);
    for (int i = 0; i < dividerCount; ++i) {
        drawDividerLine(&surface, dividers[i], theme.divider);
    }

    int leftPad = px(PANEL_INSET_X);
    int rightPad = px(PANEL_WIDTH - PANEL_INSET_X);

    for (int i = 0; i < rowCount; ++i) {
        const PanelRow *row = &rows[i];
        BOOL isHero = (row->action == ACT_TOGGLE_AWAKE);
        int insetY = isHero ? 0 : 1;
        if (panelHover == i) {
            COLORREF fill = (panelPressed == i) ? theme.pressed : theme.hover;
            fillRoundRectAA(&surface, (float)px(PANEL_PAD_X), (float)px(row->top + insetY),
                            (float)px(PANEL_WIDTH - PANEL_PAD_X * 2),
                            (float)px(row->bottom - row->top - insetY * 2),
                            pxf(isHero ? 8.0f : 6.0f), fill);
        }

        float centerY = pxf((float)(row->top + row->bottom) * 0.5f);
        switch (row->action) {
        case ACT_TOGGLE_AWAKE: {
            float dotSize = pxf(8.0f);
            float dotCenterY = pxf((float)(row->top + 17));
            fillRoundRectAA(&surface, (float)leftPad, dotCenterY - dotSize * 0.5f,
                            dotSize, dotSize, dotSize * 0.5f,
                            active() ? theme.accent : theme.inactiveDot);
            drawToggleSwitch(&surface, (float)rightPad, centerY, active(), &theme);
            break;
        }
        case ACT_OPEN_TIMEOUT:
            drawChevronRight(&surface, (float)rightPad, centerY, theme.icon);
            break;
        case ACT_TOGGLE_STARTUP:
            drawToggleSwitch(&surface, (float)rightPad, centerY, startupEnabled, &theme);
            break;
        case ACT_BACK:
            drawChevronLeft(&surface, (float)leftPad, centerY, theme.icon);
            break;
        case ACT_TIMEOUT_PRESET:
            if (minutes == row->value) drawCheckmark(&surface, (float)leftPad, centerY, theme.accent);
            break;
        case ACT_TIMEOUT_CUSTOM:
            if (isCustomTimeout()) drawCheckmark(&surface, (float)leftPad, centerY, theme.accent);
            break;
        default:
            break;
        }
    }

    HFONT titleFont = createPanelFont(14, FW_NORMAL);
    HFONT itemFont = createPanelFont(13, FW_NORMAL);
    HFONT captionFont = createPanelFont(12, FW_NORMAL);
    HGDIOBJ oldFont = SelectObject(memDc, itemFont);
    SetBkMode(memDc, TRANSPARENT);

    for (int i = 0; i < rowCount; ++i) {
        const PanelRow *row = &rows[i];
        int top = px(row->top), bottom = px(row->bottom);
        switch (row->action) {
        case ACT_TOGGLE_AWAKE: {
            int textLeft = px(PANEL_INSET_X + 16);
            int textRight = px(PANEL_WIDTH - PANEL_INSET_X - 38);
            const WCHAR *status = active()
                ? (minutes == alwaysOn ? L"已开启 · 保持屏幕常亮"
                   : minutes ? L"已开启 · 空闲后自动熄屏"
                             : L"已开启 · 熄屏跟随系统")
                : L"已关闭 · 跟随系统休眠";
            drawTextRect(memDc, titleFont, theme.text, row->label,
                         textLeft, px(row->top + 8), textRight, px(row->top + 26), DT_LEFT);
            drawTextRect(memDc, captionFont, theme.secondary, status,
                         textLeft, px(row->top + 28), textRight, px(row->bottom - 8), DT_LEFT);
            break;
        }
        case ACT_OPEN_TIMEOUT:
            drawTextRect(memDc, itemFont, theme.text, row->label,
                         leftPad, top, px(120), bottom, DT_LEFT);
            drawTextRect(memDc, captionFont, theme.secondary, timeoutValueLabel(),
                         px(120), top, px(PANEL_WIDTH - PANEL_INSET_X - 12), bottom, DT_RIGHT);
            break;
        case ACT_TOGGLE_STARTUP:
            drawTextRect(memDc, itemFont, theme.text, row->label,
                         leftPad, top, px(136), bottom, DT_LEFT);
            drawTextRect(memDc, captionFont, startupEnabled ? theme.accentText : theme.secondary,
                         startupEnabled ? L"已开启" : L"已关闭",
                         px(136), top, px(PANEL_WIDTH - PANEL_INSET_X - 38), bottom, DT_RIGHT);
            break;
        case ACT_DISPLAY_OFF:
        case ACT_QUIT:
            drawTextRect(memDc, itemFont, theme.text, row->label,
                         leftPad, top, rightPad, bottom, DT_LEFT);
            break;
        case ACT_BACK:
            drawTextRect(memDc, titleFont, theme.text, row->label,
                         px(PANEL_INSET_X + 14), top, px(PANEL_WIDTH - 64), bottom, DT_LEFT);
            drawTextRect(memDc, captionFont, theme.secondary, L"返回",
                         px(PANEL_WIDTH - 64), top, rightPad, bottom, DT_RIGHT);
            break;
        case ACT_TIMEOUT_PRESET:
            drawTextRect(memDc, itemFont, theme.text, row->label,
                         px(PANEL_INSET_X + 20), top, rightPad, bottom, DT_LEFT);
            break;
        case ACT_TIMEOUT_CUSTOM:
            drawTextRect(memDc, itemFont, theme.text, row->label,
                         px(PANEL_INSET_X + 20), top, px(PANEL_WIDTH - 86), bottom, DT_LEFT);
            if (isCustomTimeout()) {
                drawTextRect(memDc, captionFont, theme.secondary, timeoutValueLabel(),
                             px(120), top, rightPad, bottom, DT_RIGHT);
            }
            break;
        default:
            break;
        }
    }

    SelectObject(memDc, oldFont);
    if (titleFont) DeleteObject(titleFont);
    if (itemFont) DeleteObject(itemFont);
    if (captionFont) DeleteObject(captionFont);

    HRGN frameRgn = CreateRectRgn(0, 0, 0, 0);
    if (frameRgn) {
        if (GetWindowRgn(window, frameRgn) != ERROR) {
            HBRUSH borderBrush = CreateSolidBrush(theme.border);
            if (borderBrush) {
                int bw = panelDpi >= 192 ? 2 : 1;
                FrameRgn(memDc, frameRgn, borderBrush, bw, bw);
                DeleteObject(borderBrush);
            }
        }
        DeleteObject(frameRgn);
    }

    BitBlt(dc, 0, 0, width, height, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
}

static void captureTrayAnchor(void) {
    NOTIFYICONIDENTIFIER identifier = {0};
    identifier.cbSize = sizeof(identifier);
    identifier.hWnd = tray.hWnd;
    identifier.uID = tray.uID;

    RECT icon = {0};
    BOOL found = SUCCEEDED(Shell_NotifyIconGetRect(&identifier, &icon)) &&
                 !IsRectEmpty(&icon);
    HMONITOR monitor = found
        ? MonitorFromRect(&icon, MONITOR_DEFAULTTOPRIMARY)
        : MonitorFromWindow(panel, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info = {0};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &info.rcMonitor, 0);
        info.rcWork = info.rcMonitor;
    }
    trayMonitorRect = info.rcMonitor;
    if (found) {
        trayIconRect = icon;
    } else {
        SetRect(&trayIconRect, info.rcMonitor.right - 24, info.rcMonitor.bottom - 24,
                info.rcMonitor.right - 4, info.rcMonitor.bottom - 4);
    }

    panelDpi = 96;
    if (panel) {
        SetWindowPos(panel, NULL, info.rcMonitor.left, info.rcMonitor.top, 1, 1,
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW);
        UINT dpi = GetDpiForWindow(panel);
        if (dpi) panelDpi = dpi;
    }
}

static void positionPanel(void) {
    captureTrayAnchor();
    int width = px(PANEL_WIDTH);
    int height = px(panelHeight());
    const int gap = px(6);
    RECT monitor = trayMonitorRect;
    POINT origin;

    if (trayIconRect.top >= monitor.bottom - px(64)) {
        origin.x = (trayIconRect.left + trayIconRect.right - width) / 2;
        origin.y = trayIconRect.top - gap - height;
    } else if (trayIconRect.bottom <= monitor.top + px(64)) {
        origin.x = (trayIconRect.left + trayIconRect.right - width) / 2;
        origin.y = trayIconRect.bottom + gap;
    } else if (trayIconRect.left >= monitor.right - px(64)) {
        origin.x = trayIconRect.left - gap - width;
        origin.y = trayIconRect.top;
    } else {
        origin.x = trayIconRect.right + gap;
        origin.y = trayIconRect.top;
    }

    if (origin.x < monitor.left + gap) origin.x = monitor.left + gap;
    if (origin.x + width > monitor.right - gap) origin.x = monitor.right - gap - width;
    if (origin.y < monitor.top + gap) origin.y = monitor.top + gap;
    if (origin.y + height > monitor.bottom - gap) origin.y = monitor.bottom - gap - height;

    HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                     px(16), px(16));
    SetWindowRgn(panel, region, TRUE);
    SetWindowPos(panel, HWND_TOPMOST, origin.x, origin.y, width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void openPanel(int mode) {
    panelMode = mode;
    panelHover = -1;
    startupEnabled = startupRegistered();
    positionPanel();
    InvalidateRect(panel, NULL, TRUE);
    SetForegroundWindow(panel);
    SetFocus(panel);
}

static void closePanel(void) {
    ShowWindow(panel, SW_HIDE);
    panelHover = -1;
    panelPressed = -1;
    panelTracking = FALSE;
}

static int panelHit(int x, int y) {
    if (x < px(PANEL_PAD_X) || x >= px(PANEL_WIDTH - PANEL_PAD_X)) return -1;
    int count = 0;
    const PanelRow *rows = panelRowsForMode(panelMode, &count);
    for (int i = 0; i < count; ++i) {
        if (y >= px(rows[i].top) && y < px(rows[i].bottom)) return i;
    }
    return -1;
}

static void panelChoose(int index) {
    int count = 0;
    const PanelRow *rows = panelRowsForMode(panelMode, &count);
    if (index < 0 || index >= count) return;

    switch (rows[index].action) {
    case ACT_TOGGLE_AWAKE:
        setEnabled(!active());
        InvalidateRect(panel, NULL, FALSE);
        return;
    case ACT_OPEN_TIMEOUT:
        openPanel(PANEL_TIMEOUT);
        return;
    case ACT_TOGGLE_STARTUP:
        toggleStartup();
        InvalidateRect(panel, NULL, FALSE);
        return;
    case ACT_DISPLAY_OFF:
        displayOffNow();
        closePanel();
        return;
    case ACT_QUIT:
        closePanel();
        DestroyWindow(tray.hWnd);
        return;
    case ACT_BACK:
        openPanel(PANEL_MAIN);
        return;
    case ACT_TIMEOUT_PRESET:
        setMinutes(rows[index].value);
        InvalidateRect(panel, NULL, FALSE);
        return;
    case ACT_TIMEOUT_CUSTOM: {
        closePanel();
        INT_PTR value = DialogBoxW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_TIMEOUT),
                                   tray.hWnd, customDialog);
        if (value > 0) setMinutes((DWORD)value);
        openPanel(PANEL_TIMEOUT);
        return;
    }
    default:
        return;
    }
}

static LRESULT CALLBACK panelProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        drawPanel(window, dc);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!panelTracking) {
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, window, 0 };
            panelTracking = TrackMouseEvent(&tme);
        }
        int next = panelHit(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (next != panelHover) {
            panelHover = next;
            InvalidateRect(window, NULL, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        panelTracking = FALSE;
        if (panelHover != -1) {
            panelHover = -1;
            InvalidateRect(window, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        int hit = panelHit(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        panelPressed = hit;
        panelHover = hit;
        SetCapture(window);
        InvalidateRect(window, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        int released = panelHit(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        int pressed = panelPressed;
        panelPressed = -1;
        panelTracking = FALSE;
        if (GetCapture() == window) ReleaseCapture();
        panelHover = released;
        InvalidateRect(window, NULL, FALSE);
        if (pressed >= 0 && pressed == released) panelChoose(pressed);
        return 0;
    }
    case WM_CAPTURECHANGED:
        panelTracking = FALSE;
        if (panelPressed != -1) {
            panelPressed = -1;
            InvalidateRect(window, NULL, FALSE);
        }
        return 0;
    case WM_KEYDOWN: {
        int count = 0;
        const PanelRow *rows = panelRowsForMode(panelMode, &count);
        if (wParam == VK_ESCAPE) {
            closePanel();
        } else if ((wParam == VK_BACK || wParam == VK_LEFT) && panelMode == PANEL_TIMEOUT) {
            openPanel(PANEL_MAIN);
        } else if (wParam == VK_RIGHT && panelMode == PANEL_MAIN &&
                   panelHover >= 0 && panelHover < count &&
                   rows[panelHover].action == ACT_OPEN_TIMEOUT) {
            openPanel(PANEL_TIMEOUT);
        } else if (wParam == VK_DOWN && count > 0) {
            panelHover = (panelHover + 1) % count;
            InvalidateRect(window, NULL, FALSE);
        } else if (wParam == VK_UP && count > 0) {
            panelHover = panelHover <= 0 ? count - 1 : panelHover - 1;
            InvalidateRect(window, NULL, FALSE);
        } else if ((wParam == VK_RETURN || wParam == VK_SPACE) &&
                   panelHover >= 0 && panelHover < count) {
            panelChoose(panelHover);
        }
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) closePanel();
        return 0;
    case WM_NCHITTEST: return HTCLIENT;
    case WM_SETTINGCHANGE: {
        BOOL useDark = darkTheme();
        DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));
        InvalidateRect(window, NULL, FALSE);
        return 0;
    }
    default: return DefWindowProcW(window, message, wParam, lParam);
    }
}

static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == taskbarCreated) {
        updateTray(TRUE);
        return 0;
    }
    switch (message) {
    case TRAY_EVENT: {
        UINT event = LOWORD(lParam);
        if (event == NIN_SELECT || event == NIN_KEYSELECT || event == WM_CONTEXTMENU) {
            openPanel(PANEL_MAIN);
        }
        return 0;
    }
    case ENABLE:
        if (!active()) setEnabled(TRUE);
        return 0;
    case WM_TIMER:
        if (wParam == IDLE_TIMER) checkIdle();
        return 0;
    case WM_POWERBROADCAST:
        // A manual sleep can invalidate the old request. Renew once on resume.
        if (wParam == PBT_APMRESUMEAUTOMATIC && active()) setEnabled(TRUE);
        return TRUE;
    case WM_DESTROY:
        releaseRequest();
        Shell_NotifyIconW(NIM_DELETE, &tray);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show) {
    (void)previous;
    (void)command;
    (void)show;
    HANDLE single = CreateMutexW(NULL, FALSE, L"Local\\DimLid.Tray");
    if (!single) {
        MessageBoxW(NULL, L"无法启动息幕，请稍后重试。", title, MB_ICONERROR);
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(windowClass, title);
        if (existing) PostMessageW(existing, ENABLE, 0, 0);
        CloseHandle(single);
        return 0;
    }

    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    activeIcon = LoadIconW(instance, MAKEINTRESOURCEW(2));
    idleIcon = LoadIconW(instance, MAKEINTRESOURCEW(3));
    WNDCLASSW cls = {0};
    cls.hInstance = instance;
    cls.lpfnWndProc = windowProc;
    cls.lpszClassName = windowClass;
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    if (taskbarCreated && activeIcon && idleIcon && RegisterClassW(&cls)) {
        // A hidden top-level window receives power and Explorer restart broadcasts.
        tray.hWnd = CreateWindowExW(WS_EX_TOOLWINDOW, windowClass, title, WS_POPUP,
                                    0, 0, 0, 0, NULL, NULL, instance, NULL);
    }
    if (!tray.hWnd) {
        MessageBoxW(NULL, L"无法创建息幕托盘窗口。", title, MB_ICONERROR);
        CloseHandle(single);
        return 1;
    }
    tray.cbSize = sizeof(tray);
    tray.uID = 1;
    tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    tray.uCallbackMessage = TRAY_EVENT;
    WNDCLASSW panelClassInfo = {0};
    panelClassInfo.hInstance = instance;
    panelClassInfo.lpfnWndProc = panelProc;
    panelClassInfo.lpszClassName = panelClass;
    panelClassInfo.hCursor = LoadCursorW(NULL, IDC_ARROW);
    panelClassInfo.hbrBackground = NULL;
    RegisterClassW(&panelClassInfo);
    panel = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                            panelClass, title, WS_POPUP, 0, 0, PANEL_WIDTH, panelHeight(),
                            NULL, NULL, instance, NULL);
    if (!panel) {
        trayUnavailable();
        return 1;
    }
    SetWindowLongPtrW(panel, GWL_STYLE, WS_POPUP);
    BOOL dark = darkTheme();
    BOOL useDark = dark;
    DwmSetWindowAttribute(panel, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));
    HRGN region = CreateRoundRectRgn(0, 0, PANEL_WIDTH, panelHeight(), 16, 16);
    SetWindowRgn(panel, region, TRUE);
    DWORD size = sizeof(minutes);
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey, timeoutValue, RRF_RT_REG_DWORD,
                     NULL, &minutes, &size) != ERROR_SUCCESS ||
        (minutes > MAX_MINUTES && minutes != alwaysOn)) {
        minutes = 0;
    }
    startupEnabled = startupRegistered();
    if (registerTray()) setEnabled(TRUE);
    else trayUnavailable();

    MSG message;
    int result;
    while ((result = GetMessageW(&message, NULL, 0, 0)) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (IsWindow(tray.hWnd)) DestroyWindow(tray.hWnd);
    if (IsWindow(panel)) DestroyWindow(panel);
    CloseHandle(single);
    return result == -1;
}
