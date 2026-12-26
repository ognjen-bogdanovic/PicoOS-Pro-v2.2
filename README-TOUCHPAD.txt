PicoOS touchpad-drivers (nieuw)                                     
==============================

LEES EERST: dit is op een testbank gecontroleerd, NIET op een echte laptop.
Ik had geen laptop en geen QEMU. Wat wel getest is (tests/touchpad_host/run.sh,
onder AddressSanitizer): de gebarenengine, de ACPI-scanner op zelfgemaakte
tabellen, en de hele keten tegen een model van een DesignWare-controller met
een Windows-precision-touchpad erachter. Of het op JOUW laptop werkt weet ik
pas als je het probeert. "Werkt op elke laptop" kan niemand beloven (Linux heeft
daar honderden uitzonderingen voor); dit dekt de grote families.

Installeren
-----------
1. Zet op je USB-stick PICOOS\KERNEL.BIN opzij als PICOOS\KERNEL.OLD
   (terugvallen kan dan altijd: hernoem terug).
2. Kopieer de nieuwe KERNEL.BIN naar PICOOS\KERNEL.BIN. De apps zijn
   byte-voor-byte die van 2.2; alleen de kernel is nieuw.
   LET OP: de kernel is met een andere gcc-versie gebouwd dan de jouwe
   (13.x i.p.v. jullie release-compiler). De README van 2.2 waarschuwt daar
   zelf voor. Test dus eerst op de stick, niet op je enige installatie.
3. Boot, open de shell en typ:   touchpad
   Stuur me die uitvoer als het niet werkt. Er staat in welke controllers
   gevonden zijn, welk ACPI-apparaat, welk adres, en waarom iets is overgeslagen.

Wat er veranderd is
-------------------
 kernel/aml.c        Leest de ACPI-tabellen (DSDT + alle SSDT's, ook via XSDT) en
                     haalt eruit: welk apparaat een HID-over-I2C-touchpad is, op
                     welk I2C-adres, aan welke controller, het HID-descriptor-
                     register uit de _DSM, en de timing-tabellen SSCN/FMCN.
                     Voert niets uit; leest alleen structuur en constanten.
 kernel/i2chid.c     Herschreven:
   - controllers via PCI (Intel) EN via ACPI-MMIO (AMD AMDI0010/0510, Intel
     Baytrail..Broadwell, verborgen PCI). AMD-laptops werden eerder helemaal
     niet gevonden.
   - adres/controller uit ACPI, niet meer raden (raden blijft als noodgreep).
   - bustiming uit ACPI; 100 kHz-apparaten krijgen standard mode.
   - wacht op de reset-bevestiging van de touchpad (sommigen hebben bijna een
     seconde nodig) en probeert lezen opnieuw.
   - multitouch: alle vingers, contact-id, confidence (palm), contactteller,
     meerdere rapporten per frame, fysieke afmetingen in mm.
   - zet een Windows Precision Touchpad in multitouch-modus (Input Mode +
     surface/button switch). Valt zelf terug naar de eigen muismodus van de pad
     als er na 150 rapporten geen enkel bruikbaar frame is gekomen.
 kernel/touchpad.c   Gebarenengine, from scratch, in mm (dus op elke pad hetzelfde):
     1 vinger  = pointer, snelheidsafhankelijke versnelling (7..18 px/mm)
     tik       = linkerklik;  tik + direct aanraken = slepen
     2 vingers tik = rechterklik;  3 vingers tik = middenklik
     2 vingers schuiven = scrollen (classic; "touchpad natural" voor omgekeerd)
     klik op clickpad: links; rechtsonder of 2 vingers = rechts; 3 = midden
     palm: confidence-vlag, randzones, en uitgeschakeld tijdens typen (350 ms)
   De getallen staan bovenaan het bestand als #define (TAP_MS, SCROLL_STEP...).
 kernel/acpi.c       acpi_table_nth(): n-de tabel, XSDT-bewust.
 kernel/mouse.c      mouse_feed_raw(): pointer zonder extra versnelling.
 kernel/kbd.c        meldt toetsaanslagen aan de engine (palm-onderdrukking).
 kernel/shell.c      commando "touchpad".

Shell-commando's
----------------
 touchpad            status + log + tellers (reports/frames/errors)
 touchpad mouse      pad terug in zijn eigen muismodus (als multitouch raar doet)
 touchpad ptp        weer multitouch
 touchpad natural|classic     scrollrichting
 touchpad tap on|off          tikken aan/uit

Wat NIET opgelost is (eerlijk)
------------------------------
 - Geen interrupt van de touchpad: de aan-lijn is een GPIO die alleen met een
   AML-interpreter + GPIO-driver bruikbaar is. Dus pollen op 50 Hz (zoals
   voorheen). Dat is bruikbaar maar niet zo vloeiend als Linux.
 - Een touchpad die een GPIO-aan-sequentie of een vendor-specifieke _PS0 nodig
   heeft om wakker te worden, wordt nog steeds niet gevonden. De log laat dat
   zien als "no answer from the device".
 - PS/2-touchpads (oudere laptops) zijn NIET aangepast: die lopen nog via de
   gewone PS/2-muismodus. USB-touchpads idem (alleen boot-protocol).
 - SPI-touchpads (sommige Surface/Chromebooks) en Apple: niet ondersteund.
 - De AML-scanner volgt alleen constante data. Bouwt een BIOS het I2C-adres
   met rekenwerk in een Method op, dan ziet hij het niet en valt de driver terug
   op blind proberen.
 - Touchschermen worden net als een touchpad (relatief) behandeld.

Zelf testen op een pc (alleen gcc + python3 nodig)
--------------------------------------------------
   sh tests/touchpad_host/run.sh
Kernel alleen met gcc bouwen (zonder clang/apps):
   sh tools/build_kernel_gcc.sh        -> build-core/kernel-core.bin

De images in deze release
-------------------------
De drie images (BIOS-iso, UEFI-iso, USB-Quake-img) zijn opnieuw gemaakt met
SOURCE/tools/swap_kernel_core.py: alleen de kernel-core is vervangen, de
app-archieven, DOOM, Quake, de EFI-loader en de persistentie zijn ongemoeid.
Geen clang/xorriso/mtools nodig. Gecontroleerd:
 - de EFI-partities (ISO en USB) worden met de OUDE kernel byte-voor-byte
   gereproduceerd door dezelfde code, dus het recept klopt;
 - de sector-woorden die de bootcode gebruikt kloppen vooraf met de oude kernel
   (anders weigert de tool te schrijven);
 - in de ISO's veranderen alleen sector 0 (4 bytes), EFI.IMG en PICOOS_P.IMG;
   in de USB-image alleen sector 0 (4 bytes), de ruwe kernel en de EFI-partitie.
   Alles is even groot gebleven; MBR/GPT-partitietabellen zijn onveranderd.
NIET gedaan: een van deze images starten. Geen QEMU, geen laptop. Test op een
wegwerpstick. De kernel is met gcc 13 gebouwd, niet met jullie release-compiler.
Zelf opnieuw maken met een andere kernel-core:
   sh tools/build_kernel_gcc.sh                  (-> build-core/kernel-core.bin)
   python3 tools/swap_kernel_core.py <release-map> build-core/kernel-core.bin <uitvoer-map> [boot.elf isohbr.elf]
