#!/bin/bash
# Signs the new boot loader for USB drives with secure boot. Called by update-usb.ps1 through WSL.
#   in:  ../BOOTX64.EFI, grubx64.now (the loader that is on the USB drive), JGOS_MOK.key (only on the owner's PC)
#   out: grubx64.new
# exit: 0 grubx64.new is ready, 10 the drive already has this loader, 11 no key, 12 no sbsign,
#       13 the loader on the drive is signed with another key, 14 signing failed
cd "$(dirname "$0")" || exit 14
rm -f grubx64.new
new=../BOOTX64.EFI

command -v sbsign >/dev/null && command -v sbverify >/dev/null || exit 12
# The PC trusts the key of the loader it boots now. Another key would stop it from booting
sbverify --cert JGOS_MOK.crt grubx64.now >/dev/null 2>&1 || exit 13

# The same program? Signing changes only the checksum and the place of the signature, and appends the signature
pe=$(od -An -tu4 -j60 -N4 $new | tr -d ' ')
size=$(stat -c %s $new)
if [ "$(stat -c %s grubx64.now)" -gt "$size" ] &&
   cmp -l -n "$size" $new grubx64.now | awk -v p="$pe" '{ o = $1 - 1 - p; if (!(o >= 88 && o < 92 || o >= 168 && o < 176)) exit 1 }'
then exit 10; fi

[ -f JGOS_MOK.key ] || exit 11
sbsign --key JGOS_MOK.key --cert JGOS_MOK.crt --output grubx64.new $new >/dev/null &&
sbverify --cert JGOS_MOK.crt grubx64.new >/dev/null 2>&1 && exit 0
rm -f grubx64.new
exit 14
