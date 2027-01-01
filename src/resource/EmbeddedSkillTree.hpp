#pragma once
// The server's skill tree (S. 2026-12-18): generated from db/skill_tree.txt by tools/gen_skill_tree.py.
#include <cstddef>
#include <cstdint>

namespace uaro::skilltree {

struct Need { std::uint16_t id; std::uint8_t lv; };
struct Row {
    std::uint16_t job;    // job class id (as the server's sd->status.class_)
    std::uint16_t id;     // skill id
    std::uint8_t maxLv;
    bool free;            // a quest, wedding or soul-link skill: costs no skill points
    const char* name;     // internal name (SM_BASH), for the icon and the display name
    Need need[5];         // required skill id + level; id 0 = none
};
const Row* rows(std::size_t& n);  // every job's rows, in the server file's order

}  // namespace uaro::skilltree
