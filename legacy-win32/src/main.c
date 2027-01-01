#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <math.h>

#pragma comment(lib, "winhttp.lib")

#define WM_TRAYICON (WM_APP + 1)
#define WM_REFRESH_DONE (WM_APP + 2)
#define WM_SHOW_SETTINGS (WM_APP + 3)
#define TIMER_REFRESH 1
#define TIMER_FULLSCREEN 2
#define IDM_REFRESH 1001
#define IDM_SETTINGS 1002
#define IDM_PLATFORM 1003
#define IDM_EXIT 1004
#define IDM_TOGGLE_PILL 1005
#define IDM_TOGGLE_AUTOSTART 1006
#define IDC_KEY 2001
#define IDC_INTERVAL 2002
#define IDC_THRESHOLD 2003
#define IDC_AUTOSTART 2004
#define IDC_SHOWPILL 2005
#define IDC_SAVE 2006
#define IDC_CANCEL 2007

static const wchar_t *PILL_CLASS = L"DeepSeekBalancePill";
static const wchar_t *SETTINGS_CLASS = L"DeepSeekBalanceSettings";
static const wchar_t *APP_NAME = L"DeepSeekBalance";

typedef struct {
    int intervalSec;      /* 30..3600, default 300 */
    double threshold;     /* yuan, default 5 */
    int showPill;
    int autostart;
    int hasPos;
    int posX, posY;
} Config;

typedef struct {
    int ok;
    int httpStatus;
    wchar_t error[128];
    int hasCNY, hasUSD;
    double cnyTotal, cnyGranted, cnyTopped;
    double usdTotal, usdGranted, usdTopped;
    wchar_t updated[64];
} Balance;

static HINSTANCE g_inst;
static HWND g_pill, g_settings;
static Config g_cfg;
static Balance g_bal;
static int g_hasBalance = 0;
static int g_refreshing = 0;
static int g_lowNotified = 0;
static int g_hiddenFullscreen = 0;
static NOTIFYICONDATAW g_nid;
static wchar_t g_appDir[MAX_PATH];
static wchar_t g_configPath[MAX_PATH];
static wchar_t g_keyPath[MAX_PATH];
static char *g_keyUtf8 = NULL; /* in memory only */

static int Scale(int v) {
    UINT dpi = 96;
    if (g_pill) {
        HMODULE u = GetModuleHandleW(L"user32.dll");
        typedef UINT (WINAPI *PFN)(HWND);
        PFN fn = u ? (PFN)GetProcAddress(u, "GetDpiForWindow") : NULL;
        if (fn) dpi = fn(g_pill);
    }
    return MulDiv(v, (int)dpi, 96);
}

static void EnsureAppDir(void) {
    wchar_t appdata[MAX_PATH] = {0};
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appdata)))
        wcscpy_s(appdata, MAX_PATH, L".");
    swprintf_s(g_appDir, MAX_PATH, L"%s\\DeepSeekBalance", appdata);
    CreateDirectoryW(g_appDir, NULL);
    swprintf_s(g_configPath, MAX_PATH, L"%s\\config.ini", g_appDir);
    swprintf_s(g_keyPath, MAX_PATH, L"%s\\key.dat", g_appDir);
}

static int ConfigExists(void) {
    return GetFileAttributesW(g_configPath) != INVALID_FILE_ATTRIBUTES;
}

static void LoadConfig(void) {
    g_cfg.intervalSec = GetPrivateProfileIntW(L"settings", L"intervalSec", 300, g_configPath);
    if (g_cfg.intervalSec < 30) g_cfg.intervalSec = 30;
    if (g_cfg.intervalSec > 3600) g_cfg.intervalSec = 3600;
    wchar_t buf[64];
    GetPrivateProfileStringW(L"settings", L"threshold", L"5", buf, 64, g_configPath);
    g_cfg.threshold = wcstod(buf, NULL);
    if (g_cfg.threshold < 0) g_cfg.threshold = 5;
    g_cfg.showPill = GetPrivateProfileIntW(L"settings", L"showPill", 1, g_configPath);
    g_cfg.autostart = GetPrivateProfileIntW(L"settings", L"autostart", 1, g_configPath);
    g_cfg.hasPos = GetPrivateProfileIntW(L"settings", L"hasPos", 0, g_configPath);
    g_cfg.posX = GetPrivateProfileIntW(L"settings", L"posX", 0, g_configPath);
    g_cfg.posY = GetPrivateProfileIntW(L"settings", L"posY", 0, g_configPath);
}

static void SaveConfig(void) {
    wchar_t buf[64];
    swprintf_s(buf, 64, L"%d", g_cfg.intervalSec);
    WritePrivateProfileStringW(L"settings", L"intervalSec", buf, g_configPath);
    swprintf_s(buf, 64, L"%.2f", g_cfg.threshold);
    WritePrivateProfileStringW(L"settings", L"threshold", buf, g_configPath);
    WritePrivateProfileStringW(L"settings", L"showPill", g_cfg.showPill ? L"1" : L"0", g_configPath);
    WritePrivateProfileStringW(L"settings", L"autostart", g_cfg.autostart ? L"1" : L"0", g_configPath);
    WritePrivateProfileStringW(L"settings", L"hasPos", g_cfg.hasPos ? L"1" : L"0", g_configPath);
    swprintf_s(buf, 64, L"%d", g_cfg.posX);
    WritePrivateProfileStringW(L"settings", L"posX", buf, g_configPath);
    swprintf_s(buf, 64, L"%d", g_cfg.posY);
    WritePrivateProfileStringW(L"settings", L"posY", buf, g_configPath);
}

/* ---- DPAPI key storage ---- */
static int SaveKey(const char *utf8) {
    DATA_BLOB in, out;
    in.pbData = (BYTE *)utf8;
    in.cbData = (DWORD)strlen(utf8);
    if (!CryptProtectData(&in, L"DeepSeekBalance", NULL, NULL, NULL, 0, &out))
        return 0;
    HANDLE f = CreateFileW(g_keyPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    int ok = 0;
    if (f != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        ok = WriteFile(f, out.pbData, out.cbData, &written, NULL) && written == out.cbData;
        CloseHandle(f);
    }
    LocalFree(out.pbData);
    return ok;
}

static char *LoadKey(void) {
    HANDLE f = CreateFileW(g_keyPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(f, NULL);
    if (size == INVALID_FILE_SIZE || size == 0 || size > 65536) { CloseHandle(f); return NULL; }
    BYTE *buf = (BYTE *)malloc(size);
    DWORD read = 0;
    ReadFile(f, buf, size, &read, NULL);
    CloseHandle(f);
    DATA_BLOB in, out;
    in.pbData = buf; in.cbData = read;
    char *result = NULL;
    if (CryptUnprotectData(&in, NULL, NULL, NULL, NULL, 0, &out)) {
        result = (char *)malloc(out.cbData + 1);
        memcpy(result, out.pbData, out.cbData);
        result[out.cbData] = 0;
        SecureZeroMemory(out.pbData, out.cbData);
        LocalFree(out.pbData);
    }
    SecureZeroMemory(buf, size);
    free(buf);
    return result;
}

static void SetKeyUtf8(char *k) {
    if (g_keyUtf8) { SecureZeroMemory(g_keyUtf8, strlen(g_keyUtf8)); free(g_keyUtf8); }
    g_keyUtf8 = k;
}

/* ---- Autostart ---- */
static void ApplyAutostart(void) {
    HKEY hk;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0, KEY_SET_VALUE, &hk) != ERROR_SUCCESS) return;
    if (g_cfg.autostart) {
        wchar_t exe[MAX_PATH], val[MAX_PATH + 4];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        swprintf_s(val, MAX_PATH + 4, L"\"%s\"", exe);
        RegSetValueExW(hk, APP_NAME, 0, REG_SZ, (BYTE *)val,
                       (DWORD)((wcslen(val) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hk, APP_NAME);
    }
    RegCloseKey(hk);
}

/* ---- Balance fetch (background thread) ---- */
static int ParseField(const char *obj, const char *field, double *out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", field);
    const char *p = strstr(obj, pat);
    if (!p) return 0;
    p = strchr(p + strlen(pat), ':');
    if (!p) return 0;
    p++;
    while (*p == ' ' || *p == '"') p++;
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p) return 0;
    *out = v;
    return 1;
}

static void ParseBalanceJson(const char *json, Balance *b) {
    const char *p = json;
    while ((p = strstr(p, "\"currency\"")) != NULL) {
        char obj[512];
        size_t len = strlen(p);
        if (len > 500) len = 500;
        memcpy(obj, p, len); obj[len] = 0;
        /* cut at next currency to avoid bleeding into next object */
        char *next = strstr(obj + 10, "\"currency\"");
        if (next) *next = 0;
        double total = 0, granted = 0, topped = 0;
        ParseField(obj, "total_balance", &total);
        ParseField(obj, "granted_balance", &granted);
        ParseField(obj, "topped_up_balance", &topped);
        if (strstr(obj, "\"CNY\"")) {
            b->hasCNY = 1; b->cnyTotal = total; b->cnyGranted = granted; b->cnyTopped = topped;
        } else if (strstr(obj, "\"USD\"")) {
            b->hasUSD = 1; b->usdTotal = total; b->usdGranted = granted; b->usdTopped = topped;
        }
        p += 10;
    }
}

static DWORD WINAPI FetchThread(LPVOID param) {
    (void)param;
    Balance *b = (Balance *)calloc(1, sizeof(Balance));
    char *keyCopy = NULL;
    if (g_keyUtf8) keyCopy = _strdup(g_keyUtf8);
    if (!keyCopy || !keyCopy[0]) {
        wcscpy_s(b->error, 128, L"未设置 API Key");
        PostMessageW(g_pill, WM_REFRESH_DONE, 0, (LPARAM)b);
        free(keyCopy);
        return 0;
    }
    HINTERNET session = WinHttpOpen(L"DeepSeekBalance/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        wcscpy_s(b->error, 128, L"网络初始化失败");
        goto done;
    }
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);
    HINTERNET conn = WinHttpConnect(session, L"api.deepseek.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", L"/user/balance", NULL,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : NULL;
    if (!req) {
        wcscpy_s(b->error, 128, L"无法连接 DeepSeek（检查网络/代理）");
        if (conn) WinHttpCloseHandle(conn);
        WinHttpCloseHandle(session);
        goto done;
    }
    {
        wchar_t header[1024];
        wchar_t wkey[768] = {0};
        MultiByteToWideChar(CP_UTF8, 0, keyCopy, -1, wkey, 768);
        swprintf_s(header, 1024, L"Authorization: Bearer %s\r\nAccept: application/json\r\n", wkey);
        SecureZeroMemory(wkey, sizeof(wkey));
        BOOL sent = WinHttpSendRequest(req, header, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
        SecureZeroMemory(header, sizeof(header));
        if (!sent || !WinHttpReceiveResponse(req, NULL)) {
            wcscpy_s(b->error, 128, L"网络请求失败（断网或代理问题）");
        } else {
            DWORD status = 0, slen = sizeof(status);
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen, WINHTTP_NO_HEADER_INDEX);
            b->httpStatus = (int)status;
            char *body = NULL; size_t bodyLen = 0, cap = 0;
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
                if (bodyLen + avail + 1 > cap) {
                    cap = (bodyLen + avail + 1) * 2;
                    body = (char *)realloc(body, cap);
                }
                DWORD got = 0;
                if (!WinHttpReadData(req, body + bodyLen, avail, &got) || got == 0) break;
                bodyLen += got;
                if (bodyLen > 262144) break;
            }
            if (body) body[bodyLen] = 0;
            if (status == 200 && body) {
                ParseBalanceJson(body, b);
                if (b->hasCNY || b->hasUSD) b->ok = 1;
                else wcscpy_s(b->error, 128, L"返回数据无法解析");
            } else if (status == 401 || status == 403) {
                wcscpy_s(b->error, 128, L"API Key 无效（401/403）");
            } else if (status == 402) {
                wcscpy_s(b->error, 128, L"余额不足（402）");
            } else {
                swprintf_s(b->error, 128, L"请求失败 HTTP %d", (int)status);
            }
            free(body);
        }
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
done:
    if (keyCopy) { SecureZeroMemory(keyCopy, strlen(keyCopy)); free(keyCopy); }
    SYSTEMTIME st; GetLocalTime(&st);
    swprintf_s(b->updated, 64, L"%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond);
    PostMessageW(g_pill, WM_REFRESH_DONE, 0, (LPARAM)b);
    return 0;
}

static void StartRefresh(void) {
    if (g_refreshing) return;
    g_refreshing = 1;
    HANDLE th = CreateThread(NULL, 0, FetchThread, NULL, 0, NULL);
    if (th) CloseHandle(th);
    else g_refreshing = 0;
}

static double PrimaryBalance(int *isCNY) {
    if (g_bal.hasCNY) { *isCNY = 1; return g_bal.cnyTotal; }
    *isCNY = 0; return g_bal.usdTotal;
}

static void PillText(wchar_t *buf, size_t n, int *low) {
    *low = 0;
    if (!g_hasBalance || !g_bal.ok) {
        wcscpy_s(buf, n, L"DS --");
        return;
    }
    int isCNY; double v = PrimaryBalance(&isCNY);
    if (v < g_cfg.threshold) *low = 1;
    swprintf_s(buf, n, L"DS %s%.2f", isCNY ? L"\x00A5" : L"$", v);
}

static void UpdateTrayTip(void) {
    wchar_t tip[256];
    if (g_hasBalance && g_bal.ok) {
        wchar_t lines[256] = L"";
        if (g_bal.hasCNY)
            swprintf_s(lines + wcslen(lines), 256 - wcslen(lines),
                L"CNY 总 %.2f（赠送 %.2f / 充值 %.2f）\n",
                g_bal.cnyTotal, g_bal.cnyGranted, g_bal.cnyTopped);
        if (g_bal.hasUSD)
            swprintf_s(lines + wcslen(lines), 256 - wcslen(lines),
                L"USD 总 %.2f（赠送 %.2f / 充值 %.2f）\n",
                g_bal.usdTotal, g_bal.usdGranted, g_bal.usdTopped);
        swprintf_s(tip, 256, L"DeepSeek 余额\n%s更新 %s（双击刷新）", lines, g_bal.updated);
    } else if (g_hasBalance) {
        swprintf_s(tip, 256, L"DeepSeek 余额获取失败\n%s\n更新 %s", g_bal.error, g_bal.updated);
    } else {
        wcscpy_s(tip, 256, L"DeepSeek 余额（查询中…）");
    }
    wcsncpy_s(g_nid.szTip, 128, tip, _TRUNCATE);
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void ResizePill(void) {
    wchar_t text[64]; int low;
    PillText(text, 64, &low);
    HDC dc = GetDC(g_pill);
    HFONT font = CreateFontW(-Scale(13), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0,
        DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI Variable Text");
    HFONT old = (HFONT)SelectObject(dc, font);
    SIZE sz; GetTextExtentPoint32W(dc, text, (int)wcslen(text), &sz);
    SelectObject(dc, old); DeleteObject(font); ReleaseDC(g_pill, dc);
    int w = sz.cx + Scale(36);
    int h = Scale(32);
    RECT r; GetWindowRect(g_pill, &r);
    int x = r.left, y = r.top;
    if (!g_cfg.hasPos) {
        MONITORINFO mi; mi.cbSize = sizeof(mi);
        GetMonitorInfoW(MonitorFromWindow(g_pill, MONITOR_DEFAULTTOPRIMARY), &mi);
        int taskbarH = mi.rcMonitor.bottom - mi.rcWork.bottom;
        if (taskbarH < Scale(32) || taskbarH > Scale(120)) taskbarH = Scale(48);
        x = mi.rcWork.right - w - Scale(250); /*避开时钟/托盘区*/
        y = mi.rcMonitor.bottom - taskbarH + (taskbarH - h) / 2;
    }
    SetWindowPos(g_pill, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, h, h);
    SetWindowRgn(g_pill, rgn, TRUE);
    InvalidateRect(g_pill, NULL, TRUE);
}

static void ApplyPillVisibility(void) {
    if (g_cfg.showPill && !g_hiddenFullscreen)
        ShowWindow(g_pill, SW_SHOWNOACTIVATE);
    else
        ShowWindow(g_pill, SW_HIDE);
}

static void ShowContextMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_REFRESH, L"立即刷新");
    AppendMenuW(menu, MF_STRING, IDM_SETTINGS, L"设置…");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (g_cfg.showPill ? MF_CHECKED : 0), IDM_TOGGLE_PILL, L"显示药丸浮窗");
    AppendMenuW(menu, MF_STRING | (g_cfg.autostart ? MF_CHECKED : 0), IDM_TOGGLE_AUTOSTART, L"开机自启");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_PLATFORM, L"打开 DeepSeek 平台");
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出");
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

static void OpenSettings(void); /* fwd */

static void HandleMenu(int id) {
    switch (id) {
    case IDM_REFRESH: StartRefresh(); break;
    case IDM_SETTINGS: OpenSettings(); break;
    case IDM_PLATFORM:
        ShellExecuteW(NULL, L"open", L"https://platform.deepseek.com/", NULL, NULL, SW_SHOWNORMAL);
        break;
    case IDM_TOGGLE_PILL:
        g_cfg.showPill = !g_cfg.showPill; SaveConfig(); ApplyPillVisibility();
        break;
    case IDM_TOGGLE_AUTOSTART:
        g_cfg.autostart = !g_cfg.autostart; SaveConfig(); ApplyAutostart();
        break;
    case IDM_EXIT:
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        break;
    }
}

/* ---- Settings window (Fluent, owner-drawn) ---- */
#define IDC_EYE 2008
#define IDC_CHIP0 2010 /* 2010..2013 preset chips */

typedef struct {
    int dark;
    COLORREF bg, card, border, text, sub, input, inputBorder;
    COLORREF brand, brandHover, chipBg, chipText, toggleOff, divider;
    COLORREF chipTintBg, chipTintText;
} Theme;

static Theme g_th;
static int g_setDpi = 96;
static int s_autostart = 1, s_showPill = 1, s_showKey = 0;
static int s_hoverId = 0;
static HBRUSH g_inputBrush = NULL;
static const int PRESETS[4] = {30, 60, 300, 900};
static const wchar_t *PRESET_LABELS[4] = {L"30 秒", L"1 分钟", L"5 分钟", L"15 分钟"};

/* logical layout (96dpi units), client 520 x 648 */
#define SET_W 520
#define SET_H 672
#define CARD_X 28
#define CARD_W 464

static int S(int v) { return MulDiv(v, g_setDpi, 96); }

static int SystemDark(void) {
    DWORD v = 1, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &sz) == ERROR_SUCCESS)
        return v == 0;
    return 1;
}

static void LoadTheme(void) {
    g_th.dark = SystemDark();
    g_th.brand = RGB(0x4D, 0x6B, 0xFE);
    if (g_th.dark) {
        g_th.bg = RGB(0x20, 0x20, 0x20);
        g_th.card = RGB(0x2B, 0x2B, 0x2B);
        g_th.border = RGB(0x3D, 0x3D, 0x3D);
        g_th.text = RGB(0xFF, 0xFF, 0xFF);
        g_th.sub = RGB(0xA6, 0xA6, 0xA6);
        g_th.input = RGB(0x24, 0x24, 0x24);
        g_th.inputBorder = RGB(0x45, 0x45, 0x45);
        g_th.brandHover = RGB(0x5F, 0x7D, 0xFF);
        g_th.chipBg = RGB(0x33, 0x33, 0x33);
        g_th.chipText = RGB(0xE8, 0xE8, 0xE8);
        g_th.toggleOff = RGB(0x5A, 0x5A, 0x5A);
        g_th.divider = RGB(0x3A, 0x3A, 0x3A);
        g_th.chipTintBg = RGB(0x2A, 0x33, 0x5E);
        g_th.chipTintText = RGB(0xB9, 0xC6, 0xFF);
    } else {
        g_th.bg = RGB(0xF3, 0xF3, 0xF3);
        g_th.card = RGB(0xFF, 0xFF, 0xFF);
        g_th.border = RGB(0xE3, 0xE3, 0xE3);
        g_th.text = RGB(0x1B, 0x1B, 0x1B);
        g_th.sub = RGB(0x61, 0x61, 0x61);
        g_th.input = RGB(0xFB, 0xFB, 0xFB);
        g_th.inputBorder = RGB(0xD6, 0xD6, 0xD6);
        g_th.brandHover = RGB(0x3D, 0x5A, 0xF1);
        g_th.chipBg = RGB(0xF5, 0xF5, 0xF5);
        g_th.chipText = RGB(0x33, 0x33, 0x33);
        g_th.toggleOff = RGB(0xC8, 0xC8, 0xC8);
        g_th.divider = RGB(0xEB, 0xEB, 0xEB);
        g_th.chipTintBg = RGB(0xE9, 0xED, 0xFF);
        g_th.chipTintText = RGB(0x2F, 0x4B, 0xD8);
    }
    if (g_inputBrush) DeleteObject(g_inputBrush);
    g_inputBrush = CreateSolidBrush(g_th.input);
}

static HFONT MakeFont(int size, int weight) {
    return CreateFontW(-S(size), 0, 0, 0, weight, 0, 0, 0,
        DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI Variable Text");
}

static void DrawRound(HDC dc, RECT r, int radius, COLORREF fill, COLORREF border) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, b);
    HGDIOBJ op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, S(radius) * 2, S(radius) * 2);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(b); DeleteObject(p);
}

static void DrawTextAt(HDC dc, const wchar_t *t, int x, int y, int w, int h,
                       int size, int weight, COLORREF color, UINT flags) {
    HFONT f = MakeFont(size, weight);
    HFONT of = (HFONT)SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    RECT r = {S(x), S(y), S(x + w), S(y + h)};
    DrawTextW(dc, t, -1, &r, flags | DT_NOPREFIX);
    SelectObject(dc, of);
    DeleteObject(f);
}

/* card rects (logical) */
static RECT CardRect(int i) {
    static const int ys[4] = {100, 224, 376, 472};
    static const int hs[4] = {112, 140, 84, 108};
    RECT r = {CARD_X, ys[i], CARD_X + CARD_W, ys[i] + hs[i]};
    return r;
}

static void PaintSettings(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT client; GetClientRect(hwnd, &client);
    HBRUSH bg = CreateSolidBrush(g_th.bg);
    FillRect(dc, &client, bg);
    DeleteObject(bg);

    /* header */
    DrawTextAt(dc, L"DeepSeek 余额", 28, 24, 320, 36, 24, FW_SEMIBOLD, g_th.text, DT_LEFT | DT_SINGLELINE);
    DrawTextAt(dc, L"任务栏常驻显示 · 设置", 28, 62, 320, 22, 13, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE);

    /* balance chip top-right */
    {
        wchar_t chip[64]; int low;
        PillText(chip, 64, &low);
        RECT cr = {S(376), S(30), S(492), S(62)};
        DrawRound(dc, cr, 16, g_th.chipTintBg, g_th.chipTintBg);
        int dot = S(8);
        HBRUSH db = CreateSolidBrush((!g_hasBalance || !g_bal.ok) ? RGB(0x9A,0x9A,0x9A)
                                     : low ? RGB(0xF5,0x8C,0x2E) : RGB(0x2E,0xC4,0x7E));
        HPEN dp = CreatePen(PS_SOLID, 1, g_th.chipTintBg);
        HGDIOBJ ob = SelectObject(dc, db), op = SelectObject(dc, dp);
        int cy = (cr.top + cr.bottom - dot) / 2;
        Ellipse(dc, S(390), cy, S(390) + dot, cy + dot);
        SelectObject(dc, ob); SelectObject(dc, op);
        DeleteObject(db); DeleteObject(dp);
        DrawTextAt(dc, chip, 404, 30, 82, 32, 14, FW_SEMIBOLD, g_th.chipTintText,
                   DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    }

    /* cards */
    for (int i = 0; i < 4; i++) {
        RECT c = CardRect(i);
        RECT r = {S(c.left), S(c.top), S(c.right), S(c.bottom)};
        DrawRound(dc, r, 12, g_th.card, g_th.border);
    }

    /* card 1: API key */
    DrawTextAt(dc, L"API Key", 46, 116, 200, 22, 14, FW_SEMIBOLD, g_th.text, DT_LEFT | DT_SINGLELINE);
    DrawTextAt(dc, L"在 platform.deepseek.com → API Keys 创建 · 本地 DPAPI 加密保存", 46, 138, 400, 20, 12, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE);
    {
        RECT in = {S(46), S(162), S(474), S(198)};
        int focused = GetFocus() == GetDlgItem(hwnd, IDC_KEY);
        DrawRound(dc, in, 8, g_th.input, focused ? g_th.brand : g_th.inputBorder);
    }
    /* card 2: refresh */
    DrawTextAt(dc, L"自动刷新", 46, 240, 200, 22, 14, FW_SEMIBOLD, g_th.text, DT_LEFT | DT_SINGLELINE);
    DrawTextAt(dc, L"多久查一次余额，保存后立即生效", 46, 262, 400, 20, 12, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE);
    DrawTextAt(dc, L"自定义", 46, 324, 56, 32, 13, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE | DT_VCENTER);
    {
        RECT in = {S(104), S(322), S(204), S(356)};
        int focused = GetFocus() == GetDlgItem(hwnd, IDC_INTERVAL);
        DrawRound(dc, in, 8, g_th.input, focused ? g_th.brand : g_th.inputBorder);
    }
    DrawTextAt(dc, L"秒（30–3600）", 214, 324, 160, 32, 13, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    /* card 3: threshold */
    DrawTextAt(dc, L"低余额提醒", 46, 392, 220, 22, 14, FW_SEMIBOLD, g_th.text, DT_LEFT | DT_SINGLELINE);
    DrawTextAt(dc, L"低于这个数，药丸变橙并弹一次通知", 46, 414, 300, 20, 12, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE);
    {
        RECT in = {S(352), S(396), S(474), S(432)};
        int focused = GetFocus() == GetDlgItem(hwnd, IDC_THRESHOLD);
        DrawRound(dc, in, 8, g_th.input, focused ? g_th.brand : g_th.inputBorder);
    }
    DrawTextAt(dc, L"¥", 364, 396, 20, 36, 14, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

    /* card 4: switches */
    DrawTextAt(dc, L"开机自启", 46, 486, 260, 22, 14, FW_SEMIBOLD, g_th.text, DT_LEFT | DT_SINGLELINE);
    DrawTextAt(dc, L"登录 Windows 后自动运行", 46, 508, 300, 20, 12, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE);
    {
        HPEN p = CreatePen(PS_SOLID, 1, g_th.divider);
        HGDIOBJ op = SelectObject(dc, p);
        MoveToEx(dc, S(46), S(526), NULL);
        LineTo(dc, S(474), S(526));
        SelectObject(dc, op); DeleteObject(p);
    }
    DrawTextAt(dc, L"显示任务栏药丸", 46, 538, 260, 22, 14, FW_SEMIBOLD, g_th.text, DT_LEFT | DT_SINGLELINE);
    DrawTextAt(dc, L"关掉后只留系统托盘图标", 46, 560, 300, 20, 12, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE);
    DrawTextAt(dc, L"保存后立即生效，不用重启。", 28, 612, 300, 20, 12, FW_NORMAL, g_th.sub, DT_LEFT | DT_SINGLELINE);

    EndPaint(hwnd, &ps);
}

static void DrawOwnerButton(DRAWITEMSTRUCT *di) {
    HDC dc = di->hDC;
    RECT r = di->rcItem;
    int id = (int)di->CtlID;
    int pressed = (di->itemState & ODS_SELECTED) != 0;
    int hover = s_hoverId == id;
    /* clear behind with window bg (buttons sit on card or bg) */
    int onCard = id != IDC_SAVE && id != IDC_CANCEL;
    HBRUSH clear = CreateSolidBrush(onCard ? g_th.card : g_th.bg);
    FillRect(dc, &r, clear);
    DeleteObject(clear);

    if (id == IDC_AUTOSTART || id == IDC_SHOWPILL) {
        int on = id == IDC_AUTOSTART ? s_autostart : s_showPill;
        COLORREF track = on ? (hover ? g_th.brandHover : g_th.brand) : g_th.toggleOff;
        DrawRound(dc, r, 13, track, track);
        int d = (r.bottom - r.top) - S(6);
        int kx = on ? r.right - S(3) - d : r.left + S(3);
        int ky = r.top + S(3);
        HBRUSH kb = CreateSolidBrush(RGB(0xFF, 0xFF, 0xFF));
        HPEN kp = CreatePen(PS_SOLID, 1, RGB(0xFF, 0xFF, 0xFF));
        HGDIOBJ ob = SelectObject(dc, kb), op = SelectObject(dc, kp);
        Ellipse(dc, kx, ky, kx + d, ky + d);
        SelectObject(dc, ob); SelectObject(dc, op);
        DeleteObject(kb); DeleteObject(kp);
        return;
    }

    wchar_t text[64] = {0};
    GetWindowTextW(di->hwndItem, text, 64);
    COLORREF fill, border, color;
    int weight = FW_NORMAL, size = 13;
    if (id == IDC_SAVE) {
        fill = pressed || hover ? g_th.brandHover : g_th.brand;
        border = fill; color = RGB(0xFF, 0xFF, 0xFF);
        weight = FW_SEMIBOLD; size = 14;
    } else if (id == IDC_CANCEL) {
        fill = hover ? g_th.chipBg : g_th.card;
        border = g_th.border; color = g_th.text; size = 14;
    } else if (id >= IDC_CHIP0 && id < IDC_CHIP0 + 4) {
        wchar_t buf[32] = {0};
        GetDlgItemTextW(g_settings, IDC_INTERVAL, buf, 32);
        int selected = wcstol(buf, NULL, 10) == PRESETS[id - IDC_CHIP0] && buf[0];
        if (selected) { fill = g_th.brand; border = g_th.brand; color = RGB(0xFF,0xFF,0xFF); weight = FW_SEMIBOLD; }
        else { fill = hover ? g_th.input : g_th.chipBg; border = g_th.border; color = g_th.chipText; }
    } else { /* eye */
        fill = g_th.input; border = g_th.input; color = g_th.sub; size = 12;
        if (hover) color = g_th.brand;
    }
    DrawRound(dc, r, id == IDC_SAVE || id == IDC_CANCEL ? 8 : 17, fill, border);
    HFONT f = MakeFont(size, weight);
    HFONT of = (HFONT)SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, of);
    DeleteObject(f);
    if (di->itemState & ODS_FOCUS) {
        RECT fr = r;
        InflateRect(&fr, -S(3), -S(3));
        DrawFocusRect(dc, &fr);
    }
}

static HWND AddOwnerBtn(HWND parent, int id, const wchar_t *text) {
    return CreateWindowExW(0, L"BUTTON", text,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, g_inst, NULL);
}
static HWND AddFlatEdit(HWND parent, int id, int password) {
    return CreateWindowExW(0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | (password ? ES_PASSWORD : 0),
        0, 0, 10, 10, parent, (HMENU)(INT_PTR)id, g_inst, NULL);
}

static void LayoutSettings(void) {
    if (!g_settings) return;
    struct { int id, x, y, w, h; } items[] = {
        {IDC_KEY,       58, 168, 348, 24},
        {IDC_EYE,       412, 165, 54, 30},
        {IDC_INTERVAL,  116, 328, 76, 22},
        {IDC_THRESHOLD, 388, 402, 74, 24},
        {IDC_AUTOSTART, 428, 494, 46, 26},
        {IDC_SHOWPILL,  428, 546, 46, 26},
        {IDC_CANCEL,    340, 604, 72, 38},
        {IDC_SAVE,      420, 604, 72, 38},
    };
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
        HWND c = GetDlgItem(g_settings, items[i].id);
        if (c) MoveWindow(c, S(items[i].x), S(items[i].y), S(items[i].w), S(items[i].h), TRUE);
    }
    for (int i = 0; i < 4; i++) {
        HWND c = GetDlgItem(g_settings, IDC_CHIP0 + i);
        if (c) MoveWindow(c, S(46 + i * 110), S(284), S(102), S(34), TRUE);
    }
    /* edit fonts */
    HFONT f = MakeFont(14, FW_NORMAL);
    int edits[3] = {IDC_KEY, IDC_INTERVAL, IDC_THRESHOLD};
    for (int i = 0; i < 3; i++) {
        HWND c = GetDlgItem(g_settings, edits[i]);
        if (c) SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    }
    /* note: font intentionally leaked per layout (few, settings lifetime) */
    InvalidateRect(g_settings, NULL, TRUE);
}

static void ApplyDwmStyle(HWND hwnd) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    typedef HRESULT (WINAPI *PFN)(HWND, DWORD, LPCVOID, DWORD);
    PFN set = (PFN)GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (set) {
        int dark = g_th.dark;
        set(hwnd, 20, &dark, sizeof(dark));          /* immersive dark title bar */
        int corner = 2;                               /* DWMWCP_ROUND */
        set(hwnd, 33, &corner, sizeof(corner));       /* rounded corners */
        int backdrop = 2;                             /* DWMSBT_MAINWINDOW (Mica) */
        set(hwnd, 38, &backdrop, sizeof(backdrop));   /* system backdrop, Win11 */
        int borderNone = 0xFFFFFFFE;                  /* DWMWA_BORDER_COLOR: none-ish */
        (void)borderNone;
    }
    FreeLibrary(dwm);
}

static void OpenSettings(void) {
    if (g_settings && IsWindow(g_settings)) {
        ShowWindow(g_settings, SW_SHOW);
        SetForegroundWindow(g_settings);
        return;
    }
    LoadTheme();
    s_autostart = g_cfg.autostart;
    s_showPill = g_cfg.showPill;
    s_showKey = 0;
    s_hoverId = 0;

    /* dpi of primary monitor for initial size */
    HDC dc = GetDC(NULL);
    g_setDpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    if (g_setDpi < 72) g_setDpi = 96;

    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = S(SET_W), h = S(SET_H);
    RECT wr = {0, 0, w, h};
    AdjustWindowRectEx(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0);
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    g_settings = CreateWindowExW(WS_EX_LAYERED, SETTINGS_CLASS, L"DeepSeek 余额设置",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        wa.left + (wa.right - wa.left - ww) / 2, wa.top + (wa.bottom - wa.top - wh) / 2,
        ww, wh, NULL, NULL, g_inst, NULL);
    if (!g_settings) return;

    /* refine dpi from the actual window */
    HMODULE u = GetModuleHandleW(L"user32.dll");
    typedef UINT (WINAPI *PFN_DPIW)(HWND);
    PFN_DPIW dpiFn = u ? (PFN_DPIW)GetProcAddress(u, "GetDpiForWindow") : NULL;
    if (dpiFn) {
        UINT d = dpiFn(g_settings);
        if (d && (int)d != g_setDpi) {
            g_setDpi = (int)d;
            RECT r2 = {0, 0, S(SET_W), S(SET_H)};
            AdjustWindowRectEx(&r2, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0);
            SetWindowPos(g_settings, NULL, 0, 0, r2.right - r2.left, r2.bottom - r2.top,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    ApplyDwmStyle(g_settings);
    SetLayeredWindowAttributes(g_settings, 0, 248, LWA_ALPHA); /* acrylic-ish */

    HWND keyEdit = AddFlatEdit(g_settings, IDC_KEY, 1);
    SendMessageW(keyEdit, EM_SETCUEBANNER, TRUE, (LPARAM)L"sk-… 粘贴你的 API Key");
    if (g_keyUtf8 && g_keyUtf8[0]) {
        wchar_t wk[768] = {0};
        MultiByteToWideChar(CP_UTF8, 0, g_keyUtf8, -1, wk, 768);
        SetWindowTextW(keyEdit, wk);
        SecureZeroMemory(wk, sizeof(wk));
    }
    AddOwnerBtn(g_settings, IDC_EYE, L"显示");
    for (int i = 0; i < 4; i++) AddOwnerBtn(g_settings, IDC_CHIP0 + i, PRESET_LABELS[i]);
    HWND intEdit = AddFlatEdit(g_settings, IDC_INTERVAL, 0);
    wchar_t buf[64];
    swprintf_s(buf, 64, L"%d", g_cfg.intervalSec);
    SetWindowTextW(intEdit, buf);
    HWND thrEdit = AddFlatEdit(g_settings, IDC_THRESHOLD, 0);
    swprintf_s(buf, 64, L"%.2f", g_cfg.threshold);
    SetWindowTextW(thrEdit, buf);
    AddOwnerBtn(g_settings, IDC_AUTOSTART, L"");
    AddOwnerBtn(g_settings, IDC_SHOWPILL, L"");
    AddOwnerBtn(g_settings, IDC_CANCEL, L"取消");
    AddOwnerBtn(g_settings, IDC_SAVE, L"保存");

    LayoutSettings();
    ShowWindow(g_settings, SW_SHOW);
    SetForegroundWindow(g_settings);
    SetFocus(keyEdit);
    SendMessageW(keyEdit, EM_SETSEL, 0, 0);
}

static void SaveSettings(void) {
    wchar_t buf[1024];
    GetDlgItemTextW(g_settings, IDC_INTERVAL, buf, 64);
    wchar_t *end = NULL;
    long interval = wcstol(buf, &end, 10);
    while (end && *end == L' ') end++;
    if (!buf[0] || (end && *end != 0) || interval < 30 || interval > 3600) {
        MessageBoxW(g_settings,
            L"刷新间隔填错了：请填 30 到 3600 之间的整数秒数。\n例如 30（30 秒）、300（5 分钟）、3600（60 分钟）。",
            L"DeepSeek 余额", MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(g_settings, IDC_INTERVAL));
        return;
    }
    GetDlgItemTextW(g_settings, IDC_THRESHOLD, buf, 64);
    double thr = wcstod(buf, &end);
    while (end && *end == L' ') end++;
    if (!buf[0] || (end && *end != 0) || thr < 0 || thr > 1000000) {
        MessageBoxW(g_settings, L"低余额阈值填错了：请填一个不小于 0 的数字（元）。",
            L"DeepSeek 余额", MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(g_settings, IDC_THRESHOLD));
        return;
    }
    wchar_t wkey[768] = {0};
    GetDlgItemTextW(g_settings, IDC_KEY, wkey, 768);
    wchar_t *ks = wkey; while (*ks == L' ') ks++;
    size_t klen = wcslen(ks);
    while (klen > 0 && ks[klen - 1] == L' ') ks[--klen] = 0;
    if (klen == 0 && (!g_keyUtf8 || !g_keyUtf8[0])) {
        MessageBoxW(g_settings, L"请先粘贴 DeepSeek API Key 再保存。\n（不想现在填可以点取消，之后右键托盘图标打开设置。）",
            L"DeepSeek 余额", MB_OK | MB_ICONWARNING);
        SecureZeroMemory(wkey, sizeof(wkey));
        SetFocus(GetDlgItem(g_settings, IDC_KEY));
        return;
    }
    if (klen > 0) {
        int need = WideCharToMultiByte(CP_UTF8, 0, ks, -1, NULL, 0, NULL, NULL);
        char *utf8 = (char *)malloc(need);
        WideCharToMultiByte(CP_UTF8, 0, ks, -1, utf8, need, NULL, NULL);
        if (!SaveKey(utf8)) {
            MessageBoxW(g_settings, L"保存 Key 失败（DPAPI 加密或写文件出错）。",
                L"DeepSeek 余额", MB_OK | MB_ICONERROR);
            SecureZeroMemory(utf8, need); free(utf8);
            SecureZeroMemory(wkey, sizeof(wkey));
            return;
        }
        SetKeyUtf8(utf8);
    }
    SecureZeroMemory(wkey, sizeof(wkey));

    g_cfg.intervalSec = (int)interval;
    g_cfg.threshold = thr;
    g_cfg.autostart = s_autostart;
    g_cfg.showPill = s_showPill;
    SaveConfig();
    ApplyAutostart();
    ApplyPillVisibility();
    KillTimer(g_pill, TIMER_REFRESH);
    SetTimer(g_pill, TIMER_REFRESH, (UINT)g_cfg.intervalSec * 1000, NULL);
    g_lowNotified = 0;
    DestroyWindow(g_settings);
    g_settings = NULL;
    StartRefresh();
}

static LRESULT CALLBACK SettingsProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        PaintSettings(hwnd);
        return 0;
    case WM_DRAWITEM:
        DrawOwnerButton((DRAWITEMSTRUCT *)lp);
        return TRUE;
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wp;
        SetTextColor(dc, g_th.text);
        SetBkColor(dc, g_th.input);
        return (LRESULT)g_inputBrush;
    }
    case WM_MOUSEMOVE: {
        POINT pt = {(short)LOWORD(lp), (short)HIWORD(lp)};
        HWND child = ChildWindowFromPoint(hwnd, pt);
        int id = child && child != hwnd ? GetDlgCtrlID(child) : 0;
        if (id != s_hoverId) {
            int old = s_hoverId;
            s_hoverId = id;
            if (old) InvalidateRect(GetDlgItem(hwnd, old), NULL, TRUE);
            if (id) InvalidateRect(child, NULL, TRUE);
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (s_hoverId) {
            InvalidateRect(GetDlgItem(hwnd, s_hoverId), NULL, TRUE);
            s_hoverId = 0;
        }
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == IDC_SAVE) SaveSettings();
        else if (id == IDC_CANCEL) { DestroyWindow(hwnd); g_settings = NULL; }
        else if (id == IDC_AUTOSTART) { s_autostart = !s_autostart; InvalidateRect(GetDlgItem(hwnd, id), NULL, TRUE); }
        else if (id == IDC_SHOWPILL) { s_showPill = !s_showPill; InvalidateRect(GetDlgItem(hwnd, id), NULL, TRUE); }
        else if (id == IDC_EYE) {
            s_showKey = !s_showKey;
            HWND key = GetDlgItem(hwnd, IDC_KEY);
            SendMessageW(key, EM_SETPASSWORDCHAR, s_showKey ? 0 : (WPARAM)L'●', 0);
            SetWindowTextW(GetDlgItem(hwnd, IDC_EYE), s_showKey ? L"隐藏" : L"显示");
            InvalidateRect(key, NULL, TRUE);
            InvalidateRect(GetDlgItem(hwnd, IDC_EYE), NULL, TRUE);
            SetFocus(key);
        }
        else if (id >= IDC_CHIP0 && id < IDC_CHIP0 + 4) {
            wchar_t buf[32];
            swprintf_s(buf, 32, L"%d", PRESETS[id - IDC_CHIP0]);
            SetWindowTextW(GetDlgItem(hwnd, IDC_INTERVAL), buf);
            for (int i = 0; i < 4; i++)
                InvalidateRect(GetDlgItem(hwnd, IDC_CHIP0 + i), NULL, TRUE);
        }
        else if ((id == IDC_KEY || id == IDC_INTERVAL || id == IDC_THRESHOLD) &&
                 (code == EN_SETFOCUS || code == EN_KILLFOCUS)) {
            InvalidateRect(hwnd, NULL, FALSE);
        }
        else if (id == IDC_INTERVAL && code == EN_CHANGE) {
            for (int i = 0; i < 4; i++)
                InvalidateRect(GetDlgItem(hwnd, IDC_CHIP0 + i), NULL, TRUE);
        }
        return 0;
    }
    case WM_SETTINGCHANGE:
        LoadTheme();
        ApplyDwmStyle(hwnd);
        InvalidateRect(hwnd, NULL, TRUE);
        for (HWND c = GetWindow(hwnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT))
            InvalidateRect(c, NULL, TRUE);
        return 0;
    case WM_DPICHANGED: {
        g_setDpi = HIWORD(wp);
        RECT *suggested = (RECT *)lp;
        SetWindowPos(hwnd, NULL, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutSettings();
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd); g_settings = NULL; return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---- Pill window ---- */
static int g_dragging = 0, g_dragMoved = 0;
static POINT g_dragStart, g_winStart;

static LRESULT CALLBACK PillProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r; GetClientRect(hwnd, &r);
        int dark = g_th.dark;
        COLORREF pillBg = dark ? RGB(44, 44, 46) : RGB(249, 249, 249);
        COLORREF pillBorder = dark ? RGB(74, 74, 78) : RGB(214, 214, 214);
        COLORREF pillHi = dark ? RGB(84, 84, 88) : RGB(255, 255, 255);
        HBRUSH bg = CreateSolidBrush(pillBg);
        FillRect(dc, &r, bg);
        DeleteObject(bg);
        /* FluentFlyout-style: thin border + soft top highlight */
        {
            HPEN bp = CreatePen(PS_SOLID, 1, pillBorder);
            HGDIOBJ obp = SelectObject(dc, bp);
            HGDIOBJ obb = SelectObject(dc, GetStockObject(NULL_BRUSH));
            RoundRect(dc, 0, 0, r.right, r.bottom, r.bottom, r.bottom);
            SelectObject(dc, obp); SelectObject(dc, obb);
            DeleteObject(bp);
            HPEN hp = CreatePen(PS_SOLID, 1, pillHi);
            HGDIOBJ ohp = SelectObject(dc, hp);
            Arc(dc, 1, 1, r.right - 1, r.bottom - 1,
                r.right / 2, 1, r.left + r.bottom / 2, 1);
            SelectObject(dc, ohp);
            DeleteObject(hp);
        }
        wchar_t text[64]; int low;
        PillText(text, 64, &low);
        COLORREF color = dark ? RGB(245, 245, 247) : RGB(27, 27, 27);
        if (!g_hasBalance || !g_bal.ok) color = dark ? RGB(161, 161, 170) : RGB(120, 120, 120);
        else if (low) color = RGB(245, 140, 46);
        HFONT font = CreateFontW(-Scale(13), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0,
            DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI Variable Text");
        HFONT old = (HFONT)SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, color);
        int dot = Scale(7);
        int cy = (r.bottom - dot) / 2;
        HBRUSH dotBrush = CreateSolidBrush(
            (!g_hasBalance || !g_bal.ok) ? RGB(140, 140, 148) :
            low ? RGB(245, 140, 46) : RGB(46, 196, 126));
        HPEN pen = CreatePen(PS_SOLID, 1, pillBg);
        HGDIOBJ oldB = SelectObject(dc, dotBrush);
        HGDIOBJ oldP = SelectObject(dc, pen);
        Ellipse(dc, Scale(11), cy, Scale(11) + dot, cy + dot);
        SelectObject(dc, oldB); SelectObject(dc, oldP);
        DeleteObject(dotBrush); DeleteObject(pen);
        RECT tr = r; tr.left += Scale(22);
        DrawTextW(dc, text, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        SelectObject(dc, old); DeleteObject(font);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_LBUTTONDOWN:
        g_dragging = 1; g_dragMoved = 0;
        GetCursorPos(&g_dragStart);
        RECT wr; GetWindowRect(hwnd, &wr);
        g_winStart.x = wr.left; g_winStart.y = wr.top;
        SetCapture(hwnd);
        return 0;
    case WM_MOUSEMOVE:
        if (g_dragging && (wp & MK_LBUTTON)) {
            POINT pt; GetCursorPos(&pt);
            int dx = pt.x - g_dragStart.x, dy = pt.y - g_dragStart.y;
            if (abs(dx) > 3 || abs(dy) > 3) g_dragMoved = 1;
            if (g_dragMoved)
                SetWindowPos(hwnd, HWND_TOPMOST, g_winStart.x + dx, g_winStart.y + dy,
                             0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g_dragging) {
            g_dragging = 0;
            ReleaseCapture();
            if (g_dragMoved) {
                RECT wr; GetWindowRect(hwnd, &wr);
                g_cfg.hasPos = 1; g_cfg.posX = wr.left; g_cfg.posY = wr.top;
                SaveConfig();
            }
        }
        return 0;
    case WM_LBUTTONDBLCLK:
        StartRefresh();
        return 0;
    case WM_RBUTTONUP:
        ShowContextMenu(hwnd);
        return 0;
    case WM_TRAYICON:
        if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) ShowContextMenu(hwnd);
        else if (lp == WM_LBUTTONDBLCLK) StartRefresh();
        return 0;
    case WM_REFRESH_DONE: {
        Balance *b = (Balance *)lp;
        g_refreshing = 0;
        if (b) {
            int wasLow = 0;
            if (g_hasBalance && g_bal.ok) {
                int c; wasLow = PrimaryBalance(&c) < g_cfg.threshold;
            }
            g_bal = *b;
            g_hasBalance = 1;
            free(b);
            if (g_bal.ok) {
                int isCNY; double v = PrimaryBalance(&isCNY);
                int low = v < g_cfg.threshold;
                if (low && !g_lowNotified && !wasLow) {
                    g_nid.uFlags = NIF_INFO;
                    swprintf_s(g_nid.szInfoTitle, 64, L"DeepSeek 余额不足");
                    swprintf_s(g_nid.szInfo, 256, L"当前余额 %s%.2f，低于提醒阈值 %.2f 元。",
                        isCNY ? L"\x00A5" : L"$", v, g_cfg.threshold);
                    g_nid.dwInfoFlags = NIIF_WARNING;
                    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
                    g_lowNotified = 1;
                }
                if (!low) g_lowNotified = 0;
            }
        }
        ResizePill();
        UpdateTrayTip();
        return 0;
    }
    case WM_SHOW_SETTINGS:
        OpenSettings();
        return 0;
    case WM_COMMAND:
        HandleMenu(LOWORD(wp));
        return 0;
    case WM_TIMER:
        if (wp == TIMER_REFRESH) {
            StartRefresh();
        } else if (wp == TIMER_FULLSCREEN) {
            HWND fg = GetForegroundWindow();
            int fs = 0;
            if (fg && fg != hwnd && fg != g_settings) {
                wchar_t cls[64] = {0};
                GetClassNameW(fg, cls, 64);
                if (wcscmp(cls, L"Progman") != 0 && wcscmp(cls, L"WorkerW") != 0 &&
                    wcscmp(cls, L"Shell_TrayWnd") != 0) {
                    RECT wr; GetWindowRect(fg, &wr);
                    MONITORINFO mi; mi.cbSize = sizeof(mi);
                    GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi);
                    if (wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
                        wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom)
                        fs = 1;
                }
            }
            if (fs != g_hiddenFullscreen) {
                g_hiddenFullscreen = fs;
                ApplyPillVisibility();
            }
        }
        return 0;
    case WM_DPICHANGED:
        ResizePill();
        return 0;
    case WM_SETTINGCHANGE:
        LoadTheme();
        InvalidateRect(hwnd, NULL, TRUE);
        if (g_settings) SendMessageW(g_settings, WM_SETTINGCHANGE, wp, lp);
        return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HICON MakeTrayIcon(void) {
    /* simple dark rounded square with green dot, drawn at runtime */
    int s = 32;
    HDC dc = GetDC(NULL);
    HDC mem = CreateCompatibleDC(dc);
    BITMAPINFO bmi; ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = s; bmi.bmiHeader.biHeight = -s;
    bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(mem, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    HBITMAP mask = CreateBitmap(s, s, 1, 1, NULL);
    ReleaseDC(NULL, dc);
    if (!bmp || !mask) { DeleteDC(mem); return LoadIconW(NULL, IDI_APPLICATION); }
    DWORD *px = (DWORD *)bits;
    for (int y = 0; y < s; y++) for (int x = 0; x < s; x++) {
        int dx = x - 16, dy = y - 16;
        DWORD c = 0x00000000;
        if (x >= 3 && x < 29 && y >= 3 && y < 29) c = 0xFF18181B;
        if (dx * dx + dy * dy <= 36) c = 0xFF34D399;
        px[y * s + x] = c;
    }
    ICONINFO ii; ii.fIcon = TRUE; ii.xHotspot = 0; ii.yHotspot = 0;
    ii.hbmMask = mask; ii.hbmColor = bmp;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(bmp); DeleteObject(mask); DeleteDC(mem);
    return icon ? icon : LoadIconW(NULL, IDI_APPLICATION);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show) {
    (void)prev; (void)cmd; (void)show;
    g_inst = inst;
    /* PerMonitor DPI awareness (dynamic, Win10+) */
    HMODULE u = GetModuleHandleW(L"user32.dll");
    typedef BOOL (WINAPI *PFN_DPI)(HANDLE);
    PFN_DPI setDpi = u ? (PFN_DPI)GetProcAddress(u, "SetProcessDpiAwarenessContext") : NULL;
    if (setDpi) setDpi((HANDLE)-4); /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */

    HANDLE mutex = CreateMutexW(NULL, TRUE, L"DeepSeekBalanceSingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(PILL_CLASS, NULL);
        if (existing) PostMessageW(existing, WM_SHOW_SETTINGS, 0, 0);
        else MessageBoxW(NULL, L"DeepSeek 余额工具已在运行（看任务栏右下角托盘图标）。",
                         L"DeepSeek 余额", MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    LoadTheme();
    EnsureAppDir();
    int firstRun = !ConfigExists();
    LoadConfig();
    if (firstRun) { g_cfg.autostart = 1; SaveConfig(); }
    ApplyAutostart(); /* fixes Run path if exe moved */
    SetKeyUtf8(LoadKey());

    WNDCLASSW wc; ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = PillProc;
    wc.hInstance = inst;
    wc.lpszClassName = PILL_CLASS;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.style = CS_DBLCLKS | CS_DROPSHADOW;
    RegisterClassW(&wc);

    WNDCLASSW sc; ZeroMemory(&sc, sizeof(sc));
    sc.lpfnWndProc = SettingsProc;
    sc.hInstance = inst;
    sc.lpszClassName = SETTINGS_CLASS;
    sc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    sc.style = CS_DROPSHADOW;
    RegisterClassW(&sc);

    int initX = g_cfg.hasPos ? g_cfg.posX : 100;
    int initY = g_cfg.hasPos ? g_cfg.posY : 100;
    /* validate saved pos is on a monitor */
    if (g_cfg.hasPos) {
        POINT pt = { initX + 10, initY + 10 };
        if (!MonitorFromPoint(pt, MONITOR_DEFAULTTONULL)) {
            g_cfg.hasPos = 0; initX = 100; initY = 100;
        }
    }
    g_pill = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
        PILL_CLASS, L"DeepSeekBalance", WS_POPUP,
        initX, initY, 120, 30, NULL, NULL, inst, NULL);
    SetLayeredWindowAttributes(g_pill, 0, 242, LWA_ALPHA); /* acrylic-ish translucency */

    ZeroMemory(&g_nid, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_pill;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = MakeTrayIcon();
    wcscpy_s(g_nid.szTip, 128, L"DeepSeek 余额（查询中…）");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    ResizePill();
    ApplyPillVisibility();
    SetTimer(g_pill, TIMER_REFRESH, (UINT)g_cfg.intervalSec * 1000, NULL);
    SetTimer(g_pill, TIMER_FULLSCREEN, 2000, NULL);

    if (!g_keyUtf8 || !g_keyUtf8[0]) OpenSettings();
    else StartRefresh();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (g_settings && IsDialogMessageW(g_settings, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (mutex) CloseHandle(mutex);
    return 0;
}
