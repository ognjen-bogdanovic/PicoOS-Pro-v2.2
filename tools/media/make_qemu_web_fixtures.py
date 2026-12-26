#!/usr/bin/env python3
"""Map the retained real Wikipedia resources onto the local QEMU web server.

Only resource URLs change. Article markup, headings, paragraphs, links, tables
and image elements remain those of the retained genuine Wikipedia response.
"""
import re
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
source = (ROOT / "tests/web/wikipedia-netherlands.html").read_text()
image_count = 0
flag_count = 0


def image_tag(match):
    global image_count, flag_count
    tag = match.group(0)
    image_count += 1
    def source_url(src_match):
        global flag_count
        url = src_match.group(1)
        if "Flag_of_the_Netherlands" in url:
            flag_count += 1
            return 'src="flag.png"'
        return 'src="missing.png"'
    return re.sub(r'src="([^"]*)"', source_url, tag, count=1)


html = re.sub(r'<img\b[^>]*>', image_tag, source)


def stylesheet_url(match):
    url = match.group(1)
    name = "wikipedia-vector-1.css" if "modules=site.styles" in url else "wikipedia-vector-0.css"
    return 'href="' + name + '"'


html = re.sub(r'href="([^"]*w/load\.php[^"]*)"', stylesheet_url, html)
if image_count != 113 or flag_count < 1:
    raise SystemExit("unexpected genuine Wikipedia resource counts: images=%d flags=%d" %
                     (image_count, flag_count))
out = ROOT / "tests/media"
out.mkdir(parents=True, exist_ok=True)
(out / "wikipedia-qemu.html").write_text(html)
for name in ("wikipedia-vector-0.css", "wikipedia-vector-1.css"):
    shutil.copy2(ROOT / "tests/web" / name, out / name)
shutil.copy2(ROOT / "tests/web/wikipedia-netherlands-flag.png", out / "flag.png")
print("QEMU Wikipedia fixture: %d real image elements, %d real flag mappings, %d bytes" %
      (image_count, flag_count, len(html.encode())))
