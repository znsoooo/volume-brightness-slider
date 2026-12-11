/* ============================================================================
 * main.c
 *
 * 功能：在 Windows 右下角显示一个置顶小窗口，内含纵向滑动条——
 *       左边调节系统音量（0~100），右边调节显示器亮度（0%~100%）。
 *
 * 技术：纯 C (C99) + Win32 API
 *       本文件负责窗口循环、界面绘制与交互控制；
 *       音量的 Core Audio 封装在 volume.c，
 *       亮度的 DDC/CI 封装在 brightness.c。
 *       三个源文件一起编译链接为【一个】可执行程序。
 *
 * 交互：仅拖动滑块调节；标题栏关闭按钮退出。
 *       若显示器不支持亮度调节，右侧滑块不显示，并在启动时说明原因。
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

/* 亮度模块 */
int  bri_init(void);         /* 返回可用显示器数量 */
void bri_uninit(void);
int  bri_count(void);
int  bri_get(void);          /* 返回 0~100，不可用返回 -1 */
void bri_set(int pct);
int  bri_settled(void);      /* 刚设置亮度后的稳定期内返回 0 */
const WCHAR *bri_fail_reason(void);  /* 亮度不可用时的原因说明 */

/* ---------------------------------------------------------------------------
 * 常量配置
 * ------------------------------------------------------------------------ */
#define WND_CLASS       L"VolumeBrightnessWnd"
#define HOST_CLASS      L"VolumeBrightnessHostWnd"   /* 隐藏宿主(owner)窗口类，用于不在任务栏显示 */
#define ID_TRACK_VOL    1001    /* 左：音量滑块 */
#define ID_TRACK_BRI    1002    /* 右：亮度滑块 */
#define ID_TIMER        1003

/* 紧凑布局：滑块与窗口左右边缘、滑块彼此之间均留 GAP，底部留 TRACK_BOTTOM */
#define COL_W           28
#define CLIENT_H        224
#define TRACK_TOP       62
#define TRACK_BOTTOM    4
#define GAP             4
#define MARGIN          8

/* 纵向 Trackbar：顶部位置为 0，底部为 100；反转后"顶部 = 100%"。 */
#define INVERT_SLIDER   1

/* ---------------------------------------------------------------------------
 * 全局状态
 * ------------------------------------------------------------------------ */
static HWND      g_trackVol   = NULL;
static HWND      g_trackBri   = NULL;
static HFONT     g_fontLabel  = NULL;   /* 放大的"音量/亮度"标题字体 */
static HFONT     g_fontPct    = NULL;   /* 百分比数字字体 */
static HINSTANCE g_inst       = NULL;

static int       g_showVol    = 0;      /* 音量滑块是否显示 */
static int       g_showBri    = 0;      /* 亮度滑块是否显示（硬件不支持时为 0） */
static int       g_clientW    = 0;
static int       g_winW       = 0;
static int       g_winH       = 0;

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

/* 第 col 列的左边界：距窗口左边缘 GAP，列与列之间也留 GAP */
static int ColX(int col)
{
    return GAP + col * (COL_W + GAP);
}

/* ---------------------------------------------------------------------------
 * 窗口过程
 * ------------------------------------------------------------------------ */
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE: {
        g_fontLabel = CreateFontW(20, 0, 0, 0, FW_BOLD, 0, 0, 0,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
        g_fontPct = CreateFontW(22, 0, 0, 0, FW_BOLD, 0, 0, 0,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

        RECT client;
        GetClientRect(h, &client);
        int trackH = client.bottom - TRACK_TOP - TRACK_BOTTOM;
        if (trackH < 80) trackH = 80;

        /* 按显示需要排布列，各列之间及与窗口左右边缘均留 GAP */
        int col = 0;
        if (g_showVol) {
            g_trackVol = CreateWindowExW(0, TRACKBAR_CLASS, L"",
                WS_CHILD | WS_VISIBLE | TBS_VERT | TBS_NOTICKS,
                ColX(col), TRACK_TOP, COL_W, trackH, h, (HMENU)ID_TRACK_VOL, g_inst, NULL);
            col++;
        }
        if (g_showBri) {
            g_trackBri = CreateWindowExW(0, TRACKBAR_CLASS, L"",
                WS_CHILD | WS_VISIBLE | TBS_VERT | TBS_NOTICKS,
                ColX(col), TRACK_TOP, COL_W, trackH, h, (HMENU)ID_TRACK_BRI, g_inst, NULL);
            col++;
        }

        HWND tracks[2] = { g_trackVol, g_trackBri };
        for (int i = 0; i < 2; i++) {
            if (!tracks[i]) continue;
            SendMessageW(tracks[i], TBM_SETRANGE,   TRUE, MAKELONG(0, 100));
            SendMessageW(tracks[i], TBM_SETPAGESIZE, 0, 10);
            SendMessageW(tracks[i], TBM_SETLINESIZE, 0, 5);
        }

        if (g_showVol) {
            g_lastVol = vol_get();
            SendMessageW(g_trackVol, TBM_SETPOS, TRUE,
                         PctToPos(g_lastVol < 0 ? 0 : g_lastVol));
        }
        if (g_showBri) {
            g_lastBri = bri_get();
            SendMessageW(g_trackBri, TBM_SETPOS, TRUE,
                         PctToPos(g_lastBri < 0 ? 0 : g_lastBri));
        }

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

    case WM_TIMER:
        if (w == ID_TIMER) {
            /* 音量同步（系统别处改动时跟随） */
            if (g_showVol) {
                int v = vol_get();
                if (v >= 0 && v != g_lastVol) {
                    g_lastVol = v;
                    SendMessageW(g_trackVol, TBM_SETPOS, TRUE, PctToPos(v));
                    InvalidateRect(h, NULL, TRUE);
                }
            }
            /* 亮度同步（稳定期内跳过回读，防 DDC/CI 延迟导致跳回） */
            if (g_showBri && bri_settled()) {
                int v = bri_get();
                if (v >= 0 && v != g_lastBri) {
                    g_lastBri = v;
                    SendMessageW(g_trackBri, TBM_SETPOS, TRUE, PctToPos(v));
                    InvalidateRect(h, NULL, TRUE);
                }
            }
        }
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        /* 显式擦除整块客户区，确保旧百分比文字不会残留叠加 */
        FillRect(dc, &rc, (HBRUSH)(COLOR_WINDOW + 1));
        SetBkMode(dc, TRANSPARENT);

        WCHAR buf[32];
        HFONT of = (HFONT)SelectObject(dc, g_fontLabel);
        int col = 0;

        if (g_showVol) {
            RECT rLabel = { ColX(col), 4, ColX(col) + COL_W, 30 };
            RECT rPct   = { ColX(col), 30, ColX(col) + COL_W, TRACK_TOP };
            SetTextColor(dc, RGB(60, 60, 60));
            DrawTextW(dc, L"音量", -1, &rLabel, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(dc, RGB(20, 100, 220));
            SelectObject(dc, g_fontPct);
            if (g_lastVol >= 0) swprintf(buf, 32, L"%d%%", g_lastVol);
            else                wcscpy(buf, L"--");
            DrawTextW(dc, buf, -1, &rPct, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, g_fontLabel);
            col++;
        }

        if (g_showBri) {
            RECT rLabel = { ColX(col), 4, ColX(col) + COL_W, 30 };
            RECT rPct   = { ColX(col), 30, ColX(col) + COL_W, TRACK_TOP };
            SetTextColor(dc, RGB(60, 60, 60));
            DrawTextW(dc, L"亮度", -1, &rLabel, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(dc, RGB(20, 100, 220));
            SelectObject(dc, g_fontPct);
            if (g_lastBri >= 0) swprintf(buf, 32, L"%d%%", g_lastBri);
            else                wcscpy(buf, L"--");
            DrawTextW(dc, buf, -1, &rPct, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, g_fontLabel);
            col++;
        }

        SelectObject(dc, of);
        EndPaint(h, &ps);
        return 0;
    }

    case WM_GETMINMAXINFO:
        /* 覆盖系统默认最小宽度（约 130px）：
         * 标题栏按钮占位使普通窗口有最小宽度下限，导致 COL_W*2 较小的值被抬高。
         * 这里把最小跟踪尺寸降到极小，让窗口宽度严格由 COL_W 决定。 */
        ((MINMAXINFO *)l)->ptMinTrackSize.x = 10;
        ((MINMAXINFO *)l)->ptMinTrackSize.y = 10;
        return 0;

    case WM_CLOSE:
        DestroyWindow(h);
        return 0;

    case WM_DESTROY:
        KillTimer(h, ID_TIMER);
        if (g_fontLabel) DeleteObject(g_fontLabel);
        if (g_fontPct)   DeleteObject(g_fontPct);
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
    int x = wa.right  - g_winW - MARGIN;
    int y = wa.bottom - g_winH - MARGIN;
    SetWindowPos(h, HWND_TOPMOST, x, y, g_winW, g_winH, SWP_SHOWWINDOW);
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

    /* 两个模块独立初始化：某一个失败时仅隐藏对应滑块 */
    vol_init();
    bri_init();

    g_showVol = vol_available();
    g_showBri = (bri_count() > 0);

    if (!g_showVol && !g_showBri) {
        MessageBoxW(NULL,
            L"音量设备和支持亮度调节的显示器均不可用，程序无法运行。",
            L"错误", MB_ICONERROR | MB_OK);
        return 1;
    }

    /* 亮度不可用：不显示右侧滑块，启动时弹出对话框说明具体原因 */
    if (!g_showBri) {
        WCHAR msg[512];
        swprintf(msg, 512,
            L"无法调节显示器亮度，右侧滑块已隐藏。\n\n原因：%s\n\n"
            L"亮度调节依赖显示器的 DDC/CI 功能，需显示器硬件支持并在 OSD 菜单中开启。",
            bri_fail_reason());
        MessageBoxW(NULL, msg, L"亮度调节不可用", MB_ICONWARNING | MB_OK);
    }

    /* 客户区宽度 = 列数×列宽 + (列数+1)×间距，左右边缘及列间各留 GAP */
    g_clientW = (g_showVol + g_showBri) * COL_W + (g_showVol + g_showBri + 1) * GAP;
    RECT wr = { 0, 0, g_clientW, CLIENT_H };
    AdjustWindowRectEx(&wr, WS_CAPTION | WS_SYSMENU, FALSE,
                       WS_EX_TOPMOST | WS_EX_DLGMODALFRAME);
    g_winW = wr.right - wr.left;
    g_winH = wr.bottom - wr.top;

    /* 先建一个不显示的宿主(owner)窗口，工作窗口以它为 owner。
     * 这样既保留标准对话框式标题栏与关闭按钮，又不会出现在任务栏。 */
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
    wc.style         = CS_HREDRAW | CS_VREDRAW;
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
        0, 0, g_winW, g_winH,
        host, NULL, inst, NULL);               /* 以隐藏宿主为 owner：不在任务栏显示 */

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
