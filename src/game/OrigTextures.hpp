#pragma once
// The original effect textures, for the texture packs' hi-res overrides that lost them. The packs' .webp of
// data/texture/effect were exported without alpha: whitelight / alpha_down came out as plain white squares,
// ring_blue as a blue one, pikapika2 all white (S.'s 1k/2k/4k texture.zip, 16.12), and the packs carry no
// .tga. The patcher keeps the pack of originals beside them as kOrigTexturesDest (like the 1k sprite pack
// as the dye guide); restoreOverrideAlpha() gives an opaque override the original's alpha.

#include <optional>
#include <string>
#include <vector>

#include "formats/Image.hpp"

namespace uaro {

class Vfs;

// Open (or, with an empty path, close) the pack of original textures.
void setOriginalTextures(const std::string& path);

// `img` decoded from the override of `vpath` (an original .tga/.bmp path): when it is opaque, take the alpha of
// the original (from the VFS, else the pack of originals), sampled to its size, or the original itself when the
// override is one flat colour. True when it changed `img`. Thread-safe.
bool restoreOverrideAlpha(Image& img, const std::string& vpath, const Vfs* vfs);

// The bytes of `vpath` (data/texture/...) in the pack of originals, if it is open and has it. Thread-safe.
std::optional<std::vector<u8>> readOriginalTexture(const std::string& vpath);

}  // namespace uaro
