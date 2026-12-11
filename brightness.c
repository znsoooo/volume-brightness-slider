/* ============================================================================
 * brightness.c
 *
 * 亮度控制模块：封装 Monitor Configuration API (DDC/CI) 的亮度读写。
 * 本文件只提供可复用的亮度控制逻辑，【不含窗口循环】；
 * 窗口、滑块与交互由 main.c 统一实现。
 *
 * 对外接口（由 main.c 声明并调用）：
 *   bri_init / bri_uninit / bri_count
 *   bri_get / bri_set / bri_settled / bri_fail_reason
 *
 * 说明：亮度走 VESA MCCS / DDC/CI，需要显示器本身支持并在 OSD 中开启 DDC/CI。
 * ========================================================================== */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <stdlib.h>
#include <wchar.h>

#ifdef _MSC_VER
#pragma comment(lib, "dxva2.lib")
#endif

/* ---------------------------------------------------------------------------
 * 常量配置
 * ------------------------------------------------------------------------ */
#define MAX_MONITORS    16

/* 设置后多久内不做定时回读，避免 DDC/CI 延迟导致滑块跳回（由本模块判定） */
#define SETTLE_MS       900

/* ---------------------------------------------------------------------------
 * 数据结构与模块内部状态
 * ------------------------------------------------------------------------ */
typedef struct {
    HANDLE h;                                          /* 物理显示器句柄 */
    WCHAR  desc[PHYSICAL_MONITOR_DESCRIPTION_SIZE];    /* 显示器描述 */
    DWORD  min;                                        /* 该显示器亮度下限 */
    DWORD  max;                                        /* 该显示器亮度上限 */
} MONITOR_ENTRY;

static MONITOR_ENTRY g_mons[MAX_MONITORS];
static int           g_count = 0;
static int           g_cur   = 0;   /* 当前控制的显示器索引 */
static DWORD         g_lastSetTick = 0;

/* 初始化时的诊断信息：用于亮度不可用时向用户说明原因 */
static BOOL          g_sawPhysical = FALSE;   /* 是否枚举到物理显示器 */
static BOOL          g_sawCapable  = FALSE;   /* 是否有显示器支持 MC_CAPS_BRIGHTNESS */
static BOOL          g_readFail    = FALSE;   /* 支持能力但读取亮度值失败 */
static const WCHAR  *g_failReason  = NULL;    /* NULL 表示亮度可用 */

/* ---------------------------------------------------------------------------
 * 百分比 <-> 显示器实际亮度值（各显示器 min/max 不同）
 * ------------------------------------------------------------------------ */
static DWORD PctToValue(int pct)
{
    MONITOR_ENTRY *m = &g_mons[g_cur];
    if (pct < 0)   pct = 0;
    if (pct > 100) pct = 100;
    return m->min + (m->max - m->min) * (DWORD)pct / 100;
}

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
 * 枚举支持亮度调节的物理显示器
 * ------------------------------------------------------------------------ */
static BOOL CALLBACK EnumMonProc(HMONITOR hMon, HDC hdc, LPRECT rc, LPARAM lp)
{
    (void)hdc; (void)rc; (void)lp;

    DWORD n = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMon, &n) || n == 0)
        return TRUE;
    g_sawPhysical = TRUE;

    LPPHYSICAL_MONITOR arr = (LPPHYSICAL_MONITOR)malloc(n * sizeof(PHYSICAL_MONITOR));
    if (!arr) return TRUE;

    if (GetPhysicalMonitorsFromHMONITOR(hMon, n, arr)) {
        for (DWORD i = 0; i < n; i++) {
            DWORD caps = 0, ct = 0;
            BOOL supported = FALSE;

            if (GetMonitorCapabilities(arr[i].hPhysicalMonitor, &caps, &ct) &&
                (caps & MC_CAPS_BRIGHTNESS)) {
                g_sawCapable = TRUE;
                DWORD min = 0, cur = 0, max = 0;
                if (GetMonitorBrightness(arr[i].hPhysicalMonitor, &min, &cur, &max) &&
                    max > min && g_count < MAX_MONITORS) {
                    MONITOR_ENTRY *m = &g_mons[g_count++];
                    m->h   = arr[i].hPhysicalMonitor;
                    m->min = min;
                    m->max = max;
                    wcsncpy(m->desc, arr[i].szPhysicalMonitorDescription,
                            PHYSICAL_MONITOR_DESCRIPTION_SIZE - 1);
                    m->desc[PHYSICAL_MONITOR_DESCRIPTION_SIZE - 1] = L'\0';
                    supported = TRUE;   /* 句柄保留，退出时统一销毁 */
                }
                else {
                    g_readFail = TRUE;
                }
            }

            if (!supported)
                DestroyPhysicalMonitor(arr[i].hPhysicalMonitor);
        }
    }

    free(arr);
    return TRUE;
}

/* ---------------------------------------------------------------------------
 * 对外接口
 * ------------------------------------------------------------------------ */
int bri_init(void)
{
    g_sawPhysical = FALSE;
    g_sawCapable  = FALSE;
    g_readFail    = FALSE;
    g_failReason  = NULL;

    if (!EnumDisplayMonitors(NULL, NULL, EnumMonProc, 0))
        g_failReason = L"系统无法枚举显示器（API 调用失败）";

    if (g_count > 0) {
        g_failReason = NULL;
    }
    else if (!g_failReason) {
        if (g_readFail)
            g_failReason = L"显示器支持亮度调节，但读取当前亮度失败";
        else if (g_sawCapable)
            g_failReason = L"检测到支持亮度调节的显示器，但无法获取有效亮度范围";
        else if (g_sawPhysical)
            g_failReason = L"显示器不支持 DDC/CI 亮度调节，请在显示器 OSD 菜单中开启 DDC/CI 或确认硬件支持";
        else
            g_failReason = L"未检测到物理显示器（可能处于远程桌面或虚拟显示器环境）";
    }
    return g_count;
}

void bri_uninit(void)
{
    for (int i = 0; i < g_count; i++)
        DestroyPhysicalMonitor(g_mons[i].h);
    g_count = 0;
    g_cur   = 0;
}

int bri_count(void)
{
    return g_count;
}

int bri_get(void)
{
    if (g_count == 0) return -1;
    DWORD min = 0, cur = 0, max = 0;
    if (!GetMonitorBrightness(g_mons[g_cur].h, &min, &cur, &max))
        return -1;
    return ValueToPct(cur);
}

void bri_set(int pct)
{
    if (g_count == 0) return;
    if (pct < 0)   pct = 0;
    if (pct > 100) pct = 100;
    g_lastSetTick = GetTickCount();
    SetMonitorBrightness(g_mons[g_cur].h, PctToValue(pct));
}

/* 设置亮度后是否已过稳定期（供 main.c 决定是否回读，防跳回） */
int bri_settled(void)
{
    return (GetTickCount() - g_lastSetTick) >= SETTLE_MS;
}

/* 亮度不可用时的原因说明（供 main.c 启动时弹窗提示） */
const WCHAR *bri_fail_reason(void)
{
    return g_failReason ? g_failReason : L"未知原因";
}
