# Build real Windows 64-bit PE32+ (.exe) applications using clang + lld-link
CLANG    ?= clang
LLD_LINK ?= lld-link

CFLAGS = -target x86_64-unknown-windows -ffreestanding -fno-stack-protector \
         -fno-stack-check -mno-stack-arg-probe -mno-red-zone -O1 -Wall

CFLAGS32 = -target i386-unknown-windows -ffreestanding -fno-stack-protector \
           -fno-stack-check -mno-stack-arg-probe -O1 -Wall

.PHONY: all clean

all: hello.exe wincalc.exe winpad.exe winpaint.exe winsnake.exe starcraft.exe retro32.exe videoplayer.exe webbrowser.exe

%.lib: %.def
	$(LLD_LINK) /def:$< /machine:x64 /out:$@

%.obj: %.c
	$(CLANG) $(CFLAGS) -c -o $@ $<

hello.exe: hello.obj kernel32.lib msvcrt.lib
	$(LLD_LINK) /subsystem:console /nodefaultlib /entry:mainCRTStartup /out:$@ hello.obj kernel32.lib msvcrt.lib

wincalc.exe: wincalc.obj kernel32.lib user32.lib gdi32.lib
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ wincalc.obj kernel32.lib user32.lib gdi32.lib

winpad.exe: winpad.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ winpad.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib

winpaint.exe: winpaint.obj kernel32.lib user32.lib gdi32.lib
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ winpaint.obj kernel32.lib user32.lib gdi32.lib

winsnake.exe: winsnake.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib advapi32.lib
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ winsnake.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib advapi32.lib

starcraft.exe: starcraft.obj kernel32.lib user32.lib ddraw.lib dsound.lib winmm.lib
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ starcraft.obj kernel32.lib user32.lib ddraw.lib dsound.lib winmm.lib

%_32.lib: %_32.def
	$(LLD_LINK) /def:$< /machine:x86 /out:$@

retro32.obj: retro32.c
	$(CLANG) $(CFLAGS32) -c -o $@ $<

retro32.exe: retro32.obj kernel32_32.lib user32_32.lib ddraw_32.lib dsound_32.lib winmm_32.lib
	$(LLD_LINK) /machine:x86 /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup@0 /out:$@ retro32.obj kernel32_32.lib user32_32.lib ddraw_32.lib dsound_32.lib winmm_32.lib

VIDEO_CODEC_SOURCES = $(wildcard VideoCodecs/*.c VideoCodecs/h264bsd/*.c VideoCodecs/helix/*.c)
VIDEO_CODEC_OBJECTS = $(VIDEO_CODEC_SOURCES:.c=.obj)
VIDEO_FLAGS = -IVideoCodecs/compat -DUSE_DEFAULT_STDLIB -DJG_VIDEO_X64 -fno-builtin -ffunction-sections -fdata-sections

$(VIDEO_CODEC_OBJECTS): %.obj: %.c
	$(CLANG) $(CFLAGS) $(VIDEO_FLAGS) -c -o $@ $<

videoplayer.obj: videoplayer.c
	$(CLANG) $(CFLAGS) $(VIDEO_FLAGS) -c -o $@ $<

videoplayer.exe: videoplayer.obj $(VIDEO_CODEC_OBJECTS) kernel32.lib user32.lib ddraw.lib winmm.lib comdlg32.lib
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

ws2_32.lib: ws2_32.def
	$(LLD_LINK) /def:$< /machine:x64 /out:$@

webbrowser.exe: webbrowser.obj tls_client.obj img_decode.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib ws2_32.lib msvcrt.lib
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ webbrowser.obj tls_client.obj img_decode.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib ws2_32.lib msvcrt.lib

clean:
	rm -f *.obj *.lib *.exp *.exe $(VIDEO_CODEC_OBJECTS)
