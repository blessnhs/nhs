#!/usr/bin/env bash
# JG_Pretty OS - Ubuntu / WSL2 UEFI Build Environment Setup Script
set -e

echo "============================================================"
echo "  JG_Pretty OS - Ubuntu UEFI Build Environment Setup"
echo "============================================================"

echo "[1/3] Updating apt package index..."
sudo apt-get update

echo "[2/3] Installing toolchain, image tools, and QEMU/OVMF..."
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y \
    gcc \
    clang \
    lld \
    nasm \
    make \
    python3 \
    dosfstools \
    mtools \
    gdisk \
    ntfs-3g \
    exfatprogs \
    qemu-system-x86 \
    ovmf

echo "[3/3] Verifying installed tools..."
MISSING=0
for tool in gcc clang lld-link nasm make python3 mkfs.vfat mmd mcopy qemu-system-x86_64; do
    if command -v "$tool" >/dev/null 2>&1; then
        printf "  [OK]   %-20s -> %s\n" "$tool" "$(command -v "$tool")"
    else
        printf "  [FAIL] %-20s -> NOT FOUND\n" "$tool"
        MISSING=1
    fi
done

OVMF_FOUND=$(ls /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/ovmf/OVMF.fd 2>/dev/null | head -n1 || true)
if [ -n "$OVMF_FOUND" ]; then
    printf "  [OK]   %-20s -> %s\n" "OVMF firmware" "$OVMF_FOUND"
else
    printf "  [FAIL] %-20s -> NOT FOUND\n" "OVMF firmware"
    MISSING=1
fi

echo "============================================================"
if [ "$MISSING" -eq 0 ]; then
    echo "Setup complete! Build & run with:"
    echo "  make -f makefile.uefi"
    echo "  make -f makefile.uefi run"
else
    echo "Some required tools are missing. Please check errors above."
    exit 1
fi
