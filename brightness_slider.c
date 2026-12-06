/* ============================================================================
 * brightness_slider.c
 *
 * 功能：在 Windows 右下角显示一个置顶小窗口，内含纵向滑动条，
 *       通过 DDC/CI 调节显示器亮度（0% ~ 100%）。
 *
 * 技术：纯 C (C99) + Win32 API + Monitor Configuration API (dxva2.dll)
 *       亮度走 VESA MCCS / DDC/CI，需要显示器本身支持并在 OSD 中开启 DDC/CI。
 *
 * 编译见 README.md
 * ========================================================================== */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <commctrl.h>
#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "dxva2.lib")
#endif

/* ---------------------------------------------------------------------------
 * 常量配置
 * ------------------------------------------------------------------------ */
#define WND_CLASS       L"BrightnessSliderWnd"
#define ID_TRACK        1001
#define ID_TIMER        1002

#define MAX_MONITORS    16
#define WIN_W           170
#define WIN_H           300
#define MARGIN          12

/* 纵向 Trackbar：顶部位置为 0，底部为 100；反转后"顶部 = 100% 亮度"。 */
#define INVERT_SLIDER   1

/* 设置后多久内不做定时回读，避免 DDC/CI 延迟导致滑块跳回 */
#define SETTLE_MS       900

/* ---------------------------------------------------------------------------
 * 数据结构与全局状态
 * ------------------------------------------------------------------------ */
typedef struct {
    HANDLE h;                                          /* 物理显示器句柄 */
    WCHAR  desc[PHYSICAL_MONITOR_DESCRIPTION_SIZE];    /* 显示器描述 */
    DWORD  min;                                        /* 该显示器亮度下限 */
    DWORD  max;                                        /* 该显示器亮度上限 */
} MONITOR_ENTRY;

static MONITOR_ENTRY g_mons[MAX_MONITORS];
static int           g_monCount = 0;
static int           g_cur      = 0;   /* 当前控制的显示器索引 */

static HWND     g_track      = NULL;
static HFONT    g_fontBig    = NULL;
static HFONT    g_fontSmall  = NULL;
static HINSTANCE g_inst      = NULL;
static int      g_lastPct    = -1;
static DWORD    g_lastSetTick= 0;

/* ---------------------------------------------------------------------------
 * 滑块位置 <-> 亮度百分比 映射
 * ------------------------------------------------------------------------ */
static int PosToPct(int pos)
{
    return INVERT_SLIDER ? (100 - pos) : pos;
}

static int PctToPos(int pct)
{
    return INVERT_SLIDER ? (100 - pct) : pct;
}

/* 百分比 -> 显示器实际亮度值（各显示器 min/max 不同） */
static DWORD PctToValue(int pct)
{
    MONITOR_ENTRY *m = &g_mons[g_cur];
    if (pct < 0)   pct = 0;
    if (pct > 100) pct = 100;
    return m->min + (m->max - m->min) * (DWORD)pct / 100;
}

/* 显示器实际亮度值 -> 百分比 */
static int ValueToPct(DWORD v)
{
    MONITOR_ENTRY *m = &g_mons[g_cur];
    if (m->max <= m->min) return 100;
    int p = (int)((v - m->min) * 100 / (m->max - m->min));
    if (p < 0)   p = 0;
    if (p > 100) p = 100;
    return p;
}

/* ---------------------------------------------------------------------------
 * 亮度读写
 * ------------------------------------------------------------------------ */
static int GetBrightnessPct(void)
{
    if (g_monCount == 0) return -1;

    DWORD min = 0, cur = 0, max = 0;
    if (!GetMonitorBrightness(g_mons[g_cur].h, &min, &cur, &max))
        return -1;
    return ValueToPct(cur);
}

static void SetBrightnessPct(int pct)
{
    if (g_monCount == 0) return;
    if (pct < 0)   pct = 0;
    if (pct > 100) pct = 100;

    /* DDC/CI 设置约需 50ms 生效，先记录时间，定时同步时跳过这段时间 */
    g_lastSetTick = GetTickCount();
    SetMonitorBrightness(g_mons[g_cur].h, PctToValue(pct));
}

/* ---------------------------------------------------------------------------
 * 枚举支持亮度调节的物理显示器
 * ------------------------------------------------------------------------ */
static BOOL CALLBACK EnumMonProc(HMONITOR hMon, HDC hdc, LPRECT rc, LPARAM lp)
{
    (void)hdc; (void)rc; (void)lp;

    DWORD n = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &n) || n == 0)
        return TRUE;

    LPPHYSICAL_MONITOR arr = (LPPHYSICAL_MONITOR)malloc(n * sizeof(PHYSICAL_MONITOR));
    if (!arr) return TRUE;

    if (GetPhysicalMonitorsFromHMONITOR(hMon, n, arr))
    {
        for (DWORD i = 0; i < n; i++)
        {
            DWORD caps = 0, ct = 0;
            BOOL supported = FALSE;

            if (GetMonitorCapabilities(arr[i].hPhysicalMonitor, &caps, &ct) &&
                (caps & MC_CAPS_BRIGHTNESS))
            {
                DWORD min = 0, cur = 0, max = 0;
                if (GetMonitorBrightness(arr[i].hPhysicalMonitor, &min, &cur, &max) &&
                    max > min && g_monCount < MAX_MONITORS)
                {
                    MONITOR_ENTRY *m = &g_mons[g_monCount++];
                    m->h   = arr[i].hPhysicalMonitor;
                    m->min = min;
                    m->max = max;
                    wcsncpy(m->desc, arr[i].szPhysicalMonitorDescription,
                            PHYSICAL_MONITOR_DESCRIPTION_SIZE - 1);
                    m->desc[PHYSICAL_MONITOR_DESCRIPTION_SIZE - 1] = L'\0';
                    supported = TRUE;   /* 句柄保留，退出时统一销毁 */
                }
            }

            if (!supported)
                DestroyPhysicalMonitor(arr[i].hPhysicalMonitor);
        }
    }

    free(arr);
    return TRUE;
}

static BOOL InitMonitors(void)
{
    EnumDisplayMonitors(NULL, NULL, EnumMonProc, 0);
    return g_monCount > 0;
}

/* ---------------------------------------------------------------------------
 * 窗口过程
 * ------------------------------------------------------------------------ */
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m)
    {
    case WM_CREATE:
    {
        g_fontBig = CreateFontW(30, 0, 0, 0, FW_BOLD, 0, 0, 0,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        g_fontSmall = CreateFontW(11, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

        /* 按实际客户区高度放置滑块，给顶部数字和底部提示留出空间 */
        RECT client;
        GetClientRect(h, &client);
        int trackY = 58;
        int trackH = client.bottom - trackY - 30;
        if (trackH < 80) trackH = 80;

        g_track = CreateWindowExW(0, TRACKBAR_CLASS, L"",
            WS_CHILD | WS_VISIBLE | TBS_VERT | TBS_AUTOTICKS | TBS_TOOLTIPS,
            25, trackY, 40, trackH, h, (HMENU)ID_TRACK, g_inst, NULL);

        SendMessageW(g_track, TBM_SETRANGE,   TRUE, MAKELONG(0, 100));
        SendMessageW(g_track, TBM_SETPAGESIZE, 0, 10);
        SendMessageW(g_track, TBM_SETLINESIZE, 0, 5);
        SendMessageW(g_track, TBM_SETTICFREQ, 10, 0);

        g_lastPct = GetBrightnessPct();
        if (g_lastPct < 0) g_lastPct = 100;
        SendMessageW(g_track, TBM_SETPOS, TRUE, PctToPos(g_lastPct));

        /* 标题栏显示当前显示器描述 */
        WCHAR title[128];
        swprintf(title, 128, L"屏幕亮度 - %s", g_mons[g_cur].desc);
        SetWindowTextW(h, title);

        SetTimer(h, ID_TIMER, 150, NULL);
        return 0;
    }

    case WM_VSCROLL:
        if ((HWND)l == g_track)
        {
            int pos = (int)SendMessageW(g_track, TBM_GETPOS, 0, 0);
            g_lastPct = PosToPct(pos);
            SetBrightnessPct(g_lastPct);
            InvalidateRect(h, NULL, TRUE);
        }
        return 0;

    case WM_NOTIFY:
        /* 工具提示显示反转后的真实亮度百分比 */
        if (((NMHDR *)l)->idFrom == ID_TRACK && ((NMHDR *)l)->code == TTN_GETDISPINFO)
        {
            static WCHAR tip[16];
            int pos = (int)SendMessageW(g_track, TBM_GETPOS, 0, 0);
            swprintf(tip, 16, L"%d%%", PosToPct(pos));
            ((NMTTDISPINFOW *)l)->lpszText = tip;
        }
        return 0;

    case WM_MOUSEWHEEL:
    {
        int delta = GET_WHEEL_DELTA_WPARAM(w);
        g_lastPct += (delta > 0) ? 5 : -5;
        if (g_lastPct < 0)   g_lastPct = 0;
        if (g_lastPct > 100) g_lastPct = 100;
        SetBrightnessPct(g_lastPct);
        SendMessageW(g_track, TBM_SETPOS, TRUE, PctToPos(g_lastPct));
        InvalidateRect(h, NULL, TRUE);
        return 0;
    }

    case WM_TIMER:
        if (w == ID_TIMER)
        {
            /* 刚设置过亮度时跳过回读，等 DDC/CI 生效，避免滑块跳回 */
            if (GetTickCount() - g_lastSetTick < SETTLE_MS)
                return 0;

            int v = GetBrightnessPct();
            if (v >= 0 && v != g_lastPct)
            {
                g_lastPct = v;
                SendMessageW(g_track, TBM_SETPOS, TRUE, PctToPos(v));
                InvalidateRect(h, NULL, TRUE);
            }
        }
        return 0;

    case WM_RBUTTONUP:
        /* 多个显示器时，右键切换到下一个显示器 */
        if (g_monCount > 1)
        {
            g_cur = (g_cur + 1) % g_monCount;
            g_lastPct = GetBrightnessPct();
            if (g_lastPct < 0) g_lastPct = 100;
            SendMessageW(g_track, TBM_SETPOS, TRUE, PctToPos(g_lastPct));

            WCHAR title[128];
            swprintf(title, 128, L"屏幕亮度 - %s", g_mons[g_cur].desc);
            SetWindowTextW(h, title);
            InvalidateRect(h, NULL, TRUE);
        }
        return 0;

    case WM_LBUTTONDBLCLK:
        DestroyWindow(h);
        return 0;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);

        /* 顶部：亮度百分比 */
        WCHAR buf[32];
        if (g_lastPct < 0)
            wcscpy(buf, L"--");
        else
            swprintf(buf, 32, L"%d%%", g_lastPct);

        RECT rt = { 0, 0, rc.right, 48 };
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(20, 120, 200));
        HFONT of = (HFONT)SelectObject(dc, g_fontBig);
        DrawTextW(dc, buf, -1, &rt, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        /* 显示器描述（过长时省略） */
        RECT rd = { 6, 40, rc.right - 6, 60 };
        SetTextColor(dc, RGB(90, 90, 90));
        HFONT od = (HFONT)SelectObject(dc, g_fontSmall);
        DrawTextW(dc, g_mons[g_cur].desc, -1, &rd,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        /* 底部提示 */
        RECT rh = { 0, rc.bottom - 26, rc.right, rc.bottom };
        DrawTextW(dc,
                  g_monCount > 1 ? L"右键切换显示器 · 双击关闭" : L"双击关闭",
                  -1, &rh, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(dc, od);
        SelectObject(dc, of);
        EndPaint(h, &ps);
        return 0;
    }

    case WM_CLOSE:
        DestroyWindow(h);
        return 0;

    case WM_DESTROY:
        KillTimer(h, ID_TIMER);
        if (g_fontBig)   DeleteObject(g_fontBig);
        if (g_fontSmall) DeleteObject(g_fontSmall);
        for (int i = 0; i < g_monCount; i++)
            DestroyPhysicalMonitor(g_mons[i].h);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(h, m, w, l);
}

/* ---------------------------------------------------------------------------
 * 将窗口定位到屏幕工作区右下角（避开任务栏）
 * ------------------------------------------------------------------------ */
static void PlaceBottomRight(HWND h)
{
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = wa.right  - WIN_W - MARGIN;
    int y = wa.bottom - WIN_H - MARGIN;
    SetWindowPos(h, HWND_TOPMOST, x, y, WIN_W, WIN_H, SWP_SHOWWINDOW);
}

/* ---------------------------------------------------------------------------
 * 程序入口
 * ------------------------------------------------------------------------ */
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)prev; (void)cmd;

    g_inst = inst;

    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    if (!InitMonitors())
    {
        MessageBoxW(NULL,
            L"未找到支持亮度调节的显示器。\n\n"
            L"请确认显示器支持 DDC/CI，并已在显示器 OSD 菜单中开启该功能。",
            L"错误", MB_ICONERROR | MB_OK);
        return 1;
    }

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = inst;
    wc.hIcon         = LoadIconW(NULL, IDI_APPLICATION);
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = WND_CLASS;

    if (!RegisterClassExW(&wc))
    {
        MessageBoxW(NULL, L"注册窗口类失败。", L"错误", MB_ICONERROR);
        return 1;
    }

    HWND h = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        WND_CLASS,
        L"屏幕亮度",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_BORDER,
        0, 0, WIN_W, WIN_H,
        NULL, NULL, inst, NULL);

    if (!h)
    {
        MessageBoxW(NULL, L"创建窗口失败。", L"错误", MB_ICONERROR);
        return 1;
    }

    PlaceBottomRight(h);
    ShowWindow(h, show);
    UpdateWindow(h);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return (int)msg.wParam;
}
