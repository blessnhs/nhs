#!/bin/bash
# Builds videoplayer/videoplayer.exe from videoplayer_ff.cpp and videoplayer_crt.c (Ubuntu or WSL).
#
#   sudo apt-get install -y g++-mingw-w64-x86-64-win32 libz-mingw-w64-dev nasm make git
#   bash videoplayer_build.sh [work folder]
#
# The first run downloads FFmpeg 7.1 (LGPL parts only) and builds it, which takes several minutes. The work
# folder, ~/jgos_videoplayer by default, keeps the result for the next runs. It must not be on /mnt/c.
set -e
APPS=$(cd "$(dirname "$0")" && pwd)
WORK=${1:-$HOME/jgos_videoplayer}
FF=$WORK/FFmpeg
LIB=$WORK/build
T=x86_64-w64-mingw32
mkdir -p "$LIB"

if [ ! -f "$LIB/libs.ok" ]; then
    [ -d "$FF" ] || git clone --depth 1 -b release/7.1 https://github.com/FFmpeg/FFmpeg.git "$FF"
    cd "$LIB"
    "$FF/configure" --arch=x86_64 --target-os=mingw32 --cross-prefix=$T- --cc=$T-gcc-win32 --cxx=$T-g++-win32 \
        --enable-static --disable-shared --disable-everything --disable-programs --disable-doc --disable-network \
        --disable-autodetect --disable-debug --disable-avdevice --disable-avfilter --disable-postproc \
        --enable-zlib --enable-w32threads --enable-swscale --enable-swresample \
        --enable-demuxer=mov,matroska,avi,flv,live_flv,mp3,aac,ac3,eac3,wav,h264,hevc \
        --enable-decoder=h264,flv,h263,h263p,h263i,hevc,mjpeg,mpeg4,aac,aac_latm,ac3,eac3,mp1,mp2,mp3,mp3float \
        --enable-decoder=pcm_f32le,pcm_s16be,pcm_s16le,pcm_s24le,pcm_s32le,pcm_u8,ass,srt,subrip \
        --enable-parser=h264,hevc,h263,mjpeg,mpeg4video,aac,aac_latm,ac3,mpegaudio
    make -j"$(nproc)"
    touch libs.ok
fi

cd "$WORK"
$T-gcc-win32 -O2 -Wall -fno-builtin -fno-tree-loop-distribute-patterns -c "$APPS/videoplayer_crt.c" -o crt.o
$T-g++-win32 -O2 -std=c++17 -Wall -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -I"$FF" -I"$LIB" \
    -c "$APPS/videoplayer_ff.cpp" -o player.o
$T-g++-win32 -static -nostdlib -mwindows -s -e WinMainCRTStartup -Wl,--gc-sections -o videoplayer.exe player.o crt.o \
    -Wl,--start-group "$LIB"/libavformat/libavformat.a "$LIB"/libavcodec/libavcodec.a "$LIB"/libswscale/libswscale.a \
    "$LIB"/libswresample/libswresample.a "$LIB"/libavutil/libavutil.a \
    -lz -lstdc++ -lgcc -lgcc_eh -lmingwex -lmingw32 -Wl,--end-group -lwinmm -lgdi32 -luser32 -lbcrypt -lkernel32

# JG OS has only these DLLs for the player: any other one would keep it from starting
OTHER=$($T-objdump -p videoplayer.exe | sed -n 's/.*DLL Name: //p' | grep -viE '^(kernel32|user32|gdi32|winmm|bcrypt)\.dll$' || true)
[ -z "$OTHER" ] || { echo "videoplayer.exe needs a DLL that JG OS does not have: $OTHER"; exit 1; }
cp videoplayer.exe "$APPS/videoplayer/videoplayer.exe"
echo "Built $APPS/videoplayer/videoplayer.exe"
