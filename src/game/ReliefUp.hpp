#pragma once
// The relief of an enlarged picture (S. 25.12: «после увеличения текстуры/спрайта - апскейлер должен на неё сделать нормаль
// и карту высот»): upscale::Job::relief, on the upscaler's writer thread. It is kept on disk beside the enlarged one.
#include "formats/Image.hpp"
#include "resource/TexDiskCache.hpp"
#include "resource/Vfs.hpp"

namespace uaro {

// Has the texture (name under data/texture/) a hand-made normal map, <name>_n.webp / .png? From the index, nothing is read.
bool hasAuthoredNormal(const Vfs& vfs, const std::string& name);

// The pixels of a lazy upscale result: as it left the network (rgba), or read back from the disk (chain) -- then the
// largest mip of at most `maxDim` a side when it has mips. Invalid for a format it does not know.
Image upscaledPixels(const texcache::Entry& e, u32 maxDim);

// A ground / model texture's: normal + height (reliefMap at kReliefDimUp), mips, compressed.
texcache::Entry mapReliefOf(const texcache::Entry& up);
texcache::Entry modelReliefOf(const texcache::Entry& up);
// The same of a plain model picture (the guild flags' and guardians').
texcache::Entry modelRelief(const Image& img, u32 maxDim);
// A sprite frame's (spriteRelief): one level, in the block format given (bc::Format, 0 = RGBA8).
texcache::Entry spriteReliefOf(const texcache::Entry& up, u8 blockFormat);

}  // namespace uaro
