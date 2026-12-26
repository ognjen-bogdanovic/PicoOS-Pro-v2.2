#!/bin/sh
# Runs the real RTL8168 driver against simulated MMIO registers/rings.
# This tests completion waiting and recovery logic, not physical silicon.
set -e
cd "$(dirname "$0")/../.."
mkdir -p build_host/nshim
cp tools/nettest/shim/pico.h build_host/nshim/pico.h
cp include/net.h include/tls.h build_host/nshim/
gcc -O1 -w -Ibuild_host/nshim -o build_host/rtl8168_test tools/nettest/rtl8168_test.c
./build_host/rtl8168_test
