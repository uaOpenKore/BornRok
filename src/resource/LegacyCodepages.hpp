#pragma once
// Legacy Windows code pages -> Unicode (generated tables, see tools/gen_legacy_codepages.py). 0 = no character.
#include <cstdint>

namespace uaro::cp {

// byte 0x80..0xFF
extern const std::uint16_t kCp1250[128];
extern const std::uint16_t kCp1251[128];
extern const std::uint16_t kCp1252[128];
extern const std::uint16_t kCp1253[128];
extern const std::uint16_t kCp1254[128];
extern const std::uint16_t kCp1255[128];
extern const std::uint16_t kCp1256[128];
extern const std::uint16_t kCp1257[128];
extern const std::uint16_t kCp1258[128];
extern const std::uint16_t kCp874[128];
extern const std::uint16_t kCp932Single[128];
// [(lead - 0x81) * 191 + trail - 0x40], lead 0x81..0xFE, trail 0x40..0xFE
extern const std::uint16_t kCp932[24066];
extern const std::uint16_t kGbk[24066];
extern const std::uint16_t kCp949[24066];
extern const std::uint16_t kCp950[24066];

}  // namespace uaro::cp
