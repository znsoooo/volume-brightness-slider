/* ============================================================================
 * volume.c
 *
 * 音量控制模块：封装 Core Audio API 的系统音量读写（0 ~ 100）。
 * 本文件只提供可复用的音量控制逻辑，【不含窗口循环】；
 * 窗口、滑块与交互由 main.c 统一实现。
 *
 * 对外接口（由 main.c 声明并调用）：
 *   vol_init / vol_uninit / vol_available
 *   vol_get / vol_set / vol_toggle_mute
 * ========================================================================== */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

/*
 * 让 SDK 头文件生成音频 GUID 的真实定义。
 * 使用系统自带的正确 GUID，避免手工硬编码出错，也无需额外链接 uuid 库。
 * 注意：只能在某一个编译单元里定义 INITGUID，否则会出现重复定义。
 */
#define INITGUID

#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>

#ifdef _MSC_VER
#pragma comment(lib, "ole32.lib")
#endif

/* ---------------------------------------------------------------------------
 * 模块内部状态
 * ------------------------------------------------------------------------ */
static IAudioEndpointVolume *g_vol       = NULL;
static BOOL                  g_comInited = FALSE;

/* ---------------------------------------------------------------------------
 * 初始化 / 释放
 * ------------------------------------------------------------------------ */
int vol_init(void)
{
    HRESULT hr = CoInitialize(NULL);
    if (SUCCEEDED(hr))
        g_comInited = TRUE;
    else if (hr != RPC_E_CHANGED_MODE)
        return 0;

    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;

    hr = CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                          &IID_IMMDeviceEnumerator, (void **)&en);
    if (FAILED(hr)) goto fail;

    hr = en->lpVtbl->GetDefaultAudioEndpoint(en, eRender, eConsole, &dev);
    if (FAILED(hr)) goto fail;

    hr = dev->lpVtbl->Activate(dev, &IID_IAudioEndpointVolume, CLSCTX_ALL,
                               NULL, (void **)&g_vol);

    dev->lpVtbl->Release(dev);
    en->lpVtbl->Release(en);
    return SUCCEEDED(hr) ? 1 : 0;

fail:
    if (dev) dev->lpVtbl->Release(dev);
    if (en)  en->lpVtbl->Release(en);
    if (g_comInited) { CoUninitialize(); g_comInited = FALSE; }
    return 0;
}

void vol_uninit(void)
{
    if (g_vol) { g_vol->lpVtbl->Release(g_vol); g_vol = NULL; }
    if (g_comInited) { CoUninitialize(); g_comInited = FALSE; }
}

int vol_available(void)
{
    return g_vol != NULL;
}

/* ---------------------------------------------------------------------------
 * 音量读写
 * ------------------------------------------------------------------------ */
int vol_get(void)
{
    float level = 0.0f;
    if (g_vol && SUCCEEDED(g_vol->lpVtbl->GetMasterVolumeLevelScalar(g_vol, &level)))
        return (int)(level * 100.0f + 0.5f);
    return -1;
}

void vol_set(int level)
{
    if (level < 0)   level = 0;
    if (level > 100) level = 100;
    if (g_vol)
        g_vol->lpVtbl->SetMasterVolumeLevelScalar(g_vol, (float)level / 100.0f, NULL);
}

void vol_toggle_mute(void)
{
    if (!g_vol) return;
    BOOL muted = FALSE;
    if (SUCCEEDED(g_vol->lpVtbl->GetMute(g_vol, &muted)))
        g_vol->lpVtbl->SetMute(g_vol, !muted, NULL);
}
