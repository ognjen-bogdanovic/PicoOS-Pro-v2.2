PicoOS Pro 2.2 - laptop fixes (UEFI, Intel N250 / Alder Lake-N en vergelijkbaar)
=================================================================================

USB-STICK MAKEN ZONDER DD-MODUS (Windows)
  1. Formatteer de stick als FAT32.
  2. Kopieer de INHOUD van de map USB-FILES naar de stick:
         X:\EFI\BOOT\BOOTX64.EFI
         X:\PICOOS\KERNEL.BIN
  3. BIOS: Secure Boot uit. Start via F12 op "UEFI: <stick>".
  Alternatief: Rufus/balenaEtcher met PicoOS-Pro-2.2-usb-small.img.

MEETRAPPORT EN SCHAKELAARS (nieuw) - LEES DIT BIJ "HET IS LAGGY"
  Na het opstarten (tekstmodus) toont de kernel drie "perf"-regels en wacht
  dan 10 s voordat het bureaublad komt:
    perf  cpu: N cycles per loop pass     normaal 1-4. Veel hoger = kernelcode draait
                                          uit ongecachet geheugen (of CPU gestrikt).
    perf  memory write: kernel X, heap Y  beide duizenden MB/s. Eentje 50-100x lager =
                                          dat geheugengebied is ongecachet.
    perf  tick: N per s, interrupt work P% (keyboard, touchpad, usb)
                                          hoeveel CPU de timer-interrupt zelf opeet.
  Foto van die regels = precies waar de tijd heen gaat.
  Bisecteren zonder mij: maak X:\PICOOS\BOOT.TXT met een of meer woorden:
    anim     boot-animatie in plaats van tekst
    noi2c    touchpaddriver niet starten
    nousb    USB-drivers niet starten
    nopoll   8042-toetsenbordpolling uit
  Voorbeeld: "noi2c nousb" en kijk of het nog laggy is.

  Reparatie in dit deel: paginatabellen. De eerste 4 MB staan nu in 4 KB-pagina's
  (Intel SDM 11.11.9: grote pagina's mogen niet over verschillende MTRR-typen
  lopen, die zijn "undefined"; houd ze voor adressen >= 4 MB). De touchpad pollt
  nu 50x/s, leest alleen de echte rapportgrootte, en schakelt zichzelf uit als een
  poll herhaaldelijk meer dan 3 ms kost.

OPSTARTEN: STANDAARD ALS TEKST, MET TIJDEN
  Deze versie boot als tekst: elke opstartregel staat op het scherm, met
  [ms volgens de timer, seconden volgens de RTC]. Zo is te zien waar het
  hangt. Wil je de animatie terug: maak X:\PICOOS\BOOT.TXT met als eerste
  letter "a".
  Belangrijke regels:
    timer      <route>, <N> Hz measured by <referentieklok>
    graphics   framebuffer write <N> MB/s
    pointer    wat de touchpaddriver vond

WAT ER IS OPGELOST
  1. Framebuffer boven 4 GB (loader.c + trampoline.S): PAE-paging met een
     venster op 0xF0000000, write-combining. Pc's met lage framebuffer: ongewijzigd.
  2. Timer (kernel/apic.c): "Starting audio" is niet de audiodriver. Dat label
     verschijnt NA de audio-init; het is de eerste stap die op de timer wacht.
     Op de laptop kwam de timer-interrupt niet aan via PIT -> PIC. Mogelijke
     oorzaken en wat er nu gebeurt:
       - LINT0 gemaskeerd          -> weer als ExtINT aan (virtual wire)
       - HPET in legacy replacement-> HPET timer 0 wordt een echte 100 Hz tick
       - PIT telt niet             -> HPET timer 0 neemt IRQ0 over
       - tick onjuist              -> I/O-APIC-route, dan lokale APIC-timer
       - niets werkt               -> kloktijd uit de TSC, idle-loops pollen
                                      (timer_soft_arm); de boot kan niet meer hangen
     De echte frequentie wordt gemeten tegen de HPET-teller, anders de ACPI
     PM-timer, anders de PIT-teller (die wrapt 2x per tick: mode 3).
  3. ACPI onder UEFI: de loader geeft de RSDP door (de kernel zocht alleen in
     BIOS-geheugen). Daardoor vindt de kernel nu de HPET- en FADT-tabellen en
     werkt ook ACPI-uitschakelen op UEFI.
  4. Touchpad (kernel/i2chid.c): I2C-HID via Intel LPSS/DesignWare; probeert de
     gangbare adressen, leest de HID-descriptor, pollt 100x/s. Mouse-mode en
     absolute digitizer (tik = klik). Geen ACPI-interpreter: een touchpad dat
     een GPIO-inschakelvolgorde nodig heeft wordt niet gevonden.
  5. Toetsenbord: de 8042 wordt ook gepolld vanuit de timer.

GETEST
  QEMU/OVMF: normale boot, BIOS-boot, dode PIC (I/O-APIC-route en LAPIC-route),
  dode PIT (HPET neemt over), helemaal geen timer-interrupt (TSC-klok, bureaublad
  komt op), framebuffer-venster. Op de computer: HID-parser en DesignWare-
  transfers tegen een model (SOURCE/tests/i2chid_host).
  NIET getest op echte N250-hardware: touchpad, toetsenbord via I/O-APIC,
  PM-timerreferentie.

DEBUG-VIERKANTJES
  Verwijderd in de "clean" versie (zie ../README.txt en CHANGES-NL.txt).

OPEN SOURCE
  MIT-licentie (SOURCE/LICENSE). Bouwen: make PRO=1 all quake-image
  (gcc, clang, lld, mtools, xorriso, python3).

NOG NIET OPGELOST
  WiFi, NVMe/interne SSD, I2C-touchscreen-gestures, geluid via SoundWire/DSP.
