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
 * 交互：
 *   拖动滑块        —— 左调音量，右调亮度
 *   标题栏关闭按钮  —— 退出
 *   自动隐藏        —— 鼠标离开窗口及其右侧至屏幕边缘的区域持续 2 秒后，
 *                      窗口从当前位置直接向右滑出屏幕（保留当前 Y）
 *   边缘唤出        —— 鼠标移到屏幕右边缘、对应隐藏前纵坐标范围内时，
 *                      从隐藏位置向左滑回贴近屏幕右侧（Y 保持隐藏前的 Y），再保持 2 秒
 *   多显示器        —— 检测到多个显示器时不启用自动隐藏/唤出，窗口常驻
 *   若显示器不支持亮度调节，右侧滑块不显示，并在启动时说明原因。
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
#define ID_TIMER        1003    /* 音量/亮度同步 + 鼠标空闲检测 */
#define ID_ANIM_TIMER   1004    /* 滑入/滑出动画 */

/* 自动隐藏交互参数 */
#define IDLE_MS         2000    /* 鼠标离开"不隐藏区域"持续多久后滑出 */
#define ANIM_MS         16      /* 动画帧间隔 */
#define SLIDE_STEP      16      /* 每帧水平移动像素 */
#define EDGE_W          16      /* 屏幕右边缘唤出触发带宽度 */
#define EDGE_TOL        12      /* 纵坐标容差（隐藏前窗口上下各放宽） */

/* 滑动状态 */
enum { SLIDE_SHOWN, SLIDE_HIDDEN };

/* 紧凑布局：滑块与窗口左右边缘、滑块彼此之间均留 GAP，底部留 TRACK_BOTTOM */
#define COL_W           28
#define CLIENT_H        224
#define TRACK_BOTTOM    4
#define GAP             4
#define MARGIN          8

/* 字号（像素高度，对应 CreateFontW 第一个参数；同时作为文字区高度） */
#define FONT_LABEL_PX   20      /* 音量亮度标签字号 */
#define FONT_PCT_PX     22      /* 百分比数字字号 */

/* 纵向间距（像素）：以下三个宏都表示"空隙"，不是绝对坐标
 *   LABEL_TOP    —— 窗口上边缘 到 标签文字顶边
 *   LABEL_BOTTOM —— 标签文字底边 到 百分比文字顶边
 *   TRACK_TOP    —— 百分比文字底边 到 滑块顶边
 * 改这里即可调整疏密，下面的派生宏会自动算出绝对位置。 */
#define LABEL_TOP       4
#define LABEL_BOTTOM    0
#define TRACK_TOP       4

/* 由间距 + 字号派生的绝对 Y（供绘制与滑块定位共用，无需手动修改） */
#define Y_LABEL_TOP     (LABEL_TOP)
#define Y_LABEL_BOT     (Y_LABEL_TOP + FONT_LABEL_PX)
#define Y_PCT_TOP       (Y_LABEL_BOT + LABEL_BOTTOM)
#define Y_PCT_BOT       (Y_PCT_TOP + FONT_PCT_PX)
#define Y_TRACK_TOP     (Y_PCT_BOT + TRACK_TOP)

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

/* 自动隐藏状态 */
static int       g_slideState = SLIDE_SHOWN;  /* 当前处于显示还是隐藏 */
static int       g_slideTargetX = 0;          /* 动画目标 X */
static int       g_slideStep = 0;             /* 动画方向步长（+右/-左），0 表示无动画 */
static DWORD     g_idleSince  = 0;            /* 鼠标离开"不隐藏区域"的起始时刻 */
static int       g_mouseInside = 0;           /* 上一帧鼠标是否在新进入边缘带（用于边沿触发唤出） */
static int       g_homeX = 0, g_homeY = 0;    /* 窗口停靠的原始位置（右下角） */
static int       g_hiddenX = 0;               /* 隐藏位置（屏幕外） */
static int       g_hideY = 0;                 /* 隐藏前窗口的 Y：唤出时回到该纵坐标 */
static int       g_autoHide = 1;              /* 多显示器时置 0，禁用隐藏策略 */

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
 * 自动隐藏 / 边缘唤出
 * ------------------------------------------------------------------------ */
/* "不隐藏区域"：窗口左边缘(x1)右侧、且与窗口同高度(y1~y2)的整条横带。
 * 鼠标落在这里都不隐藏——既包含窗口本身，也包含窗口右侧到屏幕右边缘的缝隙。 */
static BOOL MouseInWindow(HWND h)
{
    POINT pt;
    GetCursorPos(&pt);
    RECT rc;
    GetWindowRect(h, &rc);
    return (pt.x >= rc.left) &&
           (pt.y >= rc.top) && (pt.y <= rc.bottom);
}

/* 鼠标是否落在"屏幕右边缘 + 隐藏前窗口纵坐标范围"的唤出触发区 */
static BOOL MouseInEdgeZone(void)
{
    POINT pt;
    GetCursorPos(&pt);
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    BOOL inX = (pt.x >= screenW - EDGE_W);
    BOOL inY = (pt.y >= g_hideY - EDGE_TOL) &&
               (pt.y <= g_hideY + g_winH + EDGE_TOL);
    return inX && inY;
}

/* 启动一次滑动动画；dir > 0 向右隐藏，dir < 0 向左唤出 */
static void StartSlide(HWND h, int dir, int targetX)
{
    g_slideStep = dir * SLIDE_STEP;
    g_slideTargetX = targetX;
    SetTimer(h, ID_ANIM_TIMER, ANIM_MS, NULL);
}

/* ---------------------------------------------------------------------------
 * 窗口过程
 * ------------------------------------------------------------------------ */
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_CREATE: {
        g_fontLabel = CreateFontW(FONT_LABEL_PX, 0, 0, 0, FW_BOLD, 0, 0, 0,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
        g_fontPct = CreateFontW(FONT_PCT_PX, 0, 0, 0, FW_BOLD, 0, 0, 0,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

        RECT client;
        GetClientRect(h, &client);
        int trackH = client.bottom - Y_TRACK_TOP - TRACK_BOTTOM;
        if (trackH < 80) trackH = 80;

        /* 按显示需要排布列，各列之间及与窗口左右边缘均留 GAP */
        int col = 0;
        if (g_showVol) {
            g_trackVol = CreateWindowExW(0, TRACKBAR_CLASS, L"",
                WS_CHILD | WS_VISIBLE | TBS_VERT | TBS_NOTICKS,
                ColX(col), Y_TRACK_TOP, COL_W, trackH, h, (HMENU)ID_TRACK_VOL, g_inst, NULL);
            col++;
        }
        if (g_showBri) {
            g_trackBri = CreateWindowExW(0, TRACKBAR_CLASS, L"",
                WS_CHILD | WS_VISIBLE | TBS_VERT | TBS_NOTICKS,
                ColX(col), Y_TRACK_TOP, COL_W, trackH, h, (HMENU)ID_TRACK_BRI, g_inst, NULL);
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

            /* 多显示器下禁用隐藏策略；动画进行中不重复触发判定 */
            if (!g_autoHide || g_slideStep != 0) return 0;

            if (g_slideState == SLIDE_SHOWN) {
                if (MouseInWindow(h)) {
                    /* 鼠标在不隐藏区域：重置空闲计时 */
                    g_idleSince = GetTickCount();
                }
                else if (GetTickCount() - g_idleSince >= IDLE_MS) {
                    /* 鼠标离开满 IDLE_MS：记录当前 Y，从当前位置直接向右滑出 */
                    RECT rcNow;
                    GetWindowRect(h, &rcNow);
                    g_hideY = rcNow.top;
                    StartSlide(h, 1, g_hiddenX);
                }
            }
            else if (g_slideState == SLIDE_HIDDEN) {
                BOOL zone = MouseInEdgeZone();
                /* 仅在鼠标"新进入"触发带时唤出，避免停留在边缘反复滑动 */
                if (zone && !g_mouseInside)
                    StartSlide(h, -1, g_homeX);  /* 回到贴近右边缘，Y 仍是隐藏前的 g_hideY */
                g_mouseInside = zone;
            }
        }
        else if (w == ID_ANIM_TIMER) {
            /* 滑动动画：逐步移动窗口，到达目标后停止 */
            RECT rc;
            GetWindowRect(h, &rc);
            int nx = rc.left + g_slideStep;
            BOOL done = FALSE;
            if (g_slideStep > 0 && nx >= g_slideTargetX) { nx = g_slideTargetX; done = TRUE; }
            if (g_slideStep < 0 && nx <= g_slideTargetX) { nx = g_slideTargetX; done = TRUE; }
            SetWindowPos(h, NULL, nx, g_hideY, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

            if (done) {
                KillTimer(h, ID_ANIM_TIMER);
                g_slideStep = 0;
                if (g_slideTargetX == g_hiddenX) {
                    g_slideState = SLIDE_HIDDEN;
                    g_mouseInside = MouseInEdgeZone();
                }
                else {
                    /* 唤出完成：重新给 IDLE_MS 停留时间 */
                    g_slideState = SLIDE_SHOWN;
                    g_idleSince = GetTickCount();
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
            RECT rLabel = { ColX(col), Y_LABEL_TOP, ColX(col) + COL_W, Y_LABEL_BOT };
            RECT rPct   = { ColX(col), Y_PCT_TOP, ColX(col) + COL_W, Y_PCT_BOT };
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
            RECT rLabel = { ColX(col), Y_LABEL_TOP, ColX(col) + COL_W, Y_LABEL_BOT };
            RECT rPct   = { ColX(col), Y_PCT_TOP, ColX(col) + COL_W, Y_PCT_BOT };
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
        KillTimer(h, ID_ANIM_TIMER);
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
    g_homeX = wa.right  - g_winW - MARGIN;
    g_homeY = wa.bottom - g_winH - MARGIN;
    g_hideY = g_homeY;                      /* 初始 Y，隐藏时会按当前位置更新 */
    /* 隐藏位置：窗口整体移到屏幕右侧之外，一个像素也不留 */
    g_hiddenX = GetSystemMetrics(SM_CXSCREEN);
    g_slideState = SLIDE_SHOWN;
    g_idleSince = GetTickCount();
    g_mouseInside = MouseInWindow(h);
    SetWindowPos(h, HWND_TOPMOST, g_homeX, g_homeY, g_winW, g_winH, SWP_SHOWWINDOW);
}

/* ---------------------------------------------------------------------------
 * 程序入口
 * ------------------------------------------------------------------------ */
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show)
{
    (void)prev; (void)cmd;

    g_inst = inst;

    /* 多显示器时不启用自动隐藏/唤出策略，窗口常驻显示 */
    g_autoHide = (GetSystemMetrics(SM_CMONITORS) <= 1);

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
