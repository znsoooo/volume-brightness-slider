# 使用 MinGW-w64 编译（Windows 上原生 MinGW 或 Linux 交叉编译均可）
CC      ?= gcc
CFLAGS  ?= -std=c99 -Wall -Wextra -O2 -municode
LDFLAGS ?= -mwindows

.PHONY: all clean volume brightness

all: volume_slider.exe brightness_slider.exe

# 音量滑块（Core Audio API）
volume_slider.exe: volume_slider.c
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS) -lole32 -lcomctl32 -luser32 -lgdi32

# 亮度滑块（Monitor Configuration API / DDC/CI）
brightness_slider.exe: brightness_slider.c
	$(CC) $(CFLAGS) $< -o $@ $(LDFLAGS) -ldxva2 -lcomctl32 -luser32 -lgdi32

volume: volume_slider.exe
brightness: brightness_slider.exe

clean:
	rm -f volume_slider.exe brightness_slider.exe
