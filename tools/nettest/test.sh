#!/bin/sh
# Runs the network stack against the real Linux TCP/IP stack (needs root,
# /dev/net/tun and unshare). No emulator involved.
set -e
cd "$(dirname "$0")/../.."
sh tools/nettest/test-arp.sh
mkdir -p build_host/nshim
cp tools/nettest/shim/pico.h build_host/nshim/pico.h
cp include/net.h include/tls.h build_host/nshim/       # so it finds the shim pico.h, not the kernel's
gcc -O1 -w $NETDBG -pthread -Ibuild_host/nshim -o build_host/nettest tools/nettest/nettest.c net/net.c net/tls.c
if [ "$(id -u)" -eq 0 ]; then
    SUDO=""
elif sudo -n true 2>/dev/null; then
    SUDO="sudo -n"
else
    echo "Run as root, or provide passwordless sudo." >&2
    exit 1
fi
$SUDO unshare -n env JOBTEST=http DNS_FALLBACK=1 DNS_TTL_TEST=1 REAL_DHCP=1 python3 tools/nettest/run.py
