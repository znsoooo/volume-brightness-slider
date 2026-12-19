@echo off
set target=volume_brightness_slider.exe
gcc *.c -O2 -s -o %target% -municode -mwindows -lole32 -ldxva2 -lcomctl32 -luser32 -lgdi32 -lmsimg32
upx %target%
%target%
