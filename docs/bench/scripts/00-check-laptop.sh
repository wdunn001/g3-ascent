#!/usr/bin/env bash
# Read only: says what the laptop is missing. Installs nothing.
. "$(dirname "$0")/lib.sh"
bench_start 00-check "$@"
no_args
will "check that the tools and permissions the other scripts need are there (read only)"
missing=0
want() { # command, how to get it
  if command -v "$1" > /dev/null; then say "ok      $1"; else say "MISSING $1: $2"; missing=1; fi
}
want git "sudo dnf install git"
want ssh "sudo dnf install openssh-clients"
want rsync "sudo dnf install rsync"
want adb "sudo dnf install android-tools"
want chromium-browser "sudo dnf install chromium (for the fpvOS Companion, to flash the air unit)"
if [ "$(node -p 'process.versions.node.split(".")[0]' 2>/dev/null || echo 0)" -ge 24 ]; then say "ok      node >= 24"
elif command -v node-24 > /dev/null; then say "ok      node-24"
else say "MISSING node >= 24: sudo dnf install nodejs24 nodejs24-bin"; missing=1; fi
if id -nG | tr ' ' '\n' | grep -qx dialout; then say "ok      group dialout"
else say "MISSING group dialout: sudo usermod -aG dialout \$USER, then log out and in"; missing=1; fi
if grep -rqs '2ca3' /etc/udev/rules.d /usr/lib/udev/rules.d; then say "ok      udev rule for DJI USB (2ca3)"
else
  say "MISSING udev rule for the goggles:"
  say "  echo 'SUBSYSTEM==\"usb\", ATTR{idVendor}==\"2ca3\", MODE=\"0660\", TAG+=\"uaccess\"' | sudo tee /etc/udev/rules.d/51-dji-goggles.rules"
  say "  sudo udevadm control --reload   (then replug)"
  missing=1
fi
[ "$missing" = 0 ] && say "all there" || die "install what is MISSING above"
