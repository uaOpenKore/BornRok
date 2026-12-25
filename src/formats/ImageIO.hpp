#pragma once
#include <optional>
#include <string>
#include <vector>

#include "core/Types.hpp"
#include "formats/Image.hpp"

namespace uaro {

// Decode a texture image by sniffing its magic bytes: PNG/JPEG via stb (Png), BMP via the RO BMP
// decoder (keeps 8-bit palette + magenta-key handling), else TGA. Lets any texture slot accept the
// high-colour formats a GRF editor / roBrowser ship (PNG) alongside the classic RO BMP/TGA.
std::optional<Image> decodeImage(const std::vector<u8>& bytes);
// The pixel size of a PNG or WebP from its header only (no decode); false for other formats / bad data.
bool imageSize(const std::vector<u8>& bytes, u32& w, u32& h);

// Punch out the RO magenta colour key (#ff00ff, incl. slightly-off dither/compression variants) to
// alpha 0, then DESPILL the anti-aliased rim: a leaf/flag edge painted over magenta keeps a pink
// tinge (R and B raised over G) that stays just outside the hard key (G >= 64, so real purples aren't
// killed) and shows as a pink halo. For every such pixel ADJACENT to a keyed one, subtract the magenta
// excess from R/B and fade alpha by it, so the rim melts to transparent like a proper alpha edge. The
// despill is edge-local: a solid purple/pink region with no neighbouring pure magenta is untouched.
// Returns the number of hard-keyed pixels (callers use it to pick POINT vs mip sampling for cutouts).
usize keyAndDespillMagenta(Image& img);

// True iff the image already carries a real alpha channel (has at least one fully-transparent texel).
// The content pipeline is moving to .webp with a proper alpha channel (S. 2026-08-09: "ассеты будут с
// альфаканалом"); a decoded texture that already has transparency must NOT be run through the legacy
// colour-key / background-key / despill helpers (they were only for opaque .bmp / flattened re-exports
// and would eat real pixels). All keying paths gate on this: proper-alpha webp -> keying is a no-op;
// legacy opaque .bmp (magenta key) / flattened opaque webp -> keyed as before.
bool hasTransparentPixels(const Image& img);
bool hasTransparentPixels(const std::vector<u8>& rgba);  // raw RGBA8 buffer overload

// The companion normal-map path for a diffuse texture: the extension is replaced with "_n.png"
// (S.'s convention "texture_n.png", for all textures and sprites). e.g.
//   "data/texture/foo.bmp"        -> "data/texture/foo_n.png"
//   "data/sprite/bar.png"         -> "data/sprite/bar_n.png"
//   "baz"          (no extension) -> "baz_n.png"
std::string normalMapPath(const std::string& diffusePath);

// "Bump from diffuse" (S.): derive a tangent-space normal map from the texture's own pixel
// LUMINANCE (treated as a height field, Sobel gradient -> normal, Z up, RGB = n*0.5+0.5).
// Used as a fallback when no hand-authored <tex>_n.png exists; strength scales the relief
// (~1.5 = subtle, ~3 = pronounced). Returns an invalid Image for invalid input.
Image normalFromLuminance(const Image& diffuse, float strength);
// The relief of a sprite frame (its colour key already transparent), of the frame's size: the figure swells into a round
// volume from its outline in, with the folds drawn on it as finer relief on top.
Image spriteRelief(const Image& frame);

// The relief of a ground / model texture (S. 25.12), worked out of its colours: rgb = the tangent-space normal, a = the
// height it comes from (255 = highest), which the surface depth walks through. Dark lines narrower than a stone are deep
// seams, what lies between them is a rounded top; speckle and painted shading, which plain brightness turned into
// scratches and pits, are left out. At most kReliefDim a side: finer than that no relief is seen, and it takes less memory
// than the full-size normal map did. Empty for an invalid image.
constexpr u32 kReliefDim = 512;
// Of an enlarged texture (the lazy upscale: its grain is gone, its lines are sharp): twice as many texels, the same
// forms with sharper edges.
constexpr u32 kReliefDimUp = 1024;
// model: a model's texture, whose details are finer than the ground's.
Image reliefMap(const Image& diffuse, u32 maxDim = kReliefDim, bool model = false);
// A picture of the interface given a volume of its own (an NPC's portrait, an item's illustration): lit from the upper
// left into its colours. A figure on a clear or white ground swells from its outline in; a picture that fills its frame (a
// card) gets the relief of its drawing only. The flat parts keep their colour, the alpha is untouched.
void pictureVolume(Image& img);

// Texture size cap (Settings -> Video -> Texture Size; 512 on the Switch/L4T profile): halve the image
// with a 2x2 box filter until neither side exceeds maxDim, like dropping the top mip levels. Colour is
// averaged weighted by alpha, so a cut-out edge next to keyed (alpha 0) texels keeps its colour instead
// of picking up the key's pink/black; alpha is the plain average. Odd sizes floor like a mip chain.
// No-op for maxDim == 0, an image already within the cap, or an invalid image.
void downscaleToMaxDim(Image& img, u32 maxDim);

}  // namespace uaro
