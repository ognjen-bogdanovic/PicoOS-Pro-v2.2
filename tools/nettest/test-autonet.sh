#!/bin/sh
# Positive and negative autonet tests against the real Linux TCP/IP stack.
# Needs root (or passwordless sudo), /dev/net/tun and unshare.
set -e
cd "$(dirname "$0")/../.."
sh tools/nettest/test-arp.sh
mkdir -p build_host/nshim
cp tools/nettest/shim/pico.h build_host/nshim/pico.h
cp include/net.h include/tls.h build_host/nshim/
gcc -O1 -w -pthread -Ibuild_host/nshim -o build_host/nettest tools/nettest/nettest.c net/net.c net/tls.c
if [ "$(id -u)" -eq 0 ]; then
    SUDO=""
elif sudo -n true 2>/dev/null; then
    SUDO="sudo -n"
else
    echo "Run as root, or provide passwordless sudo." >&2
    exit 1
fi
$SUDO unshare -n env AUTONET=1 python3 tools/nettest/run.py
$SUDO unshare -n env AUTONET_NONE=1 python3 tools/nettest/run.py
$SUDO unshare -n env AUTONET_IPV4_ONLY=1 python3 tools/nettest/run.py
$SUDO unshare -n env NOLINK=1 python3 tools/nettest/run.py
