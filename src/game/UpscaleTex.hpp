#pragma once
// Lazy neural x2 of effect / icon / UI textures (S. 20.12 «доделай стр, спрайты, иконки, юи»): the textures made with
// Texture::createUp are queued (upscale::kUi); pump() uploads the finished x2 and Texture::handle() answers it from
// then on (render/Texture.hpp texup). Game thread only.

namespace uaro::upscaletex {

void setEnabled(bool on);  // Application::applyUpscale: the lazy upscale on and sprites above 1k
void pump();               // once a frame: a few finished results uploaded

}  // namespace uaro::upscaletex
