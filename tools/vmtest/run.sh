#!/bin/sh
# usage: run.sh FLOPPY STICK [extra qemu args]  -> boots PicoOS with a USB stick
F=$1; U=$2; shift 2; mkdir -p /tmp/pt; rm -f /tmp/pt/wl.sock
exec qemu-system-i386 -L /usr/share/qemu -drive file=$F,format=raw,if=floppy -m 256 \
  -display none -monitor unix:/tmp/pt/wl.sock,server,nowait -serial file:/tmp/pt/wl-serial.log \
  -snapshot -device qemu-xhci,id=xhci -drive file=$U,format=raw,if=none,id=u \
  -device usb-storage,drive=u -netdev user,id=n0 -device e1000,netdev=n0 \
  -boot order=a,strict=on "$@"
