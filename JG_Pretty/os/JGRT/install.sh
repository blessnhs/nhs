#!/bin/sh
# Line ends must stay LF (.gitattributes).
# Copies HUB.exe, Front.exe and the DLLs they need into one folder that JG OS can start them from.
#   sh install.sh <folder> [HUB_IP]        for example: sh install.sh /mnt/usb/WinApps/HUB
# The .ini files get smaller MAXUSER values: every user slot takes about 1.6 MB and JG OS can give out less than 3 GB.
[ -n "$1" ] || { echo "usage: sh install.sh <folder> [HUB_IP]"; exit 1; }
here=$(cd "$(dirname "$0")" && pwd); from="$here/../../../HUB/bin/release"; to=$1; ip=${2:-127.0.0.1}
[ -f "$from/HUB.exe" ] && [ -f "$here/../WinApps/jgrt.dll" ] || exit 1
mkdir -p "$to" || exit 1
for f in HUB.exe Front.exe boost_iostreams-vc142-mt-x64-1_73.dll bson-1.0.dll bsoncxx.dll bz2.dll cpprest_2_10.dll \
         libprotobuf.dll lzma.dll mongoc-1.0.dll mongocxx.dll zlib1.dll zstd.dll; do cp "$from/$f" "$to/" || exit 1; done
cp "$here/../WinApps/jgrt.dll" "$to/" || exit 1
sed 's/^MAXUSER *=.*/MAXUSER = 60/' "$from/Hub.ini" > "$to/Hub.ini"
sed -e 's/^MAXUSER *=.*/MAXUSER = 100/' -e "s/^HUB_IP *=.*/HUB_IP = \"$ip\"/" "$from/Front.ini" > "$to/Front.ini"
