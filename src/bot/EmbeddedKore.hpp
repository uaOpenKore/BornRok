#pragma once
// The default settings files of the bot (uOK210 control/*.txt), baked in by tools/gen_embedded_kore.py.
#include <cstddef>
#include <string_view>

namespace uaro::bot {
struct KoreDefault { const char* name; std::string_view text; };
const KoreDefault* koreDefaults(std::size_t& n);
}  // namespace uaro::bot
