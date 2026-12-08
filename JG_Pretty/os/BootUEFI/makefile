# file    BootUEFI/makefile
# brief   Build standalone x86_64 UEFI bootloader (BOOTX64.EFI) + AP Trampoline
#         Supports Clang+lld-link (recommended) or x86_64-w64-mingw32-gcc

NASM      ?= nasm
CLANG     ?= clang
LLD_LINK  ?= lld-link
MINGW_GCC ?= x86_64-w64-mingw32-gcc

# Auto-detect available PE32+ UEFI compiler
HAS_CLANG := $(shell command -v $(CLANG) 2>/dev/null)
HAS_LLD   := $(shell command -v $(LLD_LINK) 2>/dev/null)
HAS_MINGW := $(shell command -v $(MINGW_GCC) 2>/dev/null)

TARGET = BOOTX64.EFI

.PHONY: all clean

all: $(TARGET)

APTrampoline.bin: APTrampoline.asm
	$(NASM) -f bin -o $@ $<

APTrampolineBin.h: APTrampoline.bin
	@echo "Generating $@ from $<..."
	@python3 -c 'data = open("APTrampoline.bin", "rb").read(); \
		out = ["/* Auto-generated from APTrampoline.asm */", \
		       "#ifndef __APTRAMPOLINEBIN_H__", \
		       "#define __APTRAMPOLINEBIN_H__", \
		       "static const unsigned char g_vbAPTrampoline[%d] = {" % len(data)]; \
		[out.append("    " + ", ".join("0x%02X" % b for b in data[i:i+12]) + ",") for i in range(0, len(data), 12)]; \
		out += ["};", "#endif"]; \
		open("APTrampolineBin.h", "w").write("\n".join(out) + "\n")'

ifneq ($(and $(HAS_CLANG),$(HAS_LLD)),)
BootMain.o: BootMain.c efi.h APTrampolineBin.h ../Kernel/64bit/source/UEFIBootInfo.h
	$(CLANG) -target x86_64-unknown-windows -ffreestanding -fno-stack-protector \
		-fno-stack-check -mno-stack-arg-probe -fshort-wchar -mno-red-zone \
		-fno-builtin -O2 -Wall -c -o $@ $<

$(TARGET): BootMain.o
	$(LLD_LINK) -subsystem:efi_application -nodefaultlib -dll -entry:efi_main -out:$@ $<
else ifneq ($(HAS_MINGW),)
$(TARGET): BootMain.c efi.h APTrampolineBin.h ../Kernel/64bit/source/UEFIBootInfo.h
	$(MINGW_GCC) -ffreestanding -fno-stack-protector -fno-stack-check \
		-mno-stack-arg-probe -fshort-wchar -mno-red-zone -fno-builtin \
		-O2 -Wall -nostdlib -Wl,--dll -shared -Wl,--subsystem,10 -e efi_main -o $@ $<
else
$(TARGET):
	@echo "[ERROR] Neither (clang + lld-link) nor x86_64-w64-mingw32-gcc found in PATH."
	@echo "Install on Ubuntu/WSL: sudo apt install clang lld nasm"
	@exit 1
endif

clean:
	rm -f APTrampoline.bin APTrampolineBin.h BootMain.o $(TARGET)
