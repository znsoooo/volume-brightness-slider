/* ============================================================================
 * volume_slider.c
 *
 * 功能：在 Windows 右下角显示一个置顶小窗口，内含纵向滑动条，
 *       拖动滑动条可将系统音量在 0 ~ 100 之间调节。
 *
 * 技术：纯 C (C99) + Win32 API + Core Audio API (IMMDevice / IAudioEndpointVolume)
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

/*
 * 让 SDK 头文件中的 DEFINE_GUID 生成实际的 GUID 定义。
 * 这样直接使用系统自带的正确 GUID，既避免手工硬编码出错，也无需额外链接 uuid 库。
 */
#define INITGUID

#include <windows.h>
#include <commctrl.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <stdio.h>

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#endif

/* ---------------------------------------------------------------------------
 * 常量配置
 * ------------------------------------------------------------------------ */
#define WND_CLASS       L"VolumeSliderWnd"
#define ID_TRACK        1001
#define ID_TIMER        1002

#define WIN_W           90
#define WIN_H           300
#define MARGIN          12

/*
 * Win32 的纵向 Trackbar：滑块在【顶部】时位置为 0，【底部】时为 100。
 * 音量直觉是"顶部=最大"，因此需要反转。若你的系统表现相反，改为 0 即可。
 */
#define INVERT_SLIDER   1

/* ---------------------------------------------------------------------------
 * 全局状态
 * ------------------------------------------------------------------------ */
static IAudioEndpointVolume *g_vol      = NULL;
static HWND                  g_track    = NULL;
static HFONT                 g_fontBig  = NULL;
static HFONT                 g_fontSmall= NULL;
static HINSTANCE             g_inst     = NULL;
static int                   g_lastVol  = -1;

/* ---------------------------------------------------------------------------
 * 滑块位置 <-> 音量 映射
 * ------------------------------------------------------------------------ */
static int PosToVolume(int pos)
{
    return INVERT_SLIDER ? (100 - pos) : pos;
}

static int VolumeToPos(int vol)
{
    return INVERT_SLIDER ? (100 - vol) : vol;
}

/* ---------------------------------------------------------------------------
 * Core Audio 初始化 / 读写
 * ------------------------------------------------------------------------ */
static BOOL AudioInit(void)
{
    HRESULT hr = CoInitialize(NULL);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE)
        return FALSE;

    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;

    hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                          &IID_IMMDeviceEnumerator, (void **)&en);
    if (FAILED(hr))
        goto fail;

    hr = en->lpVtbl->GetDefaultAudioEndpoint(en, eRender, eConsole, &dev);
    if (FAILED(hr))
        goto fail;

    hr = dev->lpVtbl->Activate(dev, &IID_IAudioEndpointVolume, CLSCTX_ALL,
                               NULL, (void **)&g_vol);

    dev->lpVtbl->Release(dev);
    en->lpVtbl->Release(en);
    return SUCCEEDED(hr);

fail:
    if (dev) dev->lpVtbl->Release(dev);
    if (en)  en->lpVtbl->Release(en);
    CoUninitialize();
    return FALSE;
}

static int AudioGetVolume(void)
{
    float level = 0.0f;
    if (g_vol && SUCCEEDED(g_vol->lpVtbl->GetMasterVolumeLevelScalar(g_vol, &level)))
        return (int)(level * 100.0f + 0.5f);
    return 0;
}

static void AudioSetVolume(int vol)
{
    if (vol < 0)   vol = 0;
    if (vol > 100) vol = 100;
    if (g_vol)
        g_vol->lpVtbl->SetMasterVolumeLevelScalar(g_vol, (float)vol / 100.0f, NULL);
}

static void AudioToggleMute(void)
{
    if (!g_vol) return;
    BOOL muted = FALSE;
    if (SUCCEEDED(g_vol->lpVtbl->GetMute(g_vol, &muted)))
        g_vol->lpVtbl->SetMute(g_vol, !muted, NULL);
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
        g_fontSmall = CreateFontW(12, 0, 0, 0, FW_NORMAL, 0, 0, 0,
            DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

        /* 按实际客户区高度放置滑块，给顶部数字和底部提示各留出空间 */
        RECT client;
        GetClientRect(h, &client);
        int trackY = 52;
        int trackH = client.bottom - trackY - 30;
        if (trackH < 80) trackH = 80;

        g_track = CreateWindowExW(0, TRACKBAR_CLASS, L"",
            WS_CHILD | WS_VISIBLE | TBS_VERT | TBS_AUTOTICKS | TBS_TOOLTIPS,
            25, trackY, 40, trackH, h, (HMENU)ID_TRACK, g_inst, NULL);

        SendMessageW(g_track, TBM_SETRANGE,  TRUE, MAKELONG(0, 100));
        SendMessageW(g_track, TBM_SETPAGESIZE, 0, 10);
        SendMessageW(g_track, TBM_SETLINESIZE, 0, 5);
        SendMessageW(g_track, TBM_SETTICFREQ, 10, 0);

        g_lastVol = AudioGetVolume();
        SendMessageW(g_track, TBM_SETPOS, TRUE, VolumeToPos(g_lastVol));

        /* 定时同步：当用户在系统别处（如快捷键、托盘）改变音量时同步滑块 */
        SetTimer(h, ID_TIMER, 400, NULL);
        return 0;
    }

    case WM_VSCROLL:
        /* Trackbar 通知父窗口时，lParam 是控件句柄 */
        if ((HWND)l == g_track)
        {
            int pos = (int)SendMessageW(g_track, TBM_GETPOS, 0, 0);
            g_lastVol = PosToVolume(pos);
            AudioSetVolume(g_lastVol);
            InvalidateRect(h, NULL, TRUE);
        }
        return 0;

    case WM_NOTIFY:
        /* 自定义滑块工具提示：显示反转后的真实音量，而不是原始位置值 */
        if (((NMHDR *)l)->idFrom == ID_TRACK && ((NMHDR *)l)->code == TTN_GETDISPINFO)
        {
            static WCHAR tip[16];
            int pos = (int)SendMessageW(g_track, TBM_GETPOS, 0, 0);
            swprintf(tip, 16, L"%d%%", PosToVolume(pos));
            ((NMTTDISPINFOW *)l)->lpszText = tip;
        }
        return 0;

    case WM_MOUSEWHEEL:
    {
        int delta = GET_WHEEL_DELTA_WPARAM(w);
        g_lastVol += (delta > 0) ? 5 : -5;
        if (g_lastVol < 0)   g_lastVol = 0;
        if (g_lastVol > 100) g_lastVol = 100;
        AudioSetVolume(g_lastVol);
        SendMessageW(g_track, TBM_SETPOS, TRUE, VolumeToPos(g_lastVol));
        InvalidateRect(h, NULL, TRUE);
        return 0;
    }

    case WM_TIMER:
        if (w == ID_TIMER)
        {
            int v = AudioGetVolume();
            if (v != g_lastVol)
            {
                g_lastVol = v;
                SendMessageW(g_track, TBM_SETPOS, TRUE, VolumeToPos(v));
                InvalidateRect(h, NULL, TRUE);
            }
        }
        return 0;

    case WM_RBUTTONUP:
        AudioToggleMute();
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

        WCHAR buf[32];
        swprintf(buf, 32, L"%d%%", AudioGetVolume());

        /* 顶部：当前音量百分比 */
        RECT rt = { 0, 0, rc.right, 48 };
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(20, 100, 220));
        HFONT of = (HFONT)SelectObject(dc, g_fontBig);
        DrawTextW(dc, buf, -1, &rt, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        /* 底部：操作提示 */
        RECT rh = { 0, rc.bottom - 26, rc.right, rc.bottom };
        SetTextColor(dc, RGB(130, 130, 130));
        HFONT os = (HFONT)SelectObject(dc, g_fontSmall);
        DrawTextW(dc, L"右键静音 · 双击关闭", -1, &rh,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        SelectObject(dc, os);   /* 先恢复大字体 */
        SelectObject(dc, of);   /* 再恢复原始字体 */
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
        if (g_vol) { g_vol->lpVtbl->Release(g_vol); g_vol = NULL; }
        CoUninitialize();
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

    if (!AudioInit())
    {
        MessageBoxW(NULL, L"无法初始化音频设备，请检查系统音量设置。",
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
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,   /* 置顶 + 不在任务栏显示 */
        WND_CLASS,
        L"音量控制",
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
