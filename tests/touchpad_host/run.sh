#!/bin/sh
# Host tests for the touchpad stack. Needs only gcc and python3.
#   t_engine : gesture engine (kernel/touchpad.c)
#   t_aml    : ACPI AML scanner (kernel/aml.c) on hand-assembled tables, plus fuzzing
#   t_i2chid : the whole chain against a model of a DesignWare controller with a
#              Windows Precision Touchpad behind it (ACPI path and blind-probe path)
set -e
cd "$(dirname "$0")"
CF="-O1 -g -fsanitize=address,undefined -Wall -I. -I../../include"
python3 - <<'PYEOF'
s = open('../../kernel/pci.c').read()
open('pci_dump_extract.h', 'w').write(s[s.index('/* `pci` command: every function on every bus'):s.index('/* ---- an integrated device whose BAR')])
open('pci_assign_extract.h', 'w').write(s[s.index('/* ---- an integrated device whose BAR'):])
PYEOF
python3 mkaml.py
gcc $CF t_engine.c -o t_engine
./t_engine
gcc $CF t_aml.c    -o t_aml
./t_aml | tail -1
gcc $CF -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -Wno-unused-variable t_i2chid.c -o t_i2chid
./t_i2chid
./t_i2chid blind
gcc $CF t_diag.c -o t_diag
./t_diag | tail -4
gcc $CF t_bar.c -o t_bar
./t_bar | tail -2
gcc $CF t_opreg.c -o t_opreg
./t_opreg | tail -4
rm -f t_engine t_aml t_i2chid t_diag t_bar t_opreg *.bin
echo "all touchpad tests passed"
