NOTE (PicoOS Pro v2.2, updated)
This is the source tree of PicoOS Pro v2.2 with updates: El Capitan wallpaper,
grey taskbar, desktop widgets (Settings > Edit desktop), ISO boot fix, real
Task Manager, Chrome-style browser with a native YouTube view, and a UEFI
loader that uses the screen's native resolution. See the README.txt next to
this SOURCE folder for the changes and for tools/build_release.sh. The original v2.2 release notes follow unchanged.

PICOOS PRO v2.2 — STORE AND GAME ICONS
=====================================

IMPORTANT: BACK UP YOUR EXISTING USB STICK FIRST.
Writing an image erases the ENTIRE TARGET DRIVE. Test on a DIFFERENT USB stick;
do not select the stick containing the only copy of your data. Your existing
stick has not been changed. This release has not been tested on your physical PC.

IN THIS ZIP
- PicoOS-Pro-2.2.img: the regular BIOS/VM tryout image.
- PicoOS-Pro-2.2-Quake-USB.img: the USB image including Quake shareware.
- kernel.bin: the built kernel and bundled system-app archive.
- SOURCE/: source code, Store packages, build tools, and English documentation.
- TEST-RESULTS.txt: what was tested and what was not.
- SHA256SUMS.txt: hashes of the two images and kernel.

The 10 apps and 10 games are downloaded individually from the online Store;
they are not installed in the images. Minesweeper is a separate extra game.
The source and package files in SOURCE/ are for rebuilding and development.

STARTING THE USB IMAGE
1. Extract the ZIP. Write PicoOS-Pro-2.2-Quake-USB.img as a raw image to a
   different, disposable USB stick using a reliable image-writing program.
   Selecting a target drive erases it. Copying the file is not enough.
2. Boot from that stick. Internet access and recognized, verified USB storage
   are needed for Store downloads and persistent saves.
3. Open Store. Home shows all products; Games and Apps filter the list. Select
   an item, scroll down for real in-game screenshots and About, and click
   Download. Choose whether to create a desktop icon in the installer.
4. The Store game icons are illustrations, not gameplay screenshots. They are
   deliberately distinct from the actual screenshots further down each page.
5. Drag desktop icons with the left mouse button. Positions are saved when
   verified USB storage is available; if saving fails the desktop displays a
   warning. Right-click the desktop and select Arrange icons to reset positions.

KEEPING EXISTING DATA
There is no automatic in-place update. Flashing the image erases the target.
An experimental image-to-image copy tool and full precautions are documented
in SOURCE/tools/usb_migration/README-MIGRATION.txt. It was tested with one Note
save in BIOS-QEMU, not with all saves or on your hardware. Keep your original
stick and complete backup unchanged and test only on a second stick. If an old
Dutch Pico Recipes installation is carried across, reinstall Pico Recipes from
this Store to obtain the English version.

APP AND GAME LIMITS
These are compact PicoOS programs, not full desktop equivalents. Pico Slides
has up to 12 text slides, but no pictures or PPTX support. Recipes contains 100
searchable English recipes; some translations were machine-assisted and not
all were reviewed by a food specialist. Sheet has 8 by 20 cells and integer
formulas. Use F6 to save Slides, Sheet, Calendar, Cards, Farm and Builder; save
before closing, especially Cards, where a warning may not always be shown.
Music supports 16-bit PCM WAV on supported audio hardware. Photos supports PNG
and JPEG up to 12 MP and 8 MB subject to available memory. Weather uses ten
preset cities and Open-Meteo; select a city and press R. Translate offers 64
language selections, but not every pair or translation is verified. Its
unofficial Google service may change or rate-limit; the MyMemory fallback may
be inaccurate. Do not rely on it for safety-critical translation.

Flight is an arcade game with 24 named destinations and stylized scenery, not
a geographically accurate world simulator. The games are small arcade-style
programs. Many display their controls onscreen. In Quake, use the arrow keys,
Space to jump and Ctrl to fire; Quit uses Y or N. Quake has no sound.

PRIVACY AND SECURITY
The online Store files in your Google Drive are accessible to anyone with the
link. The catalog is signed and its downloads are checked by SHA-256. PicoOS
currently does NOT authenticate HTTPS certificates; a network attacker may
intercept or alter other web traffic. Do not enter passwords or sensitive text.
Translate sends entered text to Google or MyMemory, and Weather sends the chosen
city to Open-Meteo. Those services may change, fail or impose limits. The Store
signing private key is not in this ZIP and must be kept separately.

TEST COVERAGE
The original desktop icons were restored; only the Store's ten game icons were
changed. The live Store, Flight and Builder detail pages, real screenshots and
icon dragging through a reboot were tested in BIOS-QEMU using a disposable USB
image. Earlier releases tested all 20 downloads, with later English Recipes
installed and tested separately. Those are not physical hardware tests. This
build has not been tested on your PC or with current UEFI; an earlier QEMU-UEFI
run did not detect an xHCI controller assigned above 4 GiB. See TEST-RESULTS.txt.

BUILDING FROM SOURCE
The source tree uses GCC with 32-bit support, clang, binutils, make and Python 3.
From SOURCE/, `make -j4 PRO=1 quake-image` builds the normal and Quake images.
The included quake-pak0.pak is the shareware data used by the build. The Store
art is embedded in apps/store_game_art.h; source icons and the generator are in
store_apps/assets/game-icons/ and tools/make_store_game_icons.py (Pillow needed
only to regenerate them). Building is not a physical-hardware compatibility test.
