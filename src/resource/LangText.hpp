#pragma once
// The language texts of the content: data/<folder>/ in the archives, addons/<folder>/ in addons.zip (S. 23.12). A new
// language is a new folder in that archive, no code change: its folder name and code page are known here already.
#include <string>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

// The folder of a UI language code: "de" -> "german", "uk" -> "ukrainian", "zh_TW" -> "chinese_tw".
// "" for English (its folder is always read, as the base) and for an unknown code.
std::string langFolderName(const std::string& code);

// A text file -> UTF-8, line ends kept. Read as: a BOM (UTF-8, UTF-16 LE/BE) decides; else a file that is valid
// UTF-8 is kept; else each line that is not UTF-8 is in the Windows code page of `code` (de/fr/en... 1252, tr 1254,
// ru/uk/sr 1251, pl/cs/hu... 1250, el 1253, he 1255, ar 1256, vi 1258, th 874, ja 932, zh 936, ko 949, zh_TW 950).
std::vector<u8> langTextToUtf8(const std::vector<u8>& bytes, const std::string& code);

}  // namespace uaro
