PICOOS PRO 2.2 — CAUTIOUS COPY OF EXISTING USB DATA
====================================================

WARNING: This tool was tested with host tests and one Note save in BIOS-QEMU,
not on your physical PC or USB stick. Always make at least one complete,
verified backup of your old stick. Test only on a SECOND disposable stick.
Writing an image erases the entire target drive. Never select your only copy.

The tool only reads regular image files. It does not modify physical devices or
either input. It creates a new image and refuses to overwrite an existing output.
It transfers the two PicoOS persistent-storage slots from the old image to an
empty new image. Note files, installed packages, icon choices and other files in
those slots are carried across. The kernel, boot partitions and Quake trailer
come from the new image. Files on OTHER partitions or outside those PicoOS slots
are NOT copied, so retain the complete old backup. Your original stick remains
unchanged as long as you do not write to it yourself.

1. Use a trusted imaging tool to create a complete bit-for-bit image of the OLD
   stick as a regular file, e.g. old-backup.img. Check that you read the correct
   device and that the backup is complete. If unsure, stop and get help.
2. Extract this release. Use its NEW empty Quake USB image as the destination
   base, not your old stick or an image containing personal data.
3. Install Python 3. From the folder containing copy_saves.py, run:

   python3 copy_saves.py /path/old-backup.img /path/PicoOS-Pro-2.2-Quake-USB.img /path/new-with-saves.img

   On Windows, `py -3` can be used instead of `python3`. The output must not
   already exist. If the tool refuses, do not bypass the error; keep the old
   stick and backup intact and investigate first.
4. After checking the message, write only new-with-saves.img to a DIFFERENT,
   disposable USB stick. Verify the target carefully: writing erases it entirely.
5. Boot from the second stick and test Note, saved data, installed apps and
   Quake. Keep your old stick and backup until all data is verified.

If an older Dutch Pico Recipes installation was copied, reinstall Recipes from
this release's Store to obtain the English version. Older PicoOS kernels support
fewer files and may not read a newer full storage snapshot; retain your original
backup if you need to return. The tool validates slot signatures, CRCs and
structure, refuses non-empty destinations and refuses source snapshots with more
than 64 files. These checks cannot guarantee every hardware or app combination.
