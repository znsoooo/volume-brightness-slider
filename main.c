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
 * 界面：滑块上方各显示一个图标（音量喇叭 / 亮度太阳，透明底灰色），
 *       不再显示汉字标签和百分比数字。
 *
 * 交互：
 *   拖动滑块        —— 左调音量，右调亮度
 *   标题栏关闭按钮  —— 退出
 *   拖动吸附        —— 拖动窗口松手时若离某侧屏幕边缘不足 MARGIN（或拖出屏幕），
 *                      自动吸附到距该侧边缘正好 MARGIN 的位置
 *   自动隐藏        —— 窗口贴在屏幕左/右边缘（距离不超过 MARGIN）且鼠标离开
 *                      满 2 秒后，向该侧滑出屏幕；停在屏幕中间时不隐藏
 *   边缘唤出        —— 鼠标移到停靠侧屏幕边缘、隐藏前纵坐标范围内时，
 *                      滑回隐藏前的原始位置（X/Y 均恢复），再保持 2 秒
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
#define IDLE_MS         2000    /* 窗口靠边且鼠标离开多久后滑出 */
#define ANIM_MS         16      /* 动画帧间隔 */
#define SLIDE_STEP      16      /* 每帧水平移动像素 */
#define EDGE_W          16      /* 屏幕左右边缘唤出触发带宽度 */
#define EDGE_TOL        12      /* 纵坐标容差（隐藏前窗口上下各放宽） */

/* 滑动状态 */
enum { SLIDE_SHOWN, SLIDE_HIDDEN };
/* 停靠侧：决定向哪一侧滑出、从哪一侧唤出 */
enum { DOCK_RIGHT, DOCK_LEFT };

/* 紧凑布局：滑块与窗口左右边缘、滑块彼此之间均留 GAP，底部留 TRACK_BOTTOM */
#define COL_W           28
#define CLIENT_H        210
#define TRACK_BOTTOM    4
#define GAP             4
#define MARGIN          8

/* 图标：滑块上方只显示音量/亮度图标，尺寸为正方形（两者独立设置） */
#define ICON_PX_VOL     17      /* 音量图标边长（像素） */
#define ICON_PX_BRI     21      /* 亮度图标边长（像素） */

/* 纵向间距（像素）：表示"空隙"，不是绝对坐标
 *   ICON_TOP  —— 窗口上边缘 到 图标顶边
 *   ICON_GAP  —— 图标底边 到 滑块顶边
 * 改这里即可调整疏密，下面的派生宏会自动算出绝对位置。 */
#define ICON_TOP        6
#define ICON_GAP        6

/* 由间距 + 图标尺寸派生的绝对 Y（供绘制与滑块定位共用，无需手动修改） */
#define Y_ICON_TOP      (ICON_TOP)               /* 较高图标（亮度）的顶边 */
/* 音量图标较小，下移半个尺寸差，使两个图标的中心在同一水平线上 */
#define Y_ICON_VOL_TOP  (Y_ICON_TOP + (ICON_PX_BRI - ICON_PX_VOL) / 2)
#define Y_ICON_BOT      (Y_ICON_TOP + ICON_PX_BRI)  /* 以较高图标为准 */
#define Y_TRACK_TOP     (Y_ICON_BOT + ICON_GAP)   /* = 6+21+6 = 33 */

/* 纵向 Trackbar：顶部位置为 0，底部为 100；反转后"顶部 = 100%"。 */
#define INVERT_SLIDER   1

/* ---------------------------------------------------------------------------
 * 全局状态
 * ------------------------------------------------------------------------ */
static HWND      g_trackVol   = NULL;
static HWND      g_trackBri   = NULL;
static HINSTANCE g_inst       = NULL;

/* 图标 alpha 通道（自下而上）：由附件图标提取、转灰、去 A 后生成。
 * 音量 17x17、亮度 21x21；绘制时以固定灰色 + 该 alpha 做 AlphaBlend。 */
static const unsigned char g_volAlpha[ICON_PX_VOL * ICON_PX_VOL] = {
       0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,
       0,    0,    0,    0,    0,    0,    0,   45,  204,  181,    0,    0,    0,    0,    0,    0,
       0,    0,    0,    0,    0,    0,    0,   72,  218,  255,  205,    0,    0,    0,    0,   45,
     151,   38,    0,    0,    0,    0,    0,  111,  237,  255,  253,  200,    0,    0,    0,    0,
      44,  246,  117,    0,    0,   88,  135,  170,  251,  255,  247,  255,  203,    0,    0,   69,
      54,    0,  167,  183,    0,   36,  237,  255,  255,  253,  252,  253,  255,  203,    0,    0,
     155,  195,    0,   95,  234,   37,   77,  253,  250,  250,  253,  255,  252,  255,  202,    0,
       0,  108,  234,   43,   32,  234,   82,   69,  251,  252,  254,  255,  255,  252,  255,  202,
       0,    0,   67,  238,   73,    0,  223,   86,   88,  250,  254,  254,  255,  255,  252,  255,
     202,    0,    0,   56,  244,   84,    0,  222,   89,   91,  252,  251,  253,  255,  255,  252,
     255,  202,    0,    0,   61,  235,   73,    0,  226,   68,   79,  255,  251,  250,  252,  255,
     252,  255,  202,    0,    0,  120,  227,   29,   61,  240,   54,   27,  201,  250,  255,  255,
     251,  252,  255,  203,    0,    0,  167,  172,    0,  117,  231,    0,    0,   44,   96,  135,
     220,  255,  247,  255,  204,    0,    0,   59,   43,    0,  188,  176,    0,    0,    0,    0,
       0,   58,  211,  255,  253,  192,    0,    0,    0,    0,   56,  240,  100,    0,    0,    0,
       0,    0,    0,   51,  190,  255,  197,    0,    0,    0,    0,   43,  115,   26,    0,    0,
       0,    0,    0,    0,    0,   29,  193,  172,    0,    0,    0,    0,    0,    0,    0,    0,
       0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,
       0

};

static const unsigned char g_briAlpha[ICON_PX_BRI * ICON_PX_BRI] = {
       0,    0,    0,    0,    0,    0,    0,    0,    0,    0,   47,    0,    0,    0,    0,    0,
       0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,   53,  199,
      81,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,
       0,    0,    0,   79,  255,  141,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,
       0,    0,   51,  131,   52,    0,    0,    0,   38,  209,  105,    0,    0,    0,   29,  122,
      81,    0,    0,    0,    0,    0,    0,   62,  229,  213,   73,    0,    0,    0,   26,    0,
       0,    0,   43,  174,  248,  113,    0,    0,    0,    0,    0,    0,    0,  126,  230,  113,
       0,   65,   99,   92,   95,   76,    0,   60,  205,  166,   34,    0,    0,    0,    0,    0,
       0,    0,    0,   69,   47,   78,  209,  255,  255,  255,  224,  125,   34,   59,   33,    0,
       0,    0,    0,    0,    0,    0,    0,    0,    0,   75,  241,  255,  251,  250,  250,  254,
     255,  108,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,   39,  184,  254,
     242,  252,  253,  252,  243,  250,  229,   77,    0,    0,    0,    0,    0,    0,   78,  140,
     139,    0,   62,  225,  254,  249,  255,  255,  255,  254,  249,  255,   96,    0,  108,  132,
      88,    0,    0,  154,  252,  255,   60,   56,  236,  255,  250,  255,  255,  255,  253,  250,
     255,   91,   30,  216,  255,  192,   35,    0,    0,   49,   62,    0,   69,  225,  254,  249,
     255,  255,  255,  252,  249,  255,  101,    0,   35,   60,   37,    0,    0,    0,    0,    0,
       0,   31,  172,  255,  241,  249,  250,  250,  242,  253,  212,   65,    0,    0,    0,    0,
       0,    0,    0,    0,    0,    0,    0,   44,  205,  255,  255,  255,  255,  255,  242,   80,
       0,    0,    0,    0,    0,    0,    0,    0,    0,    0,   29,  122,   78,   51,  164,  220,
     240,  232,  179,   74,   47,  113,   51,    0,    0,    0,    0,    0,    0,    0,   39,  168,
     253,  113,    0,   30,   64,   58,   68,   40,    0,   63,  233,  207,   57,    0,    0,    0,
       0,    0,    0,   79,  219,  167,   35,    0,    0,    0,   61,    0,    0,    0,   25,  135,
     230,  118,    0,    0,    0,    0,    0,    0,   34,   82,   31,    0,    0,    0,   75,  255,
     120,    0,    0,    0,    0,   71,   53,    0,    0,    0,    0,    0,    0,    0,    0,    0,
       0,    0,    0,   71,  253,  120,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,
       0,    0,    0,    0,    0,    0,    0,    0,   40,  160,   65,    0,    0,    0,    0,    0,
       0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,
       0,    0,    0,    0,    0,    0,    0,    0,    0

};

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
static int       g_hiddenX = 0;               /* 当前停靠侧的隐藏位置（屏幕外 X） */
static int       g_hideX = 0;                 /* 隐藏前窗口的 X：唤出时回到该横坐标 */
static int       g_hideY = 0;                 /* 隐藏前窗口的 Y：唤出时回到该纵坐标 */
static int       g_dockSide = DOCK_RIGHT;     /* 窗口当前停靠侧：右/左 */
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
 * 绘制透明灰色图标
 *   alpha 数据为自下而上的灰度蒙版（尺寸由 px 参数指定）；用固定灰色作源、
 *   把 alpha 写进 32bpp DIB 的 alpha 通道，再用 AlphaBlend 叠加到窗口。
 *   注意：AC_SRC_ALPHA 要求源 RGB 已经"预乘 alpha"（RGB = 灰 * alpha / 255），
 *   若直接把 RGB 固定为灰值，半透明像素会出现彩色杂点（花屏）。
 * ------------------------------------------------------------------------ */
#define ICON_GRAY  110      /* 图标灰色深浅（0~255） */

static void DrawAlphaIcon(HDC dc, int x, int y, const unsigned char *alpha, int px)
{
    int n = px * px;
    BITMAPINFO bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize     = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth    = px;
    bi.bmiHeader.biHeight   = px;   /* 正：自下而上 DIB */
    bi.bmiHeader.biPlanes   = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HBITMAP hbmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!hbmp || !bits) return;

    unsigned char *p = (unsigned char *)bits;
    for (int i = 0; i < n; i++) {
        int a = alpha[i];
        /* 预乘 alpha：RGB 必须先乘以 a/255，否则 AlphaBlend 在半透明
         * 像素上会产生偏色/彩色噪点。三个通道相同 => 仍是中性灰。 */
        unsigned char v = (unsigned char)(ICON_GRAY * a / 255);
        p[i * 4 + 0] = v;                 /* B */
        p[i * 4 + 1] = v;                 /* G */
        p[i * 4 + 2] = v;                 /* R */
        p[i * 4 + 3] = (unsigned char)a;  /* A */
    }

    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, hbmp);
    BLENDFUNCTION bf;
    bf.BlendOp             = AC_SRC_OVER;
    bf.BlendFlags          = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat         = AC_SRC_ALPHA;   /* 使用源每像素 alpha */
    AlphaBlend(dc, x, y, px, px,
               mem, 0, 0, px, px, bf);

    SelectObject(mem, old);
    DeleteDC(mem);
    DeleteObject(hbmp);
}

/* ---------------------------------------------------------------------------
 * 自动隐藏 / 边缘唤出
 * ------------------------------------------------------------------------ */
/* "不隐藏区域"：鼠标在窗口矩形内，或在窗口与停靠侧屏幕边缘之间的缝隙内。
 * 必须按左右两侧对称判断——若只按"窗口左边缘右侧"判断，窗口贴左边缘时
 * rc.left≈0，整条横带覆盖几乎整个屏幕，鼠标在任意位置都被算作"在内"，
 * 空闲计时被无限重置，左侧停靠就永远不会隐藏。 */
static BOOL MouseInWindow(HWND h)
{
    POINT pt;
    GetCursorPos(&pt);
    RECT rc;
    GetWindowRect(h, &rc);
    int screenW = GetSystemMetrics(SM_CXSCREEN);

    /* 鼠标在窗口矩形内 */
    if (pt.x >= rc.left && pt.x <= rc.right &&
        pt.y >= rc.top && pt.y <= rc.bottom)
        return TRUE;

    /* 同高度下，鼠标在窗口与停靠侧屏幕边缘之间的缝隙内也算"在内" */
    if (pt.y >= rc.top && pt.y <= rc.bottom) {
        if (rc.right >= screenW - MARGIN && pt.x >= rc.right)  /* 右停靠：右侧缝隙 */
            return TRUE;
        if (rc.left <= MARGIN && pt.x <= rc.left)              /* 左停靠：左侧缝隙 */
            return TRUE;
    }
    return FALSE;
}

/* 鼠标是否落在"停靠侧屏幕边缘 + 隐藏前窗口纵坐标范围"的唤出触发区 */
static BOOL MouseInEdgeZone(void)
{
    POINT pt;
    GetCursorPos(&pt);
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    BOOL inX = (g_dockSide == DOCK_RIGHT)
             ? (pt.x >= screenW - EDGE_W)      /* 右边缘触发带 */
             : (pt.x <= EDGE_W);               /* 左边缘触发带 */
    BOOL inY = (pt.y >= g_hideY - EDGE_TOL) &&
               (pt.y <= g_hideY + g_winH + EDGE_TOL);
    return inX && inY;
}

/* 判断窗口当前是否贴近屏幕左/右边缘（距离不超过 MARGIN）。
 * 只有贴边时才允许自动隐藏；停在屏幕中间则常驻不隐藏。 */
static int DockSideAt(HWND h)
{
    RECT rc;
    GetWindowRect(h, &rc);
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    if (rc.right >= screenW - MARGIN) return DOCK_RIGHT;  /* 贴右边缘 */
    if (rc.left <= MARGIN)            return DOCK_LEFT;   /* 贴左边缘 */
    return -1;                                            /* 在中间：不隐藏 */
}

/* 启动一次水平滑动动画；dir 为 +1 向右、-1 向左，targetX 为目标横坐标 */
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
        WORD code = LOWORD(w);
        /* 一次音量调节只在结束时响一声：TB_THUMBPOSITION 和 TB_ENDTRACK
         * 会在松手时连续到达，用标志去重；键盘调节同样会收到 TB_ENDTRACK。 */
        static BOOL s_volBeeped = TRUE;
        if (src == g_trackVol) {
            int pos = (int)SendMessageW(g_trackVol, TBM_GETPOS, 0, 0);
            g_lastVol = PosToPct(pos);
            vol_set(g_lastVol);
            /* 图标是静态的，不随数值变化；滑块自身会重绘，无需整窗失效。
             * 这里若 InvalidateRect 整窗，拖动时的连续 WM_VSCROLL 会触发
             * 高频擦背景重绘，造成窗口闪烁。 */
            if (code == TB_THUMBPOSITION || code == TB_ENDTRACK) {
                if (!s_volBeeped) {
                    /* 系统音经过当前主音量播放，响度即刚设置的音量大小。 */
                    MessageBeep(MB_ICONASTERISK);
                    s_volBeeped = TRUE;
                }
            }
            else {
                s_volBeeped = FALSE;   /* 正在调节（拖动/按键） */
            }
        }
        else if (src == g_trackBri) {
            int pos = (int)SendMessageW(g_trackBri, TBM_GETPOS, 0, 0);
            g_lastBri = PosToPct(pos);
            bri_set(g_lastBri);
        }
        return 0;
    }

    case WM_EXITSIZEMOVE: {
        /* 拖动窗口结束（松手）时：若窗口离某侧屏幕边缘不足 MARGIN
         * （包括被拖到屏幕外），把它吸附到距该侧边缘正好 MARGIN 的位置，
         * 之后从这个位置开始隐藏；唤出时也恢复到这个 MARGIN 位置。 */
        RECT rc;
        GetWindowRect(h, &rc);
        int screenW = GetSystemMetrics(SM_CXSCREEN);
        int nx = rc.left;
        if (rc.right > screenW - MARGIN) {
            /* 靠右（含拖出右侧）：右边缘对齐到 screenW - MARGIN */
            nx = screenW - MARGIN - (rc.right - rc.left);
        }
        else if (rc.left < MARGIN) {
            /* 靠左（含拖出左侧）：左边缘对齐到 MARGIN */
            nx = MARGIN;
        }
        if (nx != rc.left) {
            SetWindowPos(h, NULL, nx, rc.top, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        /* 吸附后重置空闲计时，从新位置重新计算 2 秒 */
        g_idleSince = GetTickCount();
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
                }
            }
            /* 亮度同步（稳定期内跳过回读，防 DDC/CI 延迟导致跳回） */
            if (g_showBri && bri_settled()) {
                int v = bri_get();
                if (v >= 0 && v != g_lastBri) {
                    g_lastBri = v;
                    SendMessageW(g_trackBri, TBM_SETPOS, TRUE, PctToPos(v));
                }
            }

            /* 多显示器下禁用隐藏策略；动画进行中不重复触发判定 */
            if (!g_autoHide || g_slideStep != 0) return 0;

            if (g_slideState == SLIDE_SHOWN) {
                /* 窗口不在左右边缘（在屏幕中间）时不隐藏，并重置空闲计时 */
                int side = DockSideAt(h);
                if (side < 0 || MouseInWindow(h)) {
                    g_idleSince = GetTickCount();
                }
                else if (GetTickCount() - g_idleSince >= IDLE_MS) {
                    /* 贴边且鼠标离开满 IDLE_MS：记录完整位置，向该侧滑出屏幕 */
                    RECT rcNow;
                    GetWindowRect(h, &rcNow);
                    g_hideX = rcNow.left;
                    g_hideY = rcNow.top;
                    g_dockSide = side;
                    if (g_dockSide == DOCK_RIGHT) {
                        /* 贴右边缘：向右滑出屏幕外 */
                        g_hiddenX = GetSystemMetrics(SM_CXSCREEN);
                        StartSlide(h, 1, g_hiddenX);
                    } else {
                        /* 贴左边缘：向左滑出屏幕外（窗口右边缘到 0 即完全移出） */
                        g_hiddenX = -g_winW;
                        StartSlide(h, -1, g_hiddenX);
                    }
                }
            }
            else if (g_slideState == SLIDE_HIDDEN) {
                BOOL zone = MouseInEdgeZone();
                /* 仅在鼠标"新进入"触发带时唤出，避免停留在边缘反复滑动 */
                if (zone && !g_mouseInside) {
                    /* 回到隐藏前的完整位置（X/Y 都恢复） */
                    StartSlide(h, (g_dockSide == DOCK_RIGHT) ? -1 : 1, g_hideX);
                }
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
        /* 擦除整块客户区背景 */
        FillRect(dc, &rc, (HBRUSH)(COLOR_WINDOW + 1));

        /* 滑块上方只画图标，居中于各自列 */
        int col = 0;
        if (g_showVol) {
            int ix = ColX(col) + (COL_W - ICON_PX_VOL) / 2;
            DrawAlphaIcon(dc, ix, Y_ICON_VOL_TOP, g_volAlpha, ICON_PX_VOL);
            col++;
        }
        if (g_showBri) {
            int ix = ColX(col) + (COL_W - ICON_PX_BRI) / 2;
            DrawAlphaIcon(dc, ix, Y_ICON_TOP, g_briAlpha, ICON_PX_BRI);
            col++;
        }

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
    g_hideX = g_homeX;                      /* 初始：隐藏前位置即停靠位置 */
    g_hideY = g_homeY;                      /* 初始 Y，隐藏时会按当前位置更新 */
    g_dockSide = DOCK_RIGHT;                /* 初始停靠右下角 */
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
    /* 背景画刷：让 BeginPaint 每次重绘前擦除旧内容，保证图标重绘不残留 */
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
        WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,  /* 标题栏 + 关闭按钮；父窗口重绘不覆盖滑块子窗口 */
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
