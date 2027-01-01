#pragma once
// Where each skill of a class stands in its tree: the skill window and the build calculator draw the same one.
#include "core/Types.hpp"
#include "net/Protocol.hpp"
#include "resource/EmbeddedSkillTree.hpp"

#include <string>
#include <vector>

namespace uaro {

class GrfData;

constexpr int kTreeCols = 10;
struct SkillTreeCell { u16 id = 0; u8 maxLv = 0; std::string name; skilltree::Need need[5]{}; int row = 0, col = 0; };
struct SkillTreeLayout {
    std::vector<SkillTreeCell> cells;
    std::vector<int> secStart;  // the first row of each tier that has skills (novice, 1st, 2nd, transcendent, others)
    int rows = 0, cols = 1;
};
// `open` = skills the character has: the ones outside the tree (quest and item skills) get a group of their own
SkillTreeLayout skillTreeLayout(u16 job, const GrfData& grf, const std::vector<net::SkillInfo>& open);

}  // namespace uaro
