/* ============================================================================
 * main.c
 *
 * 功能：在 Windows 右下角显示一个置顶小窗口，内含两个纵向滑动条——
 *       左边调节系统音量（0~100），右边调节显示器亮度（0%~100%）。
 *
 * 技术：纯 C (C99) + Win32 API
 *       本文件负责窗口循环、界面绘制与交互控制；
 *       音量的 Core Audio 封装在 volume.c，
 *       亮度的 DDC/CI 封装在 brightness.c。
 *       三个源文件一起编译链接为【一个】可执行程序。
 *
 * 交互：
 *   拖动滑块     —— 左调音量，右调亮度
 *   鼠标滚轮     —— 按鼠标所在半区调节对应项
 *   右键         —— 左半区静音切换，右半区切换显示器（多屏时）
 *   双击/关闭键  —— 退出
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
#include <stdio.h>
#include <wchar.h>

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "dxva2.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#endif

/* ---------------------------------------------------------------------------
 * 可复用模块的接口声明
 *   音量实现：volume.c    亮度实现：brightness.c
 * ------------------------------------------------------------------------ */
/* 音量模块 */
int  vol_init(void);
void vol_uninit(void);
int  vol_available(void);
int  vol_get(void);          /* 返回 0~100，不可用返回 -1 */
void vol_set(int level);
void vol_toggle_mute(void);

/* 亮度模块 */
int  bri_init(void);         /* 返回可用显示器数量 */
void bri_uninit(void);
int  bri_count(void);
const WCHAR *bri_desc(int index);
int  bri_current(void);
int  bri_next(void);
int  bri_get(void);          /* 返回 0~100，不可用返回 -1 */
void bri_set(int pct);
int  bri_settled(void);      /* 刚设置亮度后的稳定期内返回 0 */

/* ---------------------------------------------------------------------------
 * 常量配置
 * ------------------------------------------------------------------------ */
#define WND_CLASS       L"VolumeBrightnessWnd"
#define HOST_CLASS      L"VolumeBrightnessHostWnd"   /* 隐藏宿主(owner)窗口类，用于去掉任务栏图标 */
#define ID_TRACK_VOL    1001    /* 左：音量滑块 */
#define ID_TRACK_BRI    1002    /* 右：亮度滑块 */
#define ID_TIMER        1003

#define WIN_W           190
#define WIN_H           300
#define MARGIN          12

/* 纵向 Trackbar：顶部位置为 0，底部为 100；反转后"顶部 = 100%"。 */
#define INVERT_SLIDER   1

/* ---------------------------------------------------------------------------
 * 全局状态
 * ------------------------------------------------------------------------ */
static HWND      g_trackVol   = NULL;
static HWND      g_trackBri   = NULL;
static HFONT     g_fontBig    = NULL;
static HFONT     g_fontSmall  = NULL;
static HINSTANCE g_inst       = NULL;

static int       g_lastVol    = -1;
static int       g_lastBri    = -1;

/* ---------------------------------------------------------------------------
 * 滑块位置 <-> 百分比 映射（两个滑块共用，属于界面层逻辑）
 * ------------------------------------------------------------------------ */
static int PosToPct(int pos)
{
    return INVERT_SLIDER ? (100 - pos) : pos;
}

static int PctToPos(int pct)
{
    return INVERT_SLIDER ? (100 - pct) : pct;
}

/* ---------------------------------------------------------------------------
 * 辅助：判断鼠标是否落在窗口左半区
 * ------------------------------------------------------------------------ */
static BOOL IsLeftSideClient(HWND h, int x)
{
    RECT rc;
    GetClientRect(h, &rc);
    return x < rc.right / 2;
}

/* ---------------------------------------------------------------------------
 * 窗口过程
 * ------------------------------------------------------------------------ */
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE: {
        g_fontBig = CreateFontW(26, 0, 0, 0, FW_BOLD, 0, 0, 0,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        g_fontSmall = CreateFontW(11, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

        RECT client;
        GetClientRect(h, &client);
        int trackY = 62;
        int trackH = client.bottom - trackY - 30;
        if (trackH < 80) trackH = 80;

        /* 左：音量滑块 */
        g_trackVol = CreateWindowExW(0, TRACKBAR_CLASS, L"",
            WS_CHILD | WS_VISIBLE | TBS_VERT | TBS_AUTOTICKS | TBS_TOOLTIPS,
            26, trackY, 40, trackH, h, (HMENU)ID_TRACK_VOL, g_inst, NULL);
        /* 右：亮度滑块 */
        g_trackBri = CreateWindowExW(0, TRACKBAR_CLASS, L"",
            WS_CHILD | WS_VISIBLE | TBS_VERT | TBS_AUTOTICKS | TBS_TOOLTIPS,
            WIN_W - 26 - 40, trackY, 40, trackH, h, (HMENU)ID_TRACK_BRI, g_inst, NULL);

        HWND tracks[2] = { g_trackVol, g_trackBri };
        for (int i = 0; i < 2; i++) {
            SendMessageW(tracks[i], TBM_SETRANGE,   TRUE, MAKELONG(0, 100));
            SendMessageW(tracks[i], TBM_SETPAGESIZE, 0, 10);
            SendMessageW(tracks[i], TBM_SETLINESIZE, 0, 5);
            SendMessageW(tracks[i], TBM_SETTICFREQ, 10, 0);
        }

        g_lastVol = vol_get();
        SendMessageW(g_trackVol, TBM_SETPOS, TRUE,
                     PctToPos(g_lastVol < 0 ? 0 : g_lastVol));
        if (!vol_available()) EnableWindow(g_trackVol, FALSE);

        g_lastBri = bri_get();
        SendMessageW(g_trackBri, TBM_SETPOS, TRUE,
                     PctToPos(g_lastBri < 0 ? 0 : g_lastBri));
        if (bri_count() == 0) EnableWindow(g_trackBri, FALSE);

        SetTimer(h, ID_TIMER, 150, NULL);
        return 0;
    }

    case WM_VSCROLL: {
        HWND src = (HWND)l;
        if (src == g_trackVol) {
            int pos = (int)SendMessageW(g_trackVol, TBM_GETPOS, 0, 0);
            g_lastVol = PosToPct(pos);
            vol_set(g_lastVol);
            InvalidateRect(h, NULL, TRUE);
        }
        else if (src == g_trackBri) {
            int pos = (int)SendMessageW(g_trackBri, TBM_GETPOS, 0, 0);
            g_lastBri = PosToPct(pos);
            bri_set(g_lastBri);
            InvalidateRect(h, NULL, TRUE);
        }
        return 0;
    }

    case WM_NOTIFY: {
        NMHDR *nm = (NMHDR *)l;
        if (nm->code == TTN_GETDISPINFO) {
            static WCHAR tip[16];
            if (nm->idFrom == ID_TRACK_VOL && vol_available()) {
                int pos = (int)SendMessageW(g_trackVol, TBM_GETPOS, 0, 0);
                swprintf(tip, 16, L"音量 %d%%", PosToPct(pos));
                ((NMTTDISPINFOW *)l)->lpszText = tip;
            }
            else if (nm->idFrom == ID_TRACK_BRI && bri_count() > 0) {
                int pos = (int)SendMessageW(g_trackBri, TBM_GETPOS, 0, 0);
                swprintf(tip, 16, L"亮度 %d%%", PosToPct(pos));
                ((NMTTDISPINFOW *)l)->lpszText = tip;
            }
        }
        return 0;
    }

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(w);
        int step  = (delta > 0) ? 5 : -5;

        /* 滚轮消息的 lParam 是屏幕坐标，转成客户区坐标判断左右半区 */
        POINT pt;
        pt.x = (int)(short)LOWORD(l);
        pt.y = (int)(short)HIWORD(l);
        ScreenToClient(h, &pt);

        if (IsLeftSideClient(h, pt.x)) {
            if (vol_available()) {
                g_lastVol += step;
                if (g_lastVol < 0)   g_lastVol = 0;
                if (g_lastVol > 100) g_lastVol = 100;
                vol_set(g_lastVol);
                SendMessageW(g_trackVol, TBM_SETPOS, TRUE, PctToPos(g_lastVol));
                InvalidateRect(h, NULL, TRUE);
            }
        }
        else {
            if (bri_count() > 0) {
                g_lastBri += step;
                if (g_lastBri < 0)   g_lastBri = 0;
                if (g_lastBri > 100) g_lastBri = 100;
                bri_set(g_lastBri);
                SendMessageW(g_trackBri, TBM_SETPOS, TRUE, PctToPos(g_lastBri));
                InvalidateRect(h, NULL, TRUE);
            }
        }
        return 0;
    }

    case WM_TIMER:
        if (w == ID_TIMER) {
            /* 音量同步（系统别处改动时跟随） */
            if (vol_available()) {
                int v = vol_get();
                if (v >= 0 && v != g_lastVol) {
                    g_lastVol = v;
                    SendMessageW(g_trackVol, TBM_SETPOS, TRUE, PctToPos(v));
                    InvalidateRect(h, NULL, TRUE);
                }
            }

            /* 亮度同步（稳定期内跳过回读，防 DDC/CI 延迟导致跳回） */
            if (bri_count() > 0 && bri_settled()) {
                int v = bri_get();
                if (v >= 0 && v != g_lastBri) {
                    g_lastBri = v;
                    SendMessageW(g_trackBri, TBM_SETPOS, TRUE, PctToPos(v));
                    InvalidateRect(h, NULL, TRUE);
                }
            }
        }
        return 0;

    case WM_RBUTTONUP:
        /* WM_RBUTTONUP 的 lParam 已是客户区坐标 */
        if (IsLeftSideClient(h, (int)(short)LOWORD(l)))
            vol_toggle_mute();                 /* 左半区：静音 */
        else if (bri_count() > 1)              /* 右半区：切换显示器 */ {
            bri_next();
            g_lastBri = bri_get();
            if (g_lastBri < 0) g_lastBri = 100;
            SendMessageW(g_trackBri, TBM_SETPOS, TRUE, PctToPos(g_lastBri));
            InvalidateRect(h, NULL, TRUE);
        }
        return 0;

    case WM_LBUTTONDBLCLK:
        DestroyWindow(h);
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        /* 显式擦除整块客户区，确保旧百分比文字不会残留叠加 */
        FillRect(dc, &rc, (HBRUSH)(COLOR_WINDOW + 1));
        int half = rc.right / 2;

        WCHAR buf[32];

        /* 标题行：音量 / 亮度 */
        RECT rvl = { 0, 6, half, 26 };
        RECT rbr = { half, 6, rc.right, 26 };
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(90, 90, 90));
        HFONT of = (HFONT)SelectObject(dc, g_fontSmall);
        DrawTextW(dc, L"音量", -1, &rvl, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        DrawTextW(dc, L"亮度", -1, &rbr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        /* 数值行 */
        RECT nvl = { 0, 26, half, 62 };
        RECT nbr = { half, 26, rc.right, 62 };
        SetTextColor(dc, RGB(20, 100, 220));
        SelectObject(dc, g_fontBig);

        if (g_lastVol >= 0) swprintf(buf, 32, L"%d%%", g_lastVol);
        else                wcscpy(buf, L"--");
        DrawTextW(dc, buf, -1, &nvl, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        if (g_lastBri >= 0) swprintf(buf, 32, L"%d%%", g_lastBri);
        else                wcscpy(buf, L"--");
        DrawTextW(dc, buf, -1, &nbr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        /* 中间分隔线 */
        SetTextColor(dc, RGB(210, 210, 210));
        RECT rsep = { half, 6, half + 1, 64 };
        HBRUSH hb = CreateSolidBrush(RGB(220, 220, 220));
        FillRect(dc, &rsep, hb);
        DeleteObject(hb);

        /* 当前显示器描述（过长省略） */
        if (bri_count() > 0) {
            RECT rd = { 6, rc.bottom - 44, rc.right - 6, rc.bottom - 26 };
            SetTextColor(dc, RGB(110, 110, 110));
            SelectObject(dc, g_fontSmall);
            DrawTextW(dc, bri_desc(bri_current()), -1, &rd,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(dc, g_fontBig);
        }

        /* 底部提示 */
        RECT rh = { 0, rc.bottom - 26, rc.right, rc.bottom };
        SetTextColor(dc, RGB(130, 130, 130));
        SelectObject(dc, g_fontSmall);
        DrawTextW(dc,
                  bri_count() > 1 ? L"右键:左静音/右切屏 · 双击关闭" : L"右键静音 · 双击关闭",
                  -1, &rh, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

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
        vol_uninit();
        bri_uninit();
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

    /* 初始化 Common Controls（Trackbar 所需） */
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    /* 两个模块独立初始化：某一个失败时仅禁用对应滑块 */
    vol_init();
    bri_init();

    if (!vol_available() && bri_count() == 0) {
        MessageBoxW(NULL,
            L"音量设备和支持亮度调节的显示器均不可用，程序无法运行。",
            L"错误", MB_ICONERROR | MB_OK);
        return 1;
    }

    /* ------------------------------------------------------------------
     * 窗口样式参考 qr-desktop：
     * 先创建一个不显示的宿主(owner)窗口，工作窗口以它为 owner。
     * 这样工作窗口可以保留【标准对话框样式的标题栏和关闭按钮】
     * （WS_CAPTION | WS_SYSMENU + WS_EX_DLGMODALFRAME），
     * 又因为有 owner 而不出现在任务栏 —— 比 WS_EX_TOOLWINDOW
     * 那种细小标题栏更接近普通窗口外观。
     * ------------------------------------------------------------------ */
    WNDCLASSEXW host_wc;
    ZeroMemory(&host_wc, sizeof(host_wc));
    host_wc.cbSize        = sizeof(host_wc);
    host_wc.lpfnWndProc   = DefWindowProcW;
    host_wc.hInstance     = inst;
    host_wc.lpszClassName = HOST_CLASS;
    RegisterClassExW(&host_wc);

    HWND host = CreateWindowExW(
        0, HOST_CLASS, L"Volume Brightness Host", WS_POPUP,
        0, 0, 0, 0, NULL, NULL, inst, NULL);

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = inst;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    /* 背景画刷：让 BeginPaint 每次重绘前擦除旧内容，避免多次 DrawText 数字叠加成色块 */
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = WND_CLASS;

    if (!RegisterClassExW(&wc)) {
        MessageBoxW(NULL, L"注册窗口类失败。", L"错误", MB_ICONERROR);
        return 1;
    }

    HWND h = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_DLGMODALFRAME,   /* 置顶 + 对话框式边框 */
        WND_CLASS,
        L"音量 / 亮度控制",
        WS_CAPTION | WS_SYSMENU,               /* 标准标题栏 + 系统菜单/关闭按钮 */
        0, 0, WIN_W, WIN_H,
        host, NULL, inst, NULL);               /* 以宿主为 owner：不在任务栏显示 */

    if (!h) {
        MessageBoxW(NULL, L"创建窗口失败。", L"错误", MB_ICONERROR);
        return 1;
    }

    PlaceBottomRight(h);
    ShowWindow(h, show);
    UpdateWindow(h);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return (int)msg.wParam;
}
