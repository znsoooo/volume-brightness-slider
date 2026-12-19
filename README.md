# Windows 音量/亮度调节滑块

纯 C 编写的 Windows 小程序：在屏幕**右下角**显示一个**始终置顶**的小窗口，窗口内是紧凑排列的纵向滑动条——**左边调节系统音量，右边调节显示器亮度**（硬件不支持亮度调节时右侧滑块不显示）。

| 项目 | 内容 |
| --- | --- |
| 音量模块 | `volume.c` —— Core Audio API 封装（ole32） |
| 亮度模块 | `brightness.c` —— Monitor Configuration API / DDC/CI 封装（dxva2） |
| 窗口与总控 | `main.c` —— 窗口循环、界面绘制、交互控制 |

## 一、代码结构

- `volume.c`：音量模块，保留可复用的 Core Audio 读写逻辑。
- `brightness.c`：亮度模块，保留可复用的 DDC/CI 枚举与读写逻辑。
- `main.c`：程序入口与窗口循环，声明两个模块的接口并调用它们，把音量和亮度组合进一个窗口。滑块位置与百分比的映射、紧凑布局与界面绘制等界面层逻辑。

## 二、功能

| 操作 | 效果 |
| --- | --- |
| 拖动左滑块 | 调节系统音量（0%~100%） |
| 拖动右滑块 | 调节显示器亮度（0%~100%，DDC/CI 硬件级） |
| 点击标题栏关闭按钮 | 退出程序 |
| 外部改变音量/亮度 | 两个滑块各自自动同步 |
| 拖动窗口吸附 | 拖动窗口松手时若离某侧屏幕边缘不足 `MARGIN` 或超出屏幕，自动吸附到距离边缘 `MARGIN` 的位置，并从这里开始隐藏 |
| 自动隐藏 | 窗口贴在屏幕左/右边缘且鼠标离开满 2 秒时，向该侧滑出屏幕；停在屏幕中间不隐藏 |
| 边缘唤出 | 鼠标移到停靠侧屏幕边缘、隐藏前纵坐标范围内，窗口滑回隐藏前的原始位置并再保持 2 秒 |
| 多显示器 | 检测到多个显示器时不启用隐藏策略，窗口常驻显示 |

每列滑块上方显示一个透明底色图标——左边灰色喇叭、右边灰色太阳。两个滑块之间以及与窗口左右边缘各留 4px 间距（底部同样 4px），没有分隔线、显示器名称、操作提示等多余元素。窗口不在任务栏显示。若显示器不支持 DDC/CI 亮度调节，右侧滑块和图标**完全不显示**，窗口自动缩窄为单列，并在启动时弹出对话框说明具体原因。

## 三、实现要点

- **音量模块**：通过 COM 调用 Core Audio API —— `IMMDeviceEnumerator::GetDefaultAudioEndpoint` 拿到默认渲染设备，再用 `IAudioEndpointVolume::SetMasterVolumeLevelScalar(0.0~1.0, NULL)` 设置；读取用 `GetMasterVolumeLevelScalar`。纯 C 下用 `pVtbl->Method(p, ...)` 语法调用 COM，不依赖 C++。用 `#define INITGUID` 让 SDK 生成正确的 GUID 定义（仅在 `volume.c` 一个编译单元中）。
- **亮度模块**：用 `EnumDisplayMonitors` 枚举显示器，对每个物理显示器用 `GetMonitorCapabilities` 检查 `MC_CAPS_BRIGHTNESS`，只保留支持亮度调节的显示器；用 `GetMonitorBrightness`（参数顺序为 句柄/最小值/当前值/最大值）读取、`SetMonitorBrightness` 设置。各显示器亮度范围不同，模块把 0~100% 映射到该显示器的 `min ~ max` 区间。
- **滑块方向**：Win32 的**纵向** Trackbar 默认值在顶部、最大值在底部。`main.c` 用 `百分比 = 100 - 滑块位置` 反转，使"滑块在上 = 数值大"。若在你的系统上方向相反，把 `main.c` 中的 `#define INVERT_SLIDER 1` 改为 `0` 即可。
- **滑块通知**：Trackbar 拖动时向父窗口发送 `WM_VSCROLL`（`lParam` 为控件句柄），`main.c` 据此更新数值并调用对应模块设置；已去掉滚轮、右键、双击、工具提示等其余交互。
- **紧凑布局**：用 `AdjustWindowRectEx` 按实际显示的列数反推窗口尺寸，客户区宽度 = 列数 × `COL_W` + (列数+1) × `GAP`（左右边缘及列间各留 `GAP`=4px，底部 `TRACK_BOTTOM`=4px）。窗口处理 `WM_GETMINMAXINFO` 把 `ptMinTrackSize.x/y` 降到 10，覆盖系统默认约 130px 的最小宽度限制，保证按列宽算出的尺寸真正生效。窗口以一个不显示的宿主(owner)窗口为 owner，因此不在任务栏显示，但仍保留标准标题栏与关闭按钮。
- **图标**：`main.c` 顶部的 `g_volAlpha[]` / `g_briAlpha[]` 是从参考图片提取的 alpha 蒙版，音量 17×17、亮度 21×21。`DrawAlphaIcon()` 用固定灰色 `ICON_GRAY` 配合 alpha 生成 32bpp DIB，再用 `AlphaBlend`（`msimg32.lib`）叠加，实现透明底灰色图标。要改图标深浅改 `ICON_GRAY`（0~255），要换图标替换这两个数组即可。
- **故障隔离**：音量与亮度子系统独立初始化。某一项不可用时**隐藏对应滑块**并缩窄窗口，另一项照常工作；亮度不可用还会通过 `bri_fail_reason()` 给出具体原因（未检测到物理显示器 / 不支持 DDC/CI / 读取亮度失败等）并在启动时弹窗；两者都不可用才报错退出。
- **防跳回**：DDC/CI 设置约需 50ms 生效，亮度滑块在设置后 900ms 内由亮度模块判定为"未稳定"并跳过定时回读，避免被旧值拉回；音量同步不受影响。
- **自动隐藏 / 边缘唤出**：150ms 定时器用 `GetCursorPos` 轮询鼠标位置（不依赖窗口鼠标消息，因此窗口移出屏幕后仍能检测）；启动时多于一个显示器时置 `g_autoHide=0`，关闭隐藏/唤出功能。

## 四、编译

### 4.1 MinGW-w64

Windows 上安装 [MSYS2](https://www.msys2.org/) 并确保 `gcc` 在 PATH 中后，直接双击 `build.bat`（或在 MINGW64 终端执行）即可编译出 `volume_brightness_slider.exe`。构建脚本使用 CRLF 换行，兼容 Windows 批处理。

等价的手动命令：

```bash
gcc -std=c99 -Wall -Wextra -O2 -municode -mwindows \
    main.c volume.c brightness.c \
    -o volume_brightness_slider.exe \
    -lole32 -ldxva2 -lcomctl32 -luser32 -lgdi32 -lmsimg32
```

### 4.2 MSVC

```bat
cl /W4 /O2 /DUNICODE /D_UNICODE main.c volume.c brightness.c ^
   /link /SUBSYSTEM:WINDOWS ole32.lib dxva2.lib comctl32.lib user32.lib gdi32.lib msimg32.lib
```

代码已通过 `#pragma comment(lib, ...)` 声明所需库，用 IDE 建空项目把三个 `.c` 都加入编译也可。

## 五、常见问题

- **启动时弹出"亮度调节不可用"对话框、右侧滑块不显示**：这是预期行为，对话框会给出具体原因。若是"显示器不支持 DDC/CI"，请在显示器 OSD 菜单里开启 DDC/CI；可用 NirSoft 的 ControlMyMonitor 先验证硬件是否响应；经 KVM / 某些扩展坞连接时 DDC/CI 常被屏蔽。远程桌面/虚拟显示器环境通常检测不到物理显示器。
- **编译报 `TRACKBAR_CLASS` / `TBS_VERT` 未定义**：确认已包含 `<commctrl.h>` 且链接了 `comctl32.lib`。
- **滑块方向和数值相反**：修改 `main.c` 中的 `INVERT_SLIDER` 宏。
- **窗口被全屏程序盖住**：`WS_EX_TOPMOST` 无法覆盖真正的全屏独占程序，属系统限制。

> ⚠️ 微软文档警告：许多显示器未完整实现 MCCS 标准，向任意显示器发送这些命令可能导致未定义行为。程序已先检查 `MC_CAPS_BRIGHTNESS` 才操作，但仍建议在目标显示器上实测。

## 六、文件

- `volume.c` —— 音量控制模块
- `brightness.c` —— 亮度控制模块
- `main.c` —— 窗口循环与总控逻辑
- `build.bat` —— MinGW-w64 构建脚本

