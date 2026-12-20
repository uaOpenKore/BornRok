#!/usr/bin/env python3
# Bake the lazy-upscale model (S. 20.12) into the exe: assets/upscale/noise3_scale2.0x_model.{param,bin} -- waifu2x
# cunet, denoise 3, x2, the model S. made the HD packs with -- into src/upscale/UpscaleModel*.cpp. The .param is
# ncnn's text graph (NUL-terminated for Net::load_param_mem), the .bin its weights, split into parts of at most 1 MB
# so no one source file gets huge for the compiler (Upscaler.cpp joins them). Rerun after changing the model.
import os
import sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = os.path.join(root, "assets", "upscale")
outdir = os.path.join(root, "src", "upscale")
param = open(os.path.join(src, "noise3_scale2.0x_model.param"), "rb").read() + b"\0"
weights = open(os.path.join(src, "noise3_scale2.0x_model.bin"), "rb").read()
PART = 1 << 20
parts = [weights[i:i + PART] for i in range(0, len(weights), PART)]
HEAD = ("// Auto-generated from assets/upscale/noise3_scale2.0x_model.{param,bin} (waifu2x cunet, MIT, see\n"
        "// assets/upscale/LICENSE.txt) - do not edit by hand. Regenerate with tools/gen_upscale_model.py.\n"
        "#include <cstddef>\n\nnamespace uaro::upscale {\n\n")


def arr(f, name, data):
    f.write("extern const unsigned char %s[] = {\n" % name)
    for i in range(0, len(data), 24):
        f.write("    " + ",".join(str(b) for b in data[i:i + 24]) + ",\n")
    f.write("};\n")
    f.write("extern const std::size_t %sSize = sizeof(%s);\n\n" % (name, name))


for old in os.listdir(outdir):
    if old.startswith("UpscaleModel") and old.endswith(".cpp"):
        os.remove(os.path.join(outdir, old))
with open(os.path.join(outdir, "UpscaleModel.cpp"), "w", newline="\n") as f:
    f.write(HEAD)
    arr(f, "kModelParam", param)
    f.write("extern const unsigned char kModelBin0[];\n")
    for i in range(1, len(parts)):
        f.write("extern const unsigned char kModelBin%d[];\n" % i)
    for i in range(len(parts)):
        f.write("extern const std::size_t kModelBin%dSize;\n" % i)
    f.write("extern const unsigned char* const kModelBinParts[] = {%s};\n" % ", ".join("kModelBin%d" % i for i in range(len(parts))))
    f.write("extern const std::size_t* const kModelBinPartSizes[] = {%s};\n" % ", ".join("&kModelBin%dSize" % i for i in range(len(parts))))
    f.write("extern const std::size_t kModelBinPartCount = %d;\n\n" % len(parts))
    f.write("}  // namespace uaro::upscale\n")
for i, p in enumerate(parts):
    with open(os.path.join(outdir, "UpscaleModel%d.cpp" % i), "w", newline="\n") as f:
        f.write(HEAD)
        arr(f, "kModelBin%d" % i, p)
        f.write("}  // namespace uaro::upscale\n")
print("model: param %d bytes, weights %d bytes in %d parts" % (len(param), len(weights), len(parts)), file=sys.stderr)
