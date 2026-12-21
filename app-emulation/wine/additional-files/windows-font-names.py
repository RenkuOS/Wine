#!/usr/bin/env python3
# Gives the Liberation 2 fonts the Windows family names they are metric-compatible
# with, as Proton does, so that a program that asks for Arial, Times New Roman or
# Courier New by name gets a font with the same widths and line height.
#
# Why: Wine ships none of these, and DirectWrite (which Chromium, and so every
# CEF program, draws text with) finds a family only by its own name; Wine's font
# substitutes and replacements reach GDI only. Without them Steam's sign-in page
# measured Arial, Times New Roman and Courier New at zero height: its text fields
# had no line to put a caret on, and typed text never appeared.
#
# Only the naming records change. The outlines, hinting and metrics are
# Liberation's release, unchanged. The names follow the Windows fonts': family,
# full and PostScript names. None of the Reserved Font Names in Liberation's
# licence (Liberation, Arimo, Tinos, Cousine) remains a font name, as the SIL Open
# Font License asks of a modified version; the copyright, licence and trademark
# notices are kept.
#
# Usage: windows-font-names.py <Liberation ttf dir> <output dir>

import os
import sys

from fontTools.ttLib import TTFont

# Liberation file, Windows file, family, full name, PostScript name.
FONTS = [
    ("LiberationSans-Regular", "arial.ttf", "Arial", "Arial", "ArialMT"),
    ("LiberationSans-Bold", "arialbd.ttf", "Arial", "Arial Bold", "Arial-BoldMT"),
    ("LiberationSans-Italic", "ariali.ttf", "Arial", "Arial Italic", "Arial-ItalicMT"),
    ("LiberationSans-BoldItalic", "arialbi.ttf", "Arial", "Arial Bold Italic",
     "Arial-BoldItalicMT"),
    ("LiberationSerif-Regular", "times.ttf", "Times New Roman", "Times New Roman",
     "TimesNewRomanPSMT"),
    ("LiberationSerif-Bold", "timesbd.ttf", "Times New Roman", "Times New Roman Bold",
     "TimesNewRomanPS-BoldMT"),
    ("LiberationSerif-Italic", "timesi.ttf", "Times New Roman", "Times New Roman Italic",
     "TimesNewRomanPS-ItalicMT"),
    ("LiberationSerif-BoldItalic", "timesbi.ttf", "Times New Roman",
     "Times New Roman Bold Italic", "TimesNewRomanPS-BoldItalicMT"),
    ("LiberationMono-Regular", "cour.ttf", "Courier New", "Courier New", "CourierNewPSMT"),
    ("LiberationMono-Bold", "courbd.ttf", "Courier New", "Courier New Bold",
     "CourierNewPS-BoldMT"),
    ("LiberationMono-Italic", "couri.ttf", "Courier New", "Courier New Italic",
     "CourierNewPS-ItalicMT"),
    ("LiberationMono-BoldItalic", "courbi.ttf", "Courier New", "Courier New Bold Italic",
     "CourierNewPS-BoldItalicMT"),
]

RESERVED = ("Liberation", "Arimo", "Tinos", "Cousine")
NAME_IDS = (1, 3, 4, 6, 16, 17, 18, 20, 21)  # the ids that name the font


def rename(src, dst, family, full, ps):
    # Keep head's dates and the glyphs' boxes: only 'name' (and the checksums) change.
    font = TTFont(src, recalcBBoxes=False, recalcTimestamp=False)
    name = font["name"]
    original = name.getDebugName(4)
    version = name.getDebugName(5)

    # The typographic and other family names are not in Liberation 2.1.5; drop
    # them if a later release adds them, rather than leave the old name there.
    name.names = [r for r in name.names if r.nameID not in (16, 17, 18, 20, 21)]

    note = ("This font is not %s. It is %s %s, renamed for programs that ask for %s "
            "by name." % (family, original, version.replace("Version ", ""), family))
    records = {(r.platformID, r.platEncID, r.langID) for r in name.names if r.nameID == 1}
    if not records:
        sys.exit("%s: no family name record" % src)
    for platform, encoding, lang in sorted(records):
        name.setName(family, 1, platform, encoding, lang)
        name.setName("%s: %s" % (full, version), 3, platform, encoding, lang)
        name.setName(full, 4, platform, encoding, lang)
        name.setName(ps, 6, platform, encoding, lang)
        name.setName(note, 10, platform, encoding, lang)

    for r in name.names:
        if r.nameID in NAME_IDS and any(w in r.toUnicode() for w in RESERVED):
            sys.exit("%s: name %d still says %r" % (src, r.nameID, r.toUnicode()))

    font.save(dst)


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: %s <Liberation ttf dir> <output dir>" % sys.argv[0])
    src_dir, dst_dir = sys.argv[1], sys.argv[2]
    os.makedirs(dst_dir, exist_ok=True)
    for stem, out, family, full, ps in FONTS:
        rename(os.path.join(src_dir, stem + ".ttf"), os.path.join(dst_dir, out),
               family, full, ps)
        print("%s.ttf -> %s (%s)" % (stem, out, full))


if __name__ == "__main__":
    main()
