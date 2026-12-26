#!/bin/sh
# Deterministic non-destructive ARP tests; no root or network namespace needed.
set -e
cd "$(dirname "$0")/../.."
mkdir -p build_host/nshim
cp tools/nettest/shim/pico.h build_host/nshim/pico.h
cp include/net.h include/tls.h build_host/nshim/
gcc -O1 -ffunction-sections -fdata-sections -w -Ibuild_host/nshim \
    -Wl,--gc-sections -o build_host/arp-probe-host tools/nettest/arp_probe_host.c
./build_host/arp-probe-host
