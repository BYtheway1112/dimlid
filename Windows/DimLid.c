// Build from Windows/ with Zig: zig cc -target x86_64-windows-gnu -Os -s
//   -Wl,--subsystem,windows DimLid.c DimLid.rc -luser32 -lshell32 -ladvapi32 -o DimLid.exe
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

enum { PANEL_MAIN, PANEL_TIMEOUT };
enum { PANEL_WIDTH = 288, PANEL_MAIN_HEIGHT = 164, PANEL_TIMEOUT_HEIGHT = 334 };

static BOOL darkTheme(void) {
    DWORD value = 1;
    DWORD size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER,
                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &value, &size);
    return value == 0;
}

static COLORREF panelBackground(void) { return darkTheme() ? RGB(30, 30, 32) : RGB(250, 250, 250); }
static COLORREF panelText(void) { return darkTheme() ? RGB(245, 245, 247) : RGB(35, 35, 38); }
static COLORREF panelSecondary(void) { return darkTheme() ? RGB(160, 160, 166) : RGB(164, 164, 170); }
static COLORREF panelDivider(void) { return darkTheme() ? RGB(64, 64, 68) : RGB(226, 226, 230); }
static COLORREF panelHoverColor(void) { return darkTheme() ? RGB(52, 52, 56) : RGB(240, 241, 244); }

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
    if (minutes != alwaysOn) {
        LASTINPUTINFO input = {sizeof(input), 0};
        if (!GetLastInputInfo(&input) || !SetTimer(tray.hWnd, IDLE_TIMER, 1000, NULL)) {
            displayModeFailed();
            return;
        }
        lastInput = input.dwTime;
        idleSince = GetTickCount64();
    }
    // Allow a custom interval longer than the system's display timeout.
    holdDisplay();
}

static void checkIdle(void) {
    if (!active() || !minutes || minutes == alwaysOn) return;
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
    } else if (displayRequest != INVALID_HANDLE_VALUE && now - idleSince >= minutes * 60000ULL) {
        // Only turn off the monitors once per idle period. Keep the system request.
        releaseDisplay();
        DefWindowProcW(tray.hWnd, WM_SYSCOMMAND, SC_MONITORPOWER, 2);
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

static INT_PTR CALLBACK customDialog(HWND dialog, UINT message, WPARAM wParam, LPARAM lParam) {
    (void)lParam;
    if (message == WM_INITDIALOG) {
        DWORD initial = minutes && minutes != alwaysOn ? minutes : 15;
        SetDlgItemInt(dialog, IDC_MINUTES, initial, FALSE);
        SendDlgItemMessageW(dialog, IDC_MINUTES, EM_SETSEL, 0, -1);
        return TRUE;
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

static void panelFont(HDC dc, int size, BOOL bold, COLORREF color) {
    HFONT font = CreateFontW(-size, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL,
                             FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                             L"Microsoft YaHei UI");
    SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
}

static void drawDivider(HDC dc, int y) {
    HPEN pen = CreatePen(PS_SOLID, 1, panelDivider());
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, 16, y, NULL);
    LineTo(dc, PANEL_WIDTH - 16, y);
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void drawDot(HDC dc, int x, int y, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    HGDIOBJ old = SelectObject(dc, brush);
    Ellipse(dc, x, y, x + 10, y + 10);
    SelectObject(dc, old);
    DeleteObject(brush);
}

static void drawCheck(HDC dc, int x, int y) {
    HPEN pen = CreatePen(PS_SOLID, 2, panelText());
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, x, y + 8, NULL);
    LineTo(dc, x + 5, y + 13);
    LineTo(dc, x + 14, y + 2);
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void drawChevron(HDC dc, int x, int y) {
    HPEN pen = CreatePen(PS_SOLID, 2, panelText());
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, x, y, NULL);
    LineTo(dc, x + 6, y + 6);
    LineTo(dc, x, y + 12);
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void drawPanelItemAt(HDC dc, int index, const WCHAR *text, BOOL checked, BOOL arrow, int y) {
    if (panelHover == index) {
        HBRUSH brush = CreateSolidBrush(panelHoverColor());
        RECT hover = {8, y - 2, PANEL_WIDTH - 8, y + 32};
        FillRect(dc, &hover, brush);
        DeleteObject(brush);
    }
    if (checked) drawCheck(dc, 20, y + 8);
    panelFont(dc, 15, FALSE, panelText());
    TextOutW(dc, checked ? 48 : 24, y + 7, text, lstrlenW(text));
    if (arrow) drawChevron(dc, PANEL_WIDTH - 28, y + 10);
}

static const WCHAR *timeoutLabel(void) {
    static WCHAR text[48];
    if (minutes == 0) return L"自动熄屏";
    if (minutes == alwaysOn) return L"自动熄屏  ·  常亮";
    wsprintfW(text, L"自动熄屏  ·  %lu 分钟", minutes);
    return text;
}

static int panelHeight(void) {
    return panelMode == PANEL_TIMEOUT ? PANEL_TIMEOUT_HEIGHT : PANEL_MAIN_HEIGHT;
}

static void drawPanel(HWND window, HDC dc) {
    RECT client;
    GetClientRect(window, &client);
    HBRUSH background = CreateSolidBrush(panelBackground());
    FillRect(dc, &client, background);
    DeleteObject(background);

    panelFont(dc, 16, TRUE, panelText());
    drawDot(dc, 18, 16, active() ? RGB(47, 191, 104) : RGB(166, 166, 171));
    TextOutW(dc, 36, 11, active() ? L"关闭防休眠" : L"开启防休眠",
             active() ? 5 : 5);
    panelFont(dc, 12, FALSE, panelSecondary());
    const WCHAR *status = active() ? (minutes == alwaysOn ? L"已开启  ·  保持屏幕常亮" :
                                      minutes ? L"已开启  ·  空闲后自动熄屏" :
                                                L"已开启  ·  熄屏跟随系统") :
                                      L"已关闭  ·  跟随系统休眠";
    TextOutW(dc, 36, 35, status, lstrlenW(status));
    drawDivider(dc, 58);

    if (panelMode == PANEL_MAIN) {
        drawPanelItemAt(dc, 1, timeoutLabel(), FALSE, TRUE, 70);
        drawPanelItemAt(dc, 2, L"退出息幕", FALSE, FALSE, 106);
        drawDivider(dc, 144);
    } else {
        panelFont(dc, 14, TRUE, panelText());
        TextOutW(dc, 20, 72, L"自动熄屏", 4);
        drawPanelItemAt(dc, 0, L"15 分钟", minutes == 15, FALSE, 94);
        drawPanelItemAt(dc, 1, L"30 分钟", minutes == 30, FALSE, 126);
        drawPanelItemAt(dc, 2, L"1 小时", minutes == 60, FALSE, 158);
        drawPanelItemAt(dc, 3, L"3 小时", minutes == 180, FALSE, 190);
        drawPanelItemAt(dc, 4, L"自定义…", minutes && minutes != alwaysOn && minutes != 15 &&
                        minutes != 30 && minutes != 60 && minutes != 180, FALSE, 222);
        drawDivider(dc, 252);
        drawPanelItemAt(dc, 5, L"跟随系统", minutes == 0, FALSE, 264);
        drawPanelItemAt(dc, 6, L"保持屏幕常亮", minutes == alwaysOn, FALSE, 296);
    }
}

static void positionPanel(void) {
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    POINT point;
    GetCursorPos(&point);
    int width = PANEL_WIDTH;
    int height = panelHeight();
    int x = point.x - width + 8;
    int y = point.y - height - 8;
    if (x < work.left + 8) x = work.left + 8;
    if (y < work.top + 8) y = point.y + 8;
    if (y + height > work.bottom - 8) y = work.bottom - height - 8;
    HRGN region = CreateRoundRectRgn(0, 0, width, height, 16, 16);
    SetWindowRgn(panel, region, TRUE);
    SetWindowPos(panel, HWND_TOPMOST, x, y, width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

static void openPanel(int mode) {
    panelMode = mode;
    panelHover = -1;
    positionPanel();
    InvalidateRect(panel, NULL, TRUE);
    SetForegroundWindow(panel);
    SetFocus(panel);
}

static void closePanel(void) {
    ShowWindow(panel, SW_HIDE);
    panelHover = -1;
}

static int panelHit(int y) {
    if (panelMode == PANEL_MAIN) {
        if (y >= 4 && y < 58) return 0;
        if (y >= 62 && y < 102) return 1;
        if (y >= 102 && y < 140) return 2;
        return -1;
    }
    if (y >= 88 && y < 248) return (y - 88) / 32;
    if (y >= 258 && y < 330) return 5 + (y - 258) / 32;
    return -1;
}

static void panelChoose(int index) {
    if (panelMode == PANEL_MAIN) {
        if (index == 0) { setEnabled(!active()); openPanel(PANEL_MAIN); return; }
        if (index == 1) { openPanel(PANEL_TIMEOUT); return; }
        if (index == 2) { closePanel(); DestroyWindow(tray.hWnd); return; }
    } else {
        if (index == 0) setMinutes(15);
        if (index == 1) setMinutes(30);
        if (index == 2) setMinutes(60);
        if (index == 3) setMinutes(180);
        if (index == 4) {
            closePanel();
            INT_PTR value = DialogBoxW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDD_TIMEOUT),
                                       tray.hWnd, customDialog);
            if (value > 0) setMinutes((DWORD)value);
            openPanel(PANEL_TIMEOUT);
            return;
        }
        if (index == 5) setMinutes(0);
        if (index == 6) setMinutes(alwaysOn);
        openPanel(PANEL_TIMEOUT);
        return;
    }
    closePanel();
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
        int next = panelHit(GET_Y_LPARAM(lParam));
        if (next != panelHover) { panelHover = next; InvalidateRect(window, NULL, FALSE); }
        return 0;
    }
    case WM_LBUTTONUP:
        panelChoose(panelHit(GET_Y_LPARAM(lParam)));
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) closePanel();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) closePanel();
        return 0;
    case WM_NCHITTEST: return HTCLIENT;
    case WM_SETTINGCHANGE:
        InvalidateRect(window, NULL, TRUE);
        return 0;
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
            POINT point = {GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)};
            if (event == NIN_KEYSELECT || (point.x == -1 && point.y == -1)) {
                GetCursorPos(&point);
            }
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
