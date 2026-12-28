# Build real Windows 64-bit PE32+ (.exe) applications using clang + lld-link
CLANG    ?= clang
LLD_LINK ?= lld-link

CFLAGS = -target x86_64-unknown-windows -ffreestanding -fno-stack-protector \
         -fno-stack-check -mno-stack-arg-probe -mno-red-zone -O1 -Wall

CFLAGS32 = -target i386-unknown-windows -ffreestanding -fno-stack-protector \
           -fno-stack-check -mno-stack-arg-probe -O1 -Wall

# Drivers that really run a device (WDM, see Kernel/64bit/source/DriverKit.h)
NIC_DRIVERS = Drivers/pcnet32.sys Drivers/rtl8139.sys Drivers/usbrndis.sys

# Built-in Wi-Fi (RTL8821CE): unchanged Linux sources (Drivers/rtw88), a small layer that replaces the Linux
# functions (Drivers/rtw88/compat) and Drivers/rtwlane.c, which connects them to JG OS. The firmware is inside the .sys
RTW88_SOURCES = $(wildcard Drivers/rtw88/*.c) Drivers/rtw88/compat/jglinux.c Drivers/rtwlane.c
RTW88_OBJECTS = $(RTW88_SOURCES:.c=.obj)
RTW88_CFLAGS  = -target x86_64-w64-windows-gnu -ffreestanding -fno-stack-protector -mno-stack-arg-probe \
                -mno-red-zone -mgeneral-regs-only -mno-ms-bitfields -O2 -Wall -Wno-pointer-sign -Wno-unused-variable \
                -Wno-unused-but-set-variable -Wno-unused-function -Wno-address-of-packed-member \
                -nostdinc -IDrivers -IDrivers/rtw88/compat -include Drivers/rtw88/compat/jglinux.h

# Libraries for 32-bit programs that are files on the disk (source: win32/). Every program finds them in WinApps/SysWOW64
WIN32_DLLS = SysWOW64/d3d9.dll SysWOW64/d3dx9_33.dll SysWOW64/dinput8.dll SysWOW64/avifil32.dll SysWOW64/msvfw32.dll SysWOW64/luaide.dll
WIN32_CFLAGS = $(CFLAGS32) -O2 -msse2 -mfpmath=sse -mstackrealign -fno-builtin -Wno-unused-function
WIN32_LINK = $(LLD_LINK) /machine:x86 /dll /nodefaultlib /safeseh:no /entry:DllMain@12 /noimplib

.PHONY: all clean

# Note: videoplayer.exe is prebuilt with FFmpeg by videoplayer_build.sh
all: hello/hello.exe wincalc/wincalc.exe winpad/winpad.exe winpaint/winpaint.exe winsnake/winsnake.exe starcraft/starcraft.exe retro32/retro32.exe wow32test/wow32test.exe webbrowser/webbrowser.exe devmgr/devmgr.exe display/display.exe explorer/explorer.exe wifimgr/wifimgr.exe wallpaper/wallpaper.exe taskmgr/taskmgr.exe zipmgr/zipmgr.exe imageviewer/imageviewer.exe pdfviewer/pdfviewer.exe jgdoc/jgdoc.exe jgsheet/jgsheet.exe screenshot/screenshot.exe clock/clock.exe jgedit/jgedit.exe hexedit/hexedit.exe musicplayer/musicplayer.exe filediff/filediff.exe launcher/launcher.exe calendar/calendar.exe jgtorrent/jgtorrent.exe selftest/selftest.exe filefind/filefind.exe jgmail/jgmail.exe backup/backup.exe rescue/rescue.exe recorder/recorder.exe calc/calc.exe paint/paint.exe netshare/netshare.exe print/print.exe jgblocks/jgblocks.exe jgrobot/jgrobot.exe jgai/jgai.exe Drivers/igdkmd64.sys Drivers/Netwtw10.sys Drivers/rtwlane.sys Drivers/rtwlanu.sys Drivers/wlan64.sys $(NIC_DRIVERS) $(WIN32_DLLS) d3d9test/d3d9test.exe 

%.lib: %.def
	$(LLD_LINK) /def:$< /machine:x64 /out:$@

%.obj: %.c
	$(CLANG) $(CFLAGS) -c -o $@ $<

hello/hello.exe: hello.obj kernel32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:console /nodefaultlib /entry:mainCRTStartup /out:$@ hello.obj kernel32.lib msvcrt.lib

wincalc/wincalc.exe: wincalc.obj kernel32.lib user32.lib gdi32.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ wincalc.obj kernel32.lib user32.lib gdi32.lib

winpad/winpad.exe: winpad.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ winpad.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib

winpaint/winpaint.exe: winpaint.obj kernel32.lib user32.lib gdi32.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ winpaint.obj kernel32.lib user32.lib gdi32.lib

winsnake/winsnake.exe: winsnake.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib advapi32.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ winsnake.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib advapi32.lib

starcraft/starcraft.exe: starcraft.obj kernel32.lib user32.lib ddraw.lib dsound.lib winmm.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ starcraft.obj kernel32.lib user32.lib ddraw.lib dsound.lib winmm.lib

%_32.lib: %_32.def
	$(LLD_LINK) /def:$< /machine:x86 /out:$@

retro32.obj: retro32.c
	$(CLANG) $(CFLAGS32) -c -o $@ $<

retro32/retro32.exe: retro32.obj kernel32_32.lib user32_32.lib ddraw_32.lib dsound_32.lib winmm_32.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /machine:x86 /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup@0 /out:$@ retro32.obj kernel32_32.lib user32_32.lib ddraw_32.lib dsound_32.lib winmm_32.lib

win32/%.obj: win32/%.c win32/rt32.h
	$(CLANG) $(WIN32_CFLAGS) -c -o $@ $<

win32/d3d9.obj: $(wildcard win32/d3d9*.h)
win32/d3dx9.obj: win32/d3d9_shader.h win32/d3d9_tex.h win32/d3d9_math.h img_decode.h

win32/img_decode.obj: img_decode.c img_decode.h
	$(CLANG) $(WIN32_CFLAGS) -DIMG_OWN_HEAP -c -o $@ $<

win32/avifil32.obj win32/msvfw32.obj win32/luaide.obj: win32/%.obj: win32/stubs.c
	$(CLANG) $(WIN32_CFLAGS) -DDLL_$(shell echo $* | tr a-z A-Z) -c -o $@ $<

SysWOW64/d3d9.dll: win32/d3d9.obj win32/d3d9.def kernel32_32.lib user32_32.lib gdi32_32.lib ddraw_32.lib
	@mkdir -p SysWOW64
	$(WIN32_LINK) /def:win32/d3d9.def /out:$@ win32/d3d9.obj kernel32_32.lib user32_32.lib gdi32_32.lib ddraw_32.lib

SysWOW64/d3dx9_33.dll: win32/d3dx9.obj win32/img_decode.obj win32/d3dx9_33.def kernel32_32.lib
	@mkdir -p SysWOW64
	$(WIN32_LINK) /def:win32/d3dx9_33.def /out:$@ win32/d3dx9.obj win32/img_decode.obj kernel32_32.lib

SysWOW64/dinput8.dll: win32/dinput8.obj win32/dinput8.def kernel32_32.lib user32_32.lib
	@mkdir -p SysWOW64
	$(WIN32_LINK) /def:win32/dinput8.def /out:$@ win32/dinput8.obj kernel32_32.lib user32_32.lib

SysWOW64/avifil32.dll SysWOW64/msvfw32.dll SysWOW64/luaide.dll: SysWOW64/%.dll: win32/%.obj win32/%.def
	@mkdir -p SysWOW64
	$(WIN32_LINK) /def:win32/$*.def /out:$@ win32/$*.obj

# Test picture of Direct3D 9: fixed pipeline and shaders
win32/d3d9test.obj: win32/d3d9test.c win32/d3d9scenes.h win32/rt32.h win32/d3d9_math.h
	$(CLANG) $(WIN32_CFLAGS) -c -o $@ $<

d3d9test/d3d9test.exe: win32/d3d9test.obj SysWOW64/d3d9.dll SysWOW64/dinput8.dll kernel32_32.lib user32_32.lib gdi32_32.lib
	@mkdir -p d3d9test
	$(LLD_LINK) /machine:x86 /subsystem:windows /nodefaultlib /safeseh:no /entry:WinMainCRTStartup@0 /out:$@ win32/d3d9test.obj kernel32_32.lib user32_32.lib

# Checks of the 32-bit support: an exe without relocations at 0x400000 and a DLL imported by number
wow32test.obj: wow32test.c
	$(CLANG) $(CFLAGS32) -fno-builtin -c -o $@ $<

wow32dll.obj: wow32dll.c
	$(CLANG) $(CFLAGS32) -c -o $@ $<

wow32test/wow32dll.dll: wow32dll.obj wow32dll.def kernel32_32.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /machine:x86 /dll /nodefaultlib /entry:DllMain@12 /def:wow32dll.def /out:$@ /noimplib wow32dll.obj kernel32_32.lib

WOW32_LIBS = wow32dll_32.lib kernel32_32.lib user32_32.lib gdi32_32.lib advapi32_32.lib ddraw_32.lib dsound_32.lib winmm_32.lib
wow32test/wow32test.exe: wow32test.obj wow32test/wow32dll.dll $(WOW32_LIBS)
	$(LLD_LINK) /machine:x86 /subsystem:windows /nodefaultlib /safeseh:no /fixed /base:0x400000 /entry:WinMainCRTStartup@0 /out:$@ wow32test.obj $(WOW32_LIBS)

VIDEO_CODEC_SOURCES = $(wildcard VideoCodecs/*.c VideoCodecs/h264bsd/*.c VideoCodecs/helix/*.c)
VIDEO_CODEC_OBJECTS = $(VIDEO_CODEC_SOURCES:.c=.obj)
BROWSER_HELIX_SOURCES = $(wildcard VideoCodecs/helix/*.c)
BROWSER_HELIX_OBJECTS = $(BROWSER_HELIX_SOURCES:.c=.obj)
EDGE264_OBJ = VideoCodecs/edge264/edge264.obj
EDGE264_FLAGS = -std=gnu11 -O2 -msse2 -flax-vector-conversions -Wno-override-init -Wno-unused-function \
                -IVideoCodecs/edge264/compat -IVideoCodecs/edge264 \
                -DCOMMIT_ID='"jgos"' -DTARGET_TRIPLE='"x86_64-win"' -DTARGET_CPU='"x86-64"' \
                -DVARIANTS='""' -DCFLAGS='""'
VIDEO_FLAGS = -IVideoCodecs/compat -IVideoCodecs/edge264/compat -DUSE_DEFAULT_STDLIB -DJG_VIDEO_X64 -fno-builtin -ffunction-sections -fdata-sections

$(EDGE264_OBJ): VideoCodecs/edge264/src/edge264.c VideoCodecs/edge264/edge264.h VideoCodecs/edge264/compat/pthread.h
	$(CLANG) -target x86_64-unknown-windows -ffreestanding -fno-stack-protector -fno-stack-check -mno-stack-arg-probe -mno-red-zone -fno-builtin $(EDGE264_FLAGS) -c -o $@ $<

$(VIDEO_CODEC_OBJECTS): %.obj: %.c
	$(CLANG) $(CFLAGS) $(VIDEO_FLAGS) -c -o $@ $<

videoplayer.obj: videoplayer.c
	$(CLANG) $(CFLAGS) $(VIDEO_FLAGS) -c -o $@ $<

videoplayer/videoplayer.exe: videoplayer.obj $(VIDEO_CODEC_OBJECTS) kernel32.lib user32.lib ddraw.lib winmm.lib comdlg32.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

ws2_32.lib: ws2_32.def
	$(LLD_LINK) /def:$< /machine:x64 /out:$@

web_video.obj: web_video.c web_video.h
	$(CLANG) $(CFLAGS) -O2 -msse2 $(VIDEO_FLAGS) -c -o $@ $<

tls_client.obj: tls_client.c tls_client.h tls_cert.h tls_roots.h
	$(CLANG) $(CFLAGS) -O2 -msse2 -c -o $@ $<

img_decode.obj: img_decode.c img_decode.h
	$(CLANG) $(CFLAGS) -O2 -msse2 -c -o $@ $<

QJS_FLAGS = -target x86_64-unknown-windows -ffreestanding -fno-stack-protector -fno-stack-check -mno-stack-arg-probe -mno-red-zone -fno-builtin -O2 -IQuickJS/compat -IQuickJS/src -D_GNU_SOURCE -DCONFIG_VERSION='"2025"' -w
QJS_OBJS  = QuickJS/qjs_compat.obj QuickJS/cutils.obj QuickJS/dtoa.obj QuickJS/libregexp.obj QuickJS/libunicode.obj QuickJS/quickjs.obj js_quickjs.obj

QuickJS/qjs_compat.obj: QuickJS/qjs_compat.c
	$(CLANG) $(QJS_FLAGS) -c -o $@ $<

QuickJS/cutils.obj: QuickJS/src/cutils.c
	$(CLANG) $(QJS_FLAGS) -c -o $@ $<

QuickJS/dtoa.obj: QuickJS/src/dtoa.c
	$(CLANG) $(QJS_FLAGS) -c -o $@ $<

QuickJS/libregexp.obj: QuickJS/src/libregexp.c
	$(CLANG) $(QJS_FLAGS) -c -o $@ $<

QuickJS/libunicode.obj: QuickJS/src/libunicode.c
	$(CLANG) $(QJS_FLAGS) -c -o $@ $<

QuickJS/quickjs.obj: QuickJS/src/quickjs.c
	$(CLANG) $(QJS_FLAGS) -c -o $@ $<

web_html5.obj: web_html5.c web_html5.h
	$(CLANG) $(CFLAGS) -IQuickJS/compat -O2 -msse2 -c -o $@ $<

js_quickjs.obj: js_quickjs.c js_dom.h js_engine.h web_html5.h img_decode.h utf8_euckr.h QuickJS/src/quickjs.h
	$(CLANG) $(CFLAGS) -IQuickJS/compat -IQuickJS/src -c -o $@ $<

yt_decipher.obj: yt_decipher.c yt_decipher.h js_engine.h
	$(CLANG) $(CFLAGS) -IQuickJS/compat -IQuickJS/src -c -o $@ $<

js_engine.obj: js_engine.c js_engine.h
	$(CLANG) $(CFLAGS) -c -o $@ $<

web_auth.obj: web_auth.c web_auth.h
	$(CLANG) $(CFLAGS) -c -o $@ $<

BROTLI_OBJS = Brotli/common/constants.obj Brotli/common/context.obj Brotli/common/dictionary.obj Brotli/common/platform.obj Brotli/common/shared_dictionary.obj Brotli/common/transform.obj \
              Brotli/dec/bit_reader.obj Brotli/dec/decode.obj Brotli/dec/huffman.obj Brotli/dec/prefix.obj Brotli/dec/state.obj Brotli/dec/static_init.obj

$(BROTLI_OBJS): %.obj: %.c
	$(CLANG) $(QJS_FLAGS) -IBrotli/include -c -o $@ $<

# WebP pictures: the decoder of libwebp 1.3.1 (unchanged)
WEBP_OBJS = web_webp.obj WebP/src/dec/alpha_dec.obj WebP/src/dec/buffer_dec.obj WebP/src/dec/frame_dec.obj WebP/src/dec/io_dec.obj WebP/src/dec/quant_dec.obj WebP/src/dec/tree_dec.obj WebP/src/dec/vp8_dec.obj WebP/src/dec/vp8l_dec.obj WebP/src/dec/webp_dec.obj \
            WebP/src/dsp/alpha_processing.obj WebP/src/dsp/alpha_processing_sse2.obj WebP/src/dsp/cpu.obj WebP/src/dsp/dec.obj WebP/src/dsp/dec_clip_tables.obj WebP/src/dsp/dec_sse2.obj WebP/src/dsp/filters.obj WebP/src/dsp/filters_sse2.obj \
            WebP/src/dsp/lossless.obj WebP/src/dsp/lossless_sse2.obj WebP/src/dsp/rescaler.obj WebP/src/dsp/rescaler_sse2.obj WebP/src/dsp/upsampling.obj WebP/src/dsp/upsampling_sse2.obj WebP/src/dsp/yuv.obj WebP/src/dsp/yuv_sse2.obj \
            WebP/src/utils/bit_reader_utils.obj WebP/src/utils/color_cache_utils.obj WebP/src/utils/filters_utils.obj WebP/src/utils/huffman_utils.obj WebP/src/utils/quant_levels_dec_utils.obj WebP/src/utils/random_utils.obj WebP/src/utils/rescaler_utils.obj WebP/src/utils/thread_utils.obj WebP/src/utils/utils.obj WebP/src/utils/palette.obj

$(WEBP_OBJS): %.obj: %.c
	$(CLANG) $(QJS_FLAGS) -target x86_64-w64-windows-gnu -msse2 -include stdint.h -I. -IWebP -c -o $@ $<

web_webp.obj: img_decode.h

web_font.obj: web_font.c web_font.h img_decode.h
	$(CLANG) $(CFLAGS) -IQuickJS/compat -IBrotli/include -O2 -msse2 -c -o $@ $<

web_layout.obj: web_layout.c web_layout.h web_entities.h web_layout_text.h web_font.h web_layout_css.h web_layout_box.h web_layout_svg.h web_layout_canvas.h web_layout_fx.h web_layout_paint.h web_layout_edit.h web_layout_dom.h web_html5.h utf8_euckr.h web_ksx_sym.h
	$(CLANG) $(CFLAGS) -O2 -msse2 -c -o $@ $<

webbrowser.obj: webbrowser.c web_drive.h web_gmail.h web_drive_app.h web_net.h web_store.h web_view.h web_youtube.h web_yt_page.h web_layout.h browser_core.h browser_modern.h modern_pages.h webtoon_portal.h naver_portal.h tls_client.h img_decode.h js_engine.h yt_decipher.h web_video.h web_auth.h web_html5.h utf8_euckr.h
	$(CLANG) $(CFLAGS) -IQuickJS/compat -IBrotli/include -O2 -msse2 -c -o $@ $<

webbrowser/webbrowser.exe: webbrowser.obj web_layout.obj web_font.obj $(BROTLI_OBJS) web_html5.obj tls_client.obj img_decode.obj $(WEBP_OBJS) $(QJS_OBJS) yt_decipher.obj web_video.obj web_auth.obj $(EDGE264_OBJ) $(BROWSER_HELIX_OBJECTS) kernel32.lib user32.lib gdi32.lib comdlg32.lib ws2_32.lib winmm.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /stack:8388608 /out:$@ $^

devmgr/devmgr.exe: devmgr.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ devmgr.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib

display/display.exe: display.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ display.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib

explorer.obj: explorer.c utf8_euckr.h
explorer/explorer.exe: explorer.obj kernel32.lib user32.lib gdi32.lib shell32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /out:$@ explorer.obj kernel32.lib user32.lib gdi32.lib shell32.lib msvcrt.lib

rtw8822b_drv.obj: rtw8822b_drv.c rtw8822b_drv.h rtw8822b_tables.h
	$(CLANG) $(CFLAGS) -O2 -c -o $@ $<

wifi_wpa2.obj: wifi_wpa2.c wifi_wpa2.h rtw8822b_drv.h
	$(CLANG) $(CFLAGS) -O2 -c -o $@ $<

wifimgr.obj: wifimgr.c wifi_wpa2.h rtw8822b_drv.h

wifimgr/wifimgr.exe: wifimgr.obj rtw8822b_drv.obj wifi_wpa2.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

wallpaper/wallpaper.exe: wallpaper.obj img_decode.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib winmm.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

taskmgr/taskmgr.exe: taskmgr.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

zipmgr.obj: zipmgr.c img_decode.h
zipmgr/zipmgr.exe: zipmgr.obj img_decode.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

imageviewer.obj: imageviewer.c img_decode.h
imageviewer/imageviewer.exe: imageviewer.obj img_decode.obj $(WEBP_OBJS) kernel32.lib user32.lib gdi32.lib comdlg32.lib shell32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

pdfviewer.obj: pdfviewer.c img_decode.h
pdfviewer/pdfviewer.exe: pdfviewer.obj img_decode.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib shell32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

jgdoc.obj: office.c img_decode.h utf8_euckr.h
	$(CLANG) $(CFLAGS) -c -o $@ $<

jgsheet.obj: office.c img_decode.h utf8_euckr.h
	$(CLANG) $(CFLAGS) -DSHEET_APP -c -o $@ $<

jgdoc/jgdoc.exe: jgdoc.obj img_decode.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

jgsheet/jgsheet.exe: jgsheet.obj img_decode.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

screenshot/screenshot.exe: screenshot.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib shell32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

clock.obj hexedit.obj filediff.obj: jgapp.h
jgedit.obj: jgapp.h utf8_euckr.h
musicplayer.obj: musicplayer.c jgapp.h VideoCodecs/helix/aacdec.h
	$(CLANG) $(CFLAGS) $(VIDEO_FLAGS) -c -o $@ $<

clock/clock.exe: clock.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib winmm.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

jgedit/jgedit.exe: jgedit.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib shell32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

hexedit/hexedit.exe: hexedit.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

musicplayer/musicplayer.exe: musicplayer.obj $(BROWSER_HELIX_OBJECTS) kernel32.lib user32.lib gdi32.lib comdlg32.lib winmm.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

filediff/filediff.exe: filediff.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

launcher.obj: launcher.c app_names.h

launcher/launcher.exe: launcher.obj kernel32.lib user32.lib gdi32.lib shell32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

Drivers/%.obj: Drivers/%.c
	$(CLANG) $(CFLAGS) -c -o $@ $<

Drivers/%.sys: Drivers/%.obj
	$(LLD_LINK) /subsystem:native /driver /nodefaultlib /entry:DriverEntry /out:$@ $<

$(NIC_DRIVERS:.sys=.obj): Drivers/jgnic.h ../Kernel/64bit/source/DriverKit.h
$(NIC_DRIVERS): Drivers/%.sys: Drivers/%.obj ntoskrnl.lib jgos.lib
	$(LLD_LINK) /subsystem:native /driver /nodefaultlib /entry:DriverEntry /out:$@ $^

$(RTW88_OBJECTS): %.obj: %.c $(wildcard Drivers/rtw88/*.h Drivers/rtw88/compat/*.h) ../Kernel/64bit/source/DriverKit.h
	$(CLANG) $(RTW88_CFLAGS) -c -o $@ $<
Drivers/rtwlane.obj: Drivers/rtw88/rtw8821c_fw.bin
Drivers/rtwlane.sys: $(RTW88_OBJECTS) ntoskrnl.lib jgos.lib
	$(LLD_LINK) /subsystem:native /driver /nodefaultlib /entry:DriverEntry /opt:ref /out:$@ $^

clean:
	rm -f *.obj *.lib *.exp *.exe */*.exe win32/*.obj $(WIN32_DLLS) $(VIDEO_CODEC_OBJECTS) $(RTW88_OBJECTS)

selftest.obj: jgapp.h jgnet.h jgwlan.h tls_client.h
selftest/selftest.exe: selftest.obj tls_client.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib winmm.lib ws2_32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

filefind.obj: jgapp.h jgfield.h utf8_euckr.h
filefind/filefind.exe: filefind.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

jgmail.obj: jgapp.h jgfield.h jgtext.h jgnet.h utf8_euckr.h tls_client.h mail_core.h mail_proto.h
jgmail/jgmail.exe: jgmail.obj tls_client.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib shell32.lib ws2_32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

# The AI assistant. The compiler that it uses (tcc/) is prebuilt by tcc_build.sh
jgai.obj: jgapp.h jgfield.h jgtext.h jgnet.h utf8_euckr.h tls_client.h ai_json.h ai_api.h ai_tools.h
jgai/jgai.exe: jgai.obj tls_client.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib shell32.lib ws2_32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

print.obj: print.c print_core.h jgapp.h jgfield.h jgnet.h utf8_euckr.h tls_client.h web_font.h img_decode.h
	$(CLANG) $(CFLAGS) -O2 -msse2 -c -o $@ $<
print/print.exe: print.obj web_font.obj img_decode.obj tls_client.obj $(BROTLI_OBJS) $(WEBP_OBJS) kernel32.lib user32.lib gdi32.lib comdlg32.lib ws2_32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

jgedit.obj imageviewer.obj pdfviewer.obj explorer.obj: run_print.h

netshare.obj: jgapp.h jgfield.h utf8_euckr.h
netshare/netshare.exe: netshare.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib shell32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

backup.obj: jgapp.h jgfield.h jgcopy.h utf8_euckr.h
rescue.obj: jgapp.h jgcopy.h utf8_euckr.h
backup/backup.exe: backup.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

recorder.obj: jgapp.h
recorder/recorder.exe: recorder.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib winmm.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

rescue/rescue.exe: rescue.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

calc.obj: jgapp.h jgfield.h utf8_euckr.h textmask.h calc_math.h
calc/calc.exe: calc.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

paint.obj: jgapp.h jgfield.h utf8_euckr.h textmask.h z_deflate.h img_decode.h
paint/paint.exe: paint.obj img_decode.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

jgtorrent.obj: jgtorrent.c jgapp.h utf8_euckr.h torrent_core.h torrent_engine.h torrent_net.h tls_client.h torrent_mse.h torrent_nat.h
jgtorrent/jgtorrent.exe: jgtorrent.obj tls_client.obj kernel32.lib user32.lib gdi32.lib comdlg32.lib ws2_32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

calendar.obj: calendar.c utf8_euckr.h
calendar/calendar.exe: calendar.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

jgblocks.obj: jgblocks.c jg_game.h
	$(CLANG) $(CFLAGS) -O2 -c -o $@ $<

jgblocks/jgblocks.exe: jgblocks.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^

jgrobot.obj: jgrobot.c jg_game.h
	$(CLANG) $(CFLAGS) -O2 -c -o $@ $<

jgrobot/jgrobot.exe: jgrobot.obj kernel32.lib user32.lib gdi32.lib msvcrt.lib
	@mkdir -p $(dir $@)
	$(LLD_LINK) /subsystem:windows /nodefaultlib /entry:WinMainCRTStartup /opt:ref /out:$@ $^
