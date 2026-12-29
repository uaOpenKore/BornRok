#!/usr/bin/env python3
# Build the proportional UI face (S. 18.12: "шрифт можно сменить, но лишь бы иероглифы и другие языки могли их
# показывать"): Noto Sans (assets/fonts/NotoSans.ttf, a variable font) pinned to Regular (wght 400, wdth 100)
# and subset to Latin / Latin Extended / Vietnamese / Greek / Cyrillic + punctuation, symbols and currency.
# CJK, Thai, Arabic, Hebrew, Devanagari keep coming from the per-script fallback faces, and DejaVu Sans Mono
# stays the first fallback for any other symbol. Writes assets/fonts/NotoSansUI.ttf (on-disk override) and
# src/ui/EmbeddedFontSans.cpp (baked into the exe). Run from the repo root: python3 tools/gen_embedded_font_sans.py
import io

from fontTools.ttLib import TTFont
from fontTools.varLib import instancer
from fontTools import subset

SRC = "assets/fonts/NotoSans.ttf"
TTF = "assets/fonts/NotoSansUI.ttf"
OUT = "src/ui/EmbeddedFontSans.cpp"
RANGES = [(0x20, 0x24F), (0x300, 0x36F), (0x370, 0x3FF), (0x400, 0x52F), (0x1E00, 0x1EFF), (0x2000, 0x206F),
          (0x20A0, 0x20CF), (0x2100, 0x214F), (0x2190, 0x21FF), (0x2200, 0x22FF), (0x25A0, 0x25FF), (0x2600, 0x26FF)]



def instance(weight):
    font = TTFont(SRC)
    if "fvar" in font:
        axes = {a.axisTag: (weight if a.axisTag == "wght" else 100 if a.axisTag == "wdth" else a.defaultValue)
                for a in font["fvar"].axes}
        font = instancer.instantiateVariableFont(font, axes)
    opts = subset.Options()
    opts.layout_features = ["kern", "liga", "ccmp", "locl", "mark", "mkmk"]
    opts.name_IDs = ["*"]
    opts.notdef_outline = True
    sub = subset.Subsetter(opts)
    sub.populate(unicodes=[c for a, b in RANGES for c in range(a, b + 1)])
    sub.subset(font)
    return font


def array(f, name, data):
    f.write("extern const unsigned char %s[] = {\n" % name)
    for i in range(0, len(data), 20):
        f.write("    " + ",".join(str(b) for b in data[i:i + 20]) + ",\n")
    f.write("};\n")
    f.write("extern const std::size_t %sSize = sizeof(%s);\n\n" % (name, name))


regular = instance(400)
regular.save(TTF)
data = open(TTF, "rb").read()
# The Thin weight of the same subset: src/ui/GlyphFit.hpp interpolates between the two, so the glyph order must match.
light = instance(100)
assert light.getGlyphOrder() == regular.getGlyphOrder()
buf = io.BytesIO()
light.save(buf)
thin = buf.getvalue()
with open(OUT, "w") as f:
    f.write("// Auto-generated from assets/fonts/NotoSans.ttf (Regular and Thin instances, Latin/Greek/Cyrillic subset) - do\n")
    f.write("// not edit by hand. Regenerate with tools/gen_embedded_font_sans.py. The primary UI face; the per-script\n")
    f.write("// fallbacks (EmbeddedFonts.cpp / CJK) and DejaVu Sans Mono (EmbeddedFont.cpp) cover everything else.\n")
    f.write("#include <cstddef>\n\nnamespace uaro {\n\n")
    array(f, "kEmbeddedSansTtf", data)
    array(f, "kEmbeddedSansThinTtf", thin)
    f.write("}  // namespace uaro\n")
print("wrote", TTF, "and", OUT, len(data), "+", len(thin), "bytes")
