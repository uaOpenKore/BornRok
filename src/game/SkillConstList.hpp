#pragma once
#include <string>
#include <utility>
#include <vector>

namespace uaro {

// The FULL skill list (skillId -> display name) from the server's db/skill_db.txt. In SkillConstList.cpp.
const std::vector<std::pair<unsigned short, std::string>>& skillConstList();

}  // namespace uaro
