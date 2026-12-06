# Windows 音量/亮度调节滑块

纯 C 编写的 Windows 小程序：在屏幕**右下角**显示一个**始终置顶**的小窗口，窗口内是一个**纵向滑动条**，拖动即可调节系统音量或显示器亮度。

| 程序 | 源码 | 可执行文件 | 底层 API |
| --- | --- | --- | --- |
| 音量滑块 | `volume_slider.c` | `volume_slider.exe` | Core Audio API（ole32） |
| 亮度滑块 | `brightness_slider.c` | `brightness_slider.exe` | Monitor Configuration API / DDC/CI（dxva2） |

两个窗口都使用 `WS_EX_TOPMOST` 置顶、`WS_EX_TOOLWINDOW` 隐藏任务栏图标，并定位到工作区右下角（避开任务栏）。

## 一、音量滑块

拖动滑块把系统音量在 **0 ~ 100** 之间调节。

| 操作 | 效果 |
| --- | --- |
| 拖动纵向滑块 | 实时调节系统音量（0~100） |
| 鼠标滚轮 | 每次 ±5 调节音量 |
| 右键点击窗口 | 静音 / 取消静音 |
| 双击窗口 或 点击关闭按钮 | 退出程序 |
| 在系统别处改变音量 | 滑块自动同步（400ms 轮询） |

**实现要点**：通过 COM 调用 Core Audio API —— `IMMDeviceEnumerator::GetDefaultAudioEndpoint`
拿到默认渲染设备，再用 `IAudioEndpointVolume::SetMasterVolumeLevelScalar(0.0~1.0, NULL)`
设置音量；读取用 `GetMasterVolumeLevelScalar`。纯 C 下用 `pVtbl->Method(p, ...)` 语法调用 COM，不依赖 C++。

## 二、亮度滑块

拖动滑块把显示器亮度在 **0% ~ 100%** 之间调节（通过 DDC/CI 发给显示器，属硬件级调节）。

| 操作 | 效果 |
| --- | --- |
| 拖动纵向滑块 | 实时调节亮度（0%~100%） |
| 鼠标滚轮 | 每次 ±5 调节 |
| 右键点击窗口 | 在多个支持亮度的显示器间切换（标题栏显示当前显示器） |
| 双击窗口 或 点击关闭按钮 | 退出程序 |
| 在别处改变亮度 | 滑块自动同步（150ms 轮询，设置后 900ms 内跳过回读防跳回） |

**实现要点**：

- 用 `EnumDisplayMonitors` 枚举显示器，对每个物理显示器用 `GetMonitorCapabilities`
  检查 `MC_CAPS_BRIGHTNESS` 能力标志，只保留支持亮度调节的显示器。
- 用 `GetMonitorBrightness`（参数顺序为 句柄/最小值/当前值/最大值）读取亮度，
  `SetMonitorBrightness` 设置。注意**各显示器的亮度范围不同**（由 min/max 给出），
  程序把 0~100% 映射到该显示器的 `min ~ max` 区间。
- DDC/CI 设置约需 50ms 生效，故设置后 900ms 内跳过定时回读，避免滑块跳回。

**前提条件**：显示器必须支持 DDC/CI 且已在 OSD 菜单中开启。可用 NirSoft 的
ControlMyMonitor 先验证——如果它能调，本程序就能调。若启动时提示"未找到支持亮度调节的显示器"，
说明没有显示器报告 `MC_CAPS_BRIGHTNESS` 能力。

> ⚠️ 微软文档明确警告：许多显示器未完整实现 MCCS 标准，向任意显示器发送这些命令
> 可能导致未定义行为。程序已先检查 `MC_CAPS_BRIGHTNESS` 才操作，但仍建议在目标显示器上实测。

## 三、通用实现细节

- **滑块方向**：Win32 的**纵向** Trackbar 默认值在顶部、最大值在底部。
  两个程序都用 `百分比 = 100 - 滑块位置` 做反转，使"滑块在上 = 数值大"。
  若在你的系统上方向相反，把源码中的 `#define INVERT_SLIDER 1` 改为 `0` 即可。
- **滑块通知**：Trackbar 拖动时向父窗口发送 `WM_VSCROLL`，`lParam` 为控件句柄，
  用 `TBM_GETPOS` 读取当前位置；工具提示经 `WM_NOTIFY / TTN_GETDISPINFO` 自定义为反转后的真实数值。

## 四、编译

### 4.1 MinGW-w64

Windows 上安装 [MSYS2](https://www.msys2.org/) 后，在 MINGW64 终端执行，或直接用 Makefile：

```bash
make                                   # 两个程序都编译
make CC=x86_64-w64-mingw32-gcc         # Linux 交叉编译
```

等价的手动命令：

```bash
gcc -std=c99 -Wall -Wextra -O2 -municode -mwindows volume_slider.c -o volume_slider.exe \
    -lole32 -lcomctl32 -luser32 -lgdi32
gcc -std=c99 -Wall -Wextra -O2 -municode -mwindows brightness_slider.c -o brightness_slider.exe \
    -ldxva2 -lcomctl32 -luser32 -lgdi32
```

### 4.2 MSVC

```bat
cl /W4 /O2 /DUNICODE /D_UNICODE volume_slider.c ^
   /link /SUBSYSTEM:WINDOWS ole32.lib comctl32.lib user32.lib gdi32.lib
cl /W4 /O2 /DUNICODE /D_UNICODE brightness_slider.c ^
   /link /SUBSYSTEM:WINDOWS dxva2.lib comctl32.lib user32.lib gdi32.lib
```

代码已通过 `#pragma comment(lib, ...)` 声明所需库，用 IDE 建空项目直接编译也可。

## 五、常见问题

- **亮度程序报"未找到支持亮度调节的显示器"**：在显示器 OSD 菜单里确认 DDC/CI 已开启；
  用 ControlMyMonitor 验证硬件是否响应；经 KVM / 某些扩展坞连接时 DDC/CI 常被屏蔽。
- **编译报 `TRACKBAR_CLASS` / `TBS_VERT` 未定义**：确认已包含 `<commctrl.h>` 且链接了 `comctl32.lib`。
- **滑块方向和数值相反**：修改对应源码中的 `INVERT_SLIDER` 宏。
- **窗口被全屏程序盖住**：`WS_EX_TOPMOST` 无法覆盖真正的全屏独占程序，属系统限制。

## 六、文件

- `volume_slider.c` / `brightness_slider.c` —— 各自全部源码（单文件，无第三方依赖）
- `Makefile` —— MinGW-w64 构建脚本

