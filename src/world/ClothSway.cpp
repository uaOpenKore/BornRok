#include "world/ClothSway.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <numeric>
#include <tuple>
#include <unordered_map>

#include "core/math/Math.hpp"

namespace uaro {

namespace {
// The file's name alone, small letters, no folder, no ending.
std::string bareName(const std::string& file) {
    const usize cut = file.find_last_of("/\\");
    std::string n = cut == std::string::npos ? file : file.substr(cut + 1);
    if (const usize dot = n.rfind('.'); dot != std::string::npos) n.resize(dot);
    for (char& c : n)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return n;
}
u32 byteOf(f32 v) { return static_cast<u32>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); }
f32 smooth(f32 a, f32 b, f32 x) {
    const f32 t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
}  // namespace

bool isFlagModel(const std::string& file) {
    std::string n = file;
    for (char& c : n)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    static const char* const kWords[] = {
        "flag", "banner",
        "\xb1\xea\xb9\xdf", "\xea\xb9\x83\xeb\xb0\x9c",                          // 깃발, a flag
        "\xc8\xd6\xc0\xe5", "\xed\x9c\x98\xec\x9e\xa5",                          // 휘장, a hanging
        "\xb8\xb8\xb1\xb9\xb1\xe2", "\xeb\xa7\x8c\xea\xb5\xad\xea\xb8\xb0",      // 만국기, bunting
        "\xc7\xf6\xbc\xf6\xb8\xb7", "\xed\x98\x84\xec\x88\x98\xeb\xa7\x89",      // 현수막, a banner
        "\xbb\xa1\xb7\xa7\xc1\xd9", "\xeb\xb9\xa8\xeb\x9e\xab\xec\xa4\x84",  // 빨랫줄, washing on a line (S. 25.12)
    };
    for (const char* w : kWords)
        if (n.find(w) != std::string::npos) return true;
    const std::string bare = bareName(file);
    for (const char* w : {"\xc3\xb5" "1", "\xc3\xb5" "2", "\xec\xb2\x9c" "1", "\xec\xb2\x9c" "2"})  // 천1, 천2: Al De Baran's cloths
        if (bare == w) return true;
    return false;
}

// What is no plant by its name but has leaves (S. 27.12).
LeafRule leafRule(const std::string& file) {
    const std::string n = bareName(file);
    struct Own {
        const char* name[2];
        LeafRule rule;
    };
    static const Own kOwn[] = {
        {{"\xc7\xd8\xba\xaf\xb0\xa1_\xc6\xc4\xb6\xf3\xbc\xd6", "\xed\x95\xb4\xeb\xb3\x80\xea\xb0\x80_\xed\x8c\x8c\xeb\x9d\xbc\xec\x86\x94"}, {0.028f, 0.0f, 0.0f}},  // 해변가_파라솔, Comodo's tables
        {{"\xbf\xf2\xb9\xdf\xb6\xf3-\xb4\xf8\xc0\xfc\xc0\xd4\xb1\xb8", "\xec\x9b\x80\xeb\xb0\x9c\xeb\x9d\xbc-\xeb\x8d\x98\xec\xa0\x84\xec\x9e\x85\xea\xb5\xac"}, {0.02f, 0.0f, 0.6f}},  // 움발라-던전입구, the face with leaves for hair
        {{"\xbf\xa9\xb0\xfc\xb3\xaa\xb9\xb5\xc0\xd9", "\xec\x97\xac\xea\xb4\x80\xeb\x82\x98\xeb\xad\x87\xec\x9e\x8e"}, {0.12f, 0.0f, 0.6f}},  // 여관나뭇잎, the crowns laid on bare trees at Rachel's temple: they go whole
        {{"\xc8\xd6\xb0\xd6_\xbf\xfe\xb5\xf9" "02", "\xed\x9c\x98\xea\xb2\x94_\xec\x9b\xa8\xeb\x94\xa9" "02"}, {0.05f, 0.0f, 0.6f}},  // 휘겔_웨딩02, flowers and ribbons on a column
        {{"\xc0\xcf\xba\xbb_\xba\xd0\xc0\xe7", "\xec\x9d\xbc\xeb\xb3\xb8_\xeb\xb6\x84\xec\x9e\xac"}, {0.03f, 0.2f, 0.0f}},  // 일본_분재, a bonsai
        {{"\xc8\xd6\xb0\xd6_\xba\xd0\xbc\xf6" "01", "\xed\x9c\x98\xea\xb2\x94_\xeb\xb6\x84\xec\x88\x98" "01"}, {0.03f, 0.65f, 0.0f}},  // 휘겔_분수01, the flowers on Hugel's fountain
        {{"\xc0\xe5\xbd\xc4\xb2\xc9", "\xec\x9e\xa5\xec\x8b\x9d\xea\xbd\x83"}, {0.10f, 0.0f, 0.6f}},  // 장식꽃, a great flower set on another's leaves
        {{"\xb9\xfa\xc5\xeb", "\xeb\xb2\x8c\xed\x86\xb5"}, {0.05f, 0.0f, 0.0f}},  // 벌통, a beehive on a stick with leaves (S. 01.01)
    };
    for (const Own& o : kOwn)
        for (const char* w : o.name)
            if (n.rfind(w, 0) == 0) return o.rule;
    // 필드나무01 and 02, the crowns of the firs round Einbroch: put on 03, a bare trunk, one over another (S. 01.01)
    for (const char* w : {"\xc7\xca\xb5\xe5\xb3\xaa\xb9\xab" "01", "\xed\x95\x84\xeb\x93\x9c\xeb\x82\x98\xeb\xac\xb4" "01",
                          "\xc7\xca\xb5\xe5\xb3\xaa\xb9\xab" "02", "\xed\x95\x84\xeb\x93\x9c\xeb\x82\x98\xeb\xac\xb4" "02"})
        if (n == w) return {0.0f, 0.0f, 0.0f, false, true};
    for (const char* w : {"\xc8\xad\xba\xd0", "\xed\x99\x94\xeb\xb6\x84"})  // 화분, a flower pot (S. 27.12, Juno's)
        if (n.find(w) != std::string::npos) return {0.04f, 0.35f, 0.0f};  // its feet stand
    // low grass and flowers have no wood: a blade without see-through texture bends as well (S. 27.12, Rachel's white ones)
    if (n.find("\xb9\xe7") == std::string::npos && n.find("\xeb\xb0\xad") == std::string::npos)
        for (const char* w : {"\xc7\xae", "\xed\x92\x80", "\xb2\xc9", "\xea\xbd\x83"})  // 풀, 꽃; not 밭, a bed with its fence
            if (n.find(w) != std::string::npos) return {0.0f, 0.0f, 0.0f, true};
    if (isVineModel(file)) return {0.04f, 0.0f, 0.0f};  // a creeper on the ground (S. 27.12, Rachel's): none of it hangs
    return {};
}

bool isVineModel(const std::string& file) {
    const std::string n = bareName(file);
    for (const char* w : {"\xb1\xe2\xb5\xd5", "\xea\xb8\xb0\xeb\x91\xa5",   // 기둥, a pillar
                          "\xc0\xcc\xb5\xbf", "\xec\x9d\xb4\xeb\x8f\x99"})  // 이동, walked upon
        if (n.find(w) != std::string::npos) return false;
    for (const char* w : {"\xb3\xd5\xc4\xf0", "\xeb\x84\x9d\xec\xbf\xa8",   // 넝쿨, a vine, and how else they spelt it
                          "\xb3\xd5\xb1\xbc", "\xeb\x84\x9d\xea\xb5\xb4",
                          "\xb5\xa2\xc4\xf0", "\xeb\x8d\xa9\xec\xbf\xa8",
                          "\xb5\xa2\xb1\xbc", "\xeb\x8d\xa9\xea\xb5\xb4"})
        if (n.find(w) != std::string::npos) return true;
    return false;
}

bool isBridgeModel(const std::string& file) {
    const std::string n = bareName(file);
    for (const auto& [bridge, ladder] : {std::pair{"\xb4\xd9\xb8\xae", "\xbb\xe7\xb4\xd9\xb8\xae"},
                                         std::pair{"\xeb\x8b\xa4\xeb\xa6\xac", "\xec\x82\xac\xeb\x8b\xa4\xeb\xa6\xac"}})
        if (n.find(bridge) != std::string::npos && n.find(ladder) == std::string::npos) return true;
    return false;
}

// A plant that stands on the ground, by its file's name (the folder does not count: 나무잡초꽃 holds rocks too).
bool isPlantModel(const std::string& file) {
    const std::string n = bareName(file);
    if (leafRule(file).soft > 0.0f) return true;
    static const char* const kNot[] = {
        "\xb1\xd7\xb8\xa9", "\xea\xb7\xb8\xeb\xa6\x87",  // 그릇, a bowl
        "\xc0\xfc\xb8\xc1\xb4\xeb", "\xec\xa0\x84\xeb\xa7\x9d\xeb\x8c\x80",  // 전망대, a lookout
        "\xc1\xd6\xb7\xc5", "\xec\xa3\xbc\xeb\xa0\xb4",  // 주렴, a bead curtain
        "\xc5\xd7\xc0\xcc\xba\xed", "\xed\x85\x8c\xec\x9d\xb4\xeb\xb8\x94",  // 테이블, a table
        "\xbd\xc4\xc5\xb9", "\xec\x8b\x9d\xed\x83\x81",  // 식탁, a table
        "\xc3\xa5\xb2\xc9\xc0\xcc", "\xec\xb1\x85\xea\xbd\x83\xec\x9d\xb4",  // 책꽃이, a bookcase
        "\xc5\xeb\xb3\xaa\xb9\xab", "\xed\x86\xb5\xeb\x82\x98\xeb\xac\xb4",  // 통나무, a log
        "\xc3\xd0\xba\xd2", "\xec\xb4\x9b\xeb\xb6\x88",  // 촛불, a candle
        "\xb0\xf8\xc1\xdf", "\xea\xb3\xb5\xec\xa4\x91",  // 공중, Yggdrasil, walked upon
        "\xc5\xab\xb3\xaa\xb9\xab", "\xed\x81\xb0\xeb\x82\x98\xeb\xac\xb4",  // 큰나무, the great tree, the same
        "\xbb\xf9", "\xec\x83\x98",  // 샘, a spring
        "\xbf\xa9\xb0\xfc", "\xec\x97\xac\xea\xb4\x80",  // 여관, an inn's
        "\xb9\xd9\xb4\xda", "\xeb\xb0\x94\xeb\x8b\xa5",  // 바닥, on the floor
        "\xba\xae", "\xeb\xb2\xbd",  // 벽, on a wall
        "\xb1\xe2\xb5\xd5", "\xea\xb8\xb0\xeb\x91\xa5",  // 기둥, a pillar
        "\xb9\xde\xc4\xa7", "\xeb\xb0\x9b\xec\xb9\xa8",  // 받침, a stand
        "\xbb\xf3\xc0\xda", "\xec\x83\x81\xec\x9e\x90",  // 상자, a box
        "\xc1\xb6\xb0\xa2", "\xec\xa1\xb0\xea\xb0\x81",  // 조각, a piece
        "\xc0\xc7\xc0\xda", "\xec\x9d\x98\xec\x9e\x90",  // 의자, a chair
        "\xb9\xd8\xb5\xd5", "\xeb\xb0\x91\xeb\x91\xa5",  // 밑둥, a stump
        "\xb5\xee\xb0\xc9", "\xeb\x93\xb1\xea\xb1\xb8",  // 등걸, a stump
        "\xbb\xd1\xb8\xae", "\xeb\xbf\x8c\xeb\xa6\xac",  // 뿌리, roots
        "\xc1\xd9\xb1\xe2", "\xec\xa4\x84\xea\xb8\xb0",  // 줄기, a trunk
        "\xbf\xef\xc5\xb8\xb8\xae", "\xec\x9a\xb8\xed\x83\x80\xeb\xa6\xac",  // 울타리, a fence
        "\xb4\xd9\xb8\xae", "\xeb\x8b\xa4\xeb\xa6\xac",  // 다리, a bridge
        "\xc8\xad\xba\xd0", "\xed\x99\x94\xeb\xb6\x84",  // 화분, a pot
        "\xc0\xe5\xbd\xc4", "\xec\x9e\xa5\xec\x8b\x9d",  // 장식, an ornament
        "\xb4\xf5\xb9\xcc", "\xeb\x8d\x94\xeb\xaf\xb8",  // 더미, a heap
        "\xb0\xa1\xb7\xce\xb5\xee", "\xea\xb0\x80\xeb\xa1\x9c\xeb\x93\xb1",  // 가로등, a street lamp
        "\xbf\xac\xb2\xc9", "\xec\x97\xb0\xea\xbd\x83",  // 연꽃, a lotus, on water
        "\xb0\xa3\xc6\xc7", "\xea\xb0\x84\xed\x8c\x90",  // 간판, a sign
        "street", "pot", "box", "prop", "cut", "bot", "fence", "lotus",
    };
    for (const char* w : kNot)
        if (n.find(w) != std::string::npos) return false;
    static const char* const kPlants[] = {
        "\xb4\xfd\xba\xd2", "\xeb\x8d\xa4\xeb\xb6\x88",  // 덤불, a bush
        "\xb4\xfd\xba\xed", "\xeb\x8d\xa4\xeb\xb8\x94",  // 덤블, the same, misspelt (Juno, Eclage)
        "\xc7\xae", "\xed\x92\x80",  // 풀, grass
        "\xb0\xa5\xb4\xeb", "\xea\xb0\x88\xeb\x8c\x80",  // 갈대, reeds
        "\xb3\xaa\xb9\xb5\xc0\xd9", "\xeb\x82\x98\xeb\xad\x87\xec\x9e\x8e",  // 나뭇잎, leaves
        "\xb3\xaa\xb9\xab\xc0\xd9", "\xeb\x82\x98\xeb\xac\xb4\xec\x9e\x8e",  // 나무잎, leaves
        "\xbe\xdf\xc0\xda\xbc\xf6", "\xec\x95\xbc\xec\x9e\x90\xec\x88\x98",  // 야자수, a palm
        "\xba\xa2\xb2\xc9", "\xeb\xb2\x9a\xea\xbd\x83",  // 벚꽃, cherry blossom
        "\xb9\xfe\xb2\xc9", "\xeb\xb2\x97\xea\xbd\x83",  // 벗꽃, the same, misspelt
        "\xb9\xfe\xb3\xaa\xb9\xab", "\xeb\xb2\x97\xeb\x82\x98\xeb\xac\xb4",  // 벗나무, a cherry tree
        "\xbc\xd2\xb3\xaa\xb9\xab", "\xec\x86\x8c\xeb\x82\x98\xeb\xac\xb4",  // 소나무, a pine
        "\xc4\xa7\xbf\xb1\xbc\xf6", "\xec\xb9\xa8\xec\x97\xbd\xec\x88\x98",  // 침엽수, a conifer
        "\xb9\xf6\xb5\xe5\xb3\xaa\xb9\xab", "\xeb\xb2\x84\xeb\x93\x9c\xeb\x82\x98\xeb\xac\xb4",  // 버드나무, a willow
        "\xb4\xeb\xb3\xaa\xb9\xab", "\xeb\x8c\x80\xeb\x82\x98\xeb\xac\xb4",  // 대나무, bamboo
        "\xc7\xd8\xc3\xca", "\xed\x95\xb4\xec\xb4\x88",  // 해초, seaweed
        "\xb2\xc9", "\xea\xbd\x83",  // 꽃, flowers
        "\xb4\xdc\xc7\xb3", "\xeb\x8b\xa8\xed\x92\x8d",  // 단풍, a maple
        "tree", "bush", "plant", "grass", "flower",
    };
    for (const char* w : kPlants)
        if (n.find(w) != std::string::npos) return true;
    // 나무 is a tree and also "wooden": a tree's name ends there, but for a number
    for (const char* w : {"\xb3\xaa\xb9\xab", "\xeb\x82\x98\xeb\xac\xb4"}) {
        const usize at = n.rfind(w);
        if (at == std::string::npos) continue;
        usize i = at + std::char_traits<char>::length(w);
        while (i < n.size() && (n[i] == ' ' || n[i] == '_' || n[i] == '-')) ++i;
        if (i + 1 < n.size() && n[i] >= 'a' && n[i] <= 'z' && n[i + 1] >= '0' && n[i + 1] <= '9') ++i;  // a01
        while (i < n.size() && ((n[i] >= '0' && n[i] <= '9') || n[i] == '_')) ++i;
        if (i == n.size()) return true;
    }
    return false;
}

// A thing that hangs by its top and swings as a whole: Comodo's lanterns (해변가_등1; 등기둥 is the pole).
bool isHangingModel(const std::string& file) {
    const std::string n = bareName(file);
    for (const char* w : {"\xc7\xd8\xba\xaf\xb0\xa1_\xb5\xee" "1", "\xed\x95\xb4\xeb\xb3\x80\xea\xb0\x80_\xeb\x93\xb1" "1"})
        if (n == w) return true;
    return false;
}

void stillCloth(std::vector<ClothVertex>& verts) {
    for (ClothVertex& v : verts) v.abgr = 0x00808080u;
}

std::vector<ClothSheet> findCloth(const std::vector<ClothVertex>& verts, const std::vector<u32>& idx, f32 down) {
    std::vector<ClothSheet> out;
    const usize nt = idx.size() / 3;
    if (nt == 0) return out;
    // the pieces: triangles that share a corner
    std::vector<usize> parent(nt);
    std::iota(parent.begin(), parent.end(), usize{0});
    const auto find = [&](usize i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::map<std::tuple<i64, i64, i64>, usize> at;
    for (usize t = 0; t < nt; ++t)
        for (usize k = 0; k < 3; ++k) {
            const ClothVertex& v = verts[idx[t * 3 + k]];
            const auto key = std::make_tuple(std::llround(static_cast<f64>(v.x) * 50.0),
                                             std::llround(static_cast<f64>(v.y) * 50.0),
                                             std::llround(static_cast<f64>(v.z) * 50.0));
            const auto [it, fresh] = at.emplace(key, t);
            if (!fresh) parent[find(t)] = find(it->second);
        }
    std::map<usize, std::vector<usize>> pieces;
    for (usize t = 0; t < nt; ++t) pieces[find(t)].push_back(t);

    f32 largest = 0.0f;
    for (auto& [root, tris] : pieces) {
        if (tris.size() > 200) continue;
        // the way it faces: its largest triangle's; the sum of all says which side is out (a sheet drawn from both
        // sides has none)
        f32 best = 0.0f, n[3] = {0, 0, 0}, sum[3] = {0, 0, 0}, longest = 0.0f, total = 0.0f;
        for (const usize t : tris) {
            const ClothVertex &a = verts[idx[t * 3]], &b = verts[idx[t * 3 + 1]], &c = verts[idx[t * 3 + 2]];
            const f32 e1[3] = {b.x - a.x, b.y - a.y, b.z - a.z}, e2[3] = {c.x - a.x, c.y - a.y, c.z - a.z};
            const f32 cr[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                               e1[0] * e2[1] - e1[1] * e2[0]};
            const f32 area = std::sqrt(cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2]);
            longest = std::max({longest, std::hypot(e1[0], e1[1], e1[2]), std::hypot(e2[0], e2[1], e2[2]),
                                std::hypot(c.x - b.x, c.y - b.y, c.z - b.z)});
            sum[0] += a.nx * area, sum[1] += a.ny * area, sum[2] += a.nz * area;
            total += area;
            if (area > best) best = area, n[0] = cr[0] / area, n[1] = cr[1] / area, n[2] = cr[2] / area;
        }
        const f32 whole = std::hypot(sum[0], sum[1], sum[2]);
        if (whole > 0.7f * total)  // seen from one side: a cloth modelled with folds faces the mean way
            for (int i = 0; i < 3; ++i) n[i] = sum[i] / whole;
        const f32 level = std::hypot(n[0], n[2]);
        if (best <= 0.0f || level < 0.85f) continue;  // lies or leans: not hanging
        ClothSheet s;
        s.dirX = n[0] / level, s.dirZ = n[2] / level;
        if (s.dirX * sum[0] + s.dirZ * sum[2] < 0.0f) s.dirX = -s.dirX, s.dirZ = -s.dirZ;
        f32 lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};  // across, down, through
        for (const usize t : tris)
            for (usize k = 0; k < 3; ++k) {
                const ClothVertex& v = verts[idx[t * 3 + k]];
                const f32 q[3] = {v.x * -s.dirZ + v.z * s.dirX, v.y * down, v.x * n[0] + v.y * n[1] + v.z * n[2]};
                for (int i = 0; i < 3; ++i) lo[i] = std::min(lo[i], q[i]), hi[i] = std::max(hi[i], q[i]);
            }
        s.width = hi[0] - lo[0], s.height = hi[1] - lo[1];
        if (s.height <= 0.0f || hi[2] - lo[2] > 0.2f * std::min(s.width, s.height)) continue;  // a pole, a box
        if (std::min(s.width, s.height) < 0.12f * std::max(s.width, s.height)) continue;       // a rod, a rope
        s.top = lo[1] * down;
        s.longest = longest;
        s.tris = std::move(tris);
        largest = std::max(largest, s.width * s.height);
        out.push_back(std::move(s));
    }
    std::erase_if(out, [largest](const ClothSheet& s) { return s.width * s.height < 0.25f * largest; });  // fittings
    return out;
}

namespace {
// Each of the triangles into n * n, the new points at the end of `verts`; their places in `idx` filled, the rest appended.
void cutCloth(std::vector<ClothVertex>& verts, std::vector<u32>& idx, const std::vector<usize>& tris, usize n) {
    std::vector<u32> grid;
    for (const usize t : tris) {
        const ClothVertex c[3] = {verts[idx[t * 3]], verts[idx[t * 3 + 1]], verts[idx[t * 3 + 2]]};
        grid.clear();
        for (usize i = 0; i <= n; ++i)  // rows from corner 0 to the edge 1-2
            for (usize j = 0; j <= i; ++j) {
                const f32 w1 = static_cast<f32>(i - j) / static_cast<f32>(n), w2 = static_cast<f32>(j) / static_cast<f32>(n);
                const f32 w0 = static_cast<f32>(n - i) / static_cast<f32>(n);
                ClothVertex v = c[0];
                const auto mix = [&](f32 ClothVertex::*m) { v.*m = c[0].*m * w0 + c[1].*m * w1 + c[2].*m * w2; };
                for (f32 ClothVertex::*m : {&ClothVertex::x, &ClothVertex::y, &ClothVertex::z, &ClothVertex::u,
                                            &ClothVertex::v, &ClothVertex::nx, &ClothVertex::ny, &ClothVertex::nz,
                                            &ClothVertex::tx, &ClothVertex::ty, &ClothVertex::tz})
                    mix(m);
                grid.push_back(static_cast<u32>(verts.size()));
                verts.push_back(v);
            }
        bool first = true;
        const auto tri = [&](u32 a, u32 b, u32 d) {
            if (first) idx[t * 3] = a, idx[t * 3 + 1] = b, idx[t * 3 + 2] = d, first = false;
            else idx.insert(idx.end(), {a, b, d});
        };
        const auto g = [&](usize i, usize j) { return grid[i * (i + 1) / 2 + j]; };
        for (usize i = 0; i < n; ++i)
            for (usize j = 0; j <= i; ++j) {
                tri(g(i, j), g(i + 1, j), g(i + 1, j + 1));
                if (j < i) tri(g(i, j), g(i + 1, j + 1), g(i, j + 1));
            }
    }
}
}  // namespace

void swayCloth(std::vector<ClothVertex>& verts, std::vector<u32>& idx, const ClothSheet& sheet, f32 down) {
    if (sheet.height <= 0.0f) return;
    int cuts = 0;  // each halves the edges
    for (f32 e = sheet.longest; cuts < 4 && e > sheet.height / 7.0f; e *= 0.5f) ++cuts;
    while (cuts > 0 && (sheet.tris.size() << (2 * cuts)) > 2048) --cuts;
    const usize n = usize{1} << cuts;
    const u32 way = byteOf(sheet.dirX * 0.5f + 0.5f) | (0x80u << 8) | (byteOf(sheet.dirZ * 0.5f + 0.5f) << 16);
    const f32 reach = std::min(0.2f * sheet.height, kSwayReach) / kSwayReach;
    const usize from = verts.size();
    cutCloth(verts, idx, sheet.tris, n);
    for (usize i = from; i < verts.size(); ++i) {
        const f32 deep = std::clamp((verts[i].y - sheet.top) * down / sheet.height, 0.0f, 1.0f);
        verts[i].abgr = way | (byteOf(reach * deep * std::sqrt(deep)) << 24);
    }
}

int swayModel(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches, f32 down) {
    const std::vector<ClothSheet> sheets = findCloth(verts, idx, down);
    if (sheets.empty()) return 0;
    std::vector<u32> out;
    for (auto& [start, count] : batches) {
        std::vector<u32> part(idx.begin() + start, idx.begin() + start + count);
        for (const ClothSheet& s : sheets) {
            ClothSheet here = s;
            here.tris.clear();
            for (const usize t : s.tris)
                if (t * 3 >= start && t * 3 < static_cast<usize>(start) + count) here.tris.push_back(t - start / 3);
            if (!here.tris.empty()) swayCloth(verts, part, here, down);
        }
        start = static_cast<u32>(out.size());
        count = static_cast<u32>(part.size());
        out.insert(out.end(), part.begin(), part.end());
    }
    idx = std::move(out);
    return static_cast<int>(sheets.size());
}

void splitLeaves(const std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<PlantRun>& runs) {
    std::vector<u32> out;
    out.reserve(idx.size());
    std::vector<PlantRun> cut;
    for (usize r = 0; r < runs.size(); ++r) {
        const PlantRun& run = runs[r];
        const usize nt = run.count / 3;
        std::vector<char> leaf(nt, 0);
        if (run.clear && run.clear->size() == static_cast<usize>(kLeafMask) * kLeafMask) {
            // the pieces: triangles that share a corner, on the texture too (a leaf may touch the bark)
            std::vector<usize> parent(nt);
            std::iota(parent.begin(), parent.end(), usize{0});
            const auto find = [&](usize i) {
                while (parent[i] != i) i = parent[i] = parent[parent[i]];
                return i;
            };
            std::map<std::tuple<i64, i64, i64, i64, i64>, usize> at;
            std::vector<u32> clear(nt, 0), all(nt, 0);
            for (usize t = 0; t < nt; ++t) {
                const ClothVertex* v[3];
                for (usize k = 0; k < 3; ++k) {
                    v[k] = &verts[idx[run.start + t * 3 + k]];
                    const auto key = std::make_tuple(std::llround(static_cast<f64>(v[k]->x) * 50.0),
                                                     std::llround(static_cast<f64>(v[k]->y) * 50.0),
                                                     std::llround(static_cast<f64>(v[k]->z) * 50.0),
                                                     std::llround(static_cast<f64>(v[k]->u) * 500.0),
                                                     std::llround(static_cast<f64>(v[k]->v) * 500.0));
                    const auto [it, fresh] = at.emplace(key, t);
                    if (!fresh) parent[find(t)] = find(it->second);
                }
                constexpr int kSteps = 9;
                for (int i = 1; i < kSteps; ++i)
                    for (int j = 1; i + j < kSteps; ++j) {
                        const f32 a = static_cast<f32>(i) / kSteps, b = static_cast<f32>(j) / kSteps, q = 1.0f - a - b;
                        const auto texel = [](f32 x) {
                            return std::min(static_cast<int>((x - std::floor(x)) * static_cast<f32>(kLeafMask)), kLeafMask - 1);
                        };
                        const int x = texel(v[0]->u * a + v[1]->u * b + v[2]->u * q);
                        const int y = texel(v[0]->v * a + v[1]->v * b + v[2]->v * q);
                        clear[t] += (*run.clear)[static_cast<usize>(y * kLeafMask + x)] ? 1u : 0u;
                        ++all[t];
                    }
            }
            std::vector<u32> pieceClear(nt, 0), pieceAll(nt, 0);
            for (usize t = 0; t < nt; ++t) pieceClear[find(t)] += clear[t], pieceAll[find(t)] += all[t];
            for (usize t = 0; t < nt; ++t) leaf[t] = pieceClear[find(t)] * 12 > pieceAll[find(t)];  // over a twelfth
        }
        for (const char kind : {char{0}, char{1}}) {
            PlantRun p{static_cast<u32>(out.size()), 0, run.clear, kind != 0, r};
            for (usize t = 0; t < nt; ++t)
                if (leaf[t] == kind) out.insert(out.end(), idx.begin() + run.start + t * 3, idx.begin() + run.start + t * 3 + 3);
            p.count = static_cast<u32>(out.size()) - p.start;
            if (p.count) cut.push_back(p);
        }
    }
    idx = std::move(out);
    runs = std::move(cut);
}

namespace {
struct P3 {
    f32 x, y, z;
};
P3 sub(const P3& a, const P3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
f32 dot(const P3& a, const P3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// The square of the distance from a point to a triangle.
f32 toTriangle2(const P3& p, const P3& a, const P3& b, const P3& c) {
    const P3 ab = sub(b, a), ac = sub(c, a), ap = sub(p, a);
    const f32 d00 = dot(ab, ab), d01 = dot(ab, ac), d11 = dot(ac, ac), d20 = dot(ap, ab), d21 = dot(ap, ac);
    const f32 den = d00 * d11 - d01 * d01;
    if (den > 1e-9f) {
        const f32 v = (d11 * d20 - d01 * d21) / den, w = (d00 * d21 - d01 * d20) / den;
        if (v >= 0.0f && w >= 0.0f && v + w <= 1.0f) {
            const P3 q{ap.x - ab.x * v - ac.x * w, ap.y - ab.y * v - ac.y * w, ap.z - ab.z * v - ac.z * w};
            return dot(q, q);
        }
    }
    const auto edge = [&p](const P3& s, const P3& e) {
        const P3 d = sub(e, s), o = sub(p, s);
        const f32 l = dot(d, d), t = l > 1e-12f ? std::clamp(dot(o, d) / l, 0.0f, 1.0f) : 0.0f;
        const P3 q{o.x - d.x * t, o.y - d.y * t, o.z - d.z * t};
        return dot(q, q);
    };
    return std::min({edge(a, b), edge(b, c), edge(c, a)});
}
}  // namespace

void thickenCrown(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<PlantRun>& runs) {
    f32 lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f}, bottom = 1e30f, top = -1e30f;
    u32 leaves = 0;
    for (const PlantRun& r : runs)
        for (u32 i = r.start; i < r.start + r.count; ++i) {
            const ClothVertex& v = verts[idx[i]];
            bottom = std::min(bottom, v.y), top = std::max(top, v.y);
            if (!r.leaf) continue;
            ++leaves;
            const f32 q[3] = {v.x, v.y, v.z};
            for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], q[k]), hi[k] = std::max(hi[k], q[k]);
        }
    if (!leaves || leaves > 6000 || top - bottom < 20.0f) return;  // no crown, one full enough, or a bush
    const f32 c[3] = {(lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f};
    const f32 turn = 0.38f, cs = std::cos(turn), sn = std::sin(turn), in = 0.86f;
    std::vector<u32> out;
    out.reserve(idx.size() + leaves);
    std::unordered_map<u32, u32> copyOf;
    for (PlantRun& r : runs) {
        const u32 start = static_cast<u32>(out.size());
        out.insert(out.end(), idx.begin() + r.start, idx.begin() + r.start + r.count);  // the outer ones first: they hide the rest
        if (r.leaf)
            for (u32 i = r.start; i < r.start + r.count; ++i) {
                const auto [it, fresh] = copyOf.try_emplace(idx[i], static_cast<u32>(verts.size()));
                if (fresh) {
                    ClothVertex v = verts[idx[i]];
                    const auto spin = [&](f32& x, f32& z) {
                        const f32 a = x * cs - z * sn;
                        z = x * sn + z * cs;
                        x = a;
                    };
                    v.x -= c[0], v.z -= c[2];
                    spin(v.x, v.z), spin(v.nx, v.nz), spin(v.tx, v.tz);
                    v.x = c[0] + v.x * in, v.z = c[2] + v.z * in, v.y = c[1] + (v.y - c[1]) * in;
                    verts.push_back(v);
                }
                out.push_back(it->second);
            }
        r.start = start;
        r.inner = r.leaf ? r.count : 0;
        r.count = static_cast<u32>(out.size()) - start;
    }
    idx = std::move(out);
}

void swayPlant(std::vector<ClothVertex>& verts, const std::vector<u32>& idx, const std::vector<PlantRun>& runs, f32 down,
               const LeafRule& own) {
    if (verts.empty()) return;
    f32 lo = 1e30f, hi = -1e30f;
    for (const ClothVertex& v : verts) lo = std::min(lo, -v.y * down), hi = std::max(hi, -v.y * down);
    const f32 tall = hi - lo;
    for (ClothVertex& v : verts) v.abgr = 0;  // still
    if (tall < 0.5f) return;
    enum : char { None, Leaf, Wood };
    std::vector<char> kind(verts.size(), None);
    std::vector<u32> wood;
    bool leaves = false;
    for (const PlantRun& r : runs)
        for (u32 i = r.start; i < r.start + r.count; ++i) {
            char& k = kind[idx[i]];
            k = std::max(k, static_cast<char>(r.leaf ? Leaf : Wood));  // shared by both: the wood holds it
            if (r.leaf) leaves = true;
            else wood.push_back(idx[i]);
        }
    // a tree's leaves go 1.5 % of its height aside, a tuft of grass 6 %
    const f32 soft = own.soft > 0.0f ? own.soft : 0.06f - 0.045f * std::clamp((tall - 15.0f) / 45.0f, 0.0f, 1.0f);
    const auto mark = [](ClothVertex& v, f32 bend, f32 shake) {
        const u32 a = byteOf(bend / kSwayReach), r = byteOf(shake / kSwayReach);
        v.abgr = r | (std::max(a, r ? 1u : 0u) << 24);
    };
    // how little light gets there, 1 = the least (sway.sh plantLight)
    const auto dim = [](ClothVertex& v, f32 k) {
        v.abgr |= static_cast<u32>(std::clamp(k, 0.0f, 1.0f) * 255.0f + 0.5f) << 16;
    };
    if (wood.empty() || ((!leaves || own.whole) && tall < 20.0f)) {  // no stem to hold on to: from the ground up
        f32 reach = 0.0f;
        for (const ClothVertex& v : verts) reach = std::max(reach, std::hypot(v.x, v.z));
        for (ClothVertex& v : verts) {
            const f32 h = (-v.y * down - lo) / tall;
            if (own.skirt) {  // half as far as a whole tree's leaves (S. 01.01); the green: by its width's scale, some are 7 times as high
                const f32 k = std::hypot(v.x, v.z) / std::max(reach, 0.01f);
                mark(v, 0.65f * k, 0.4f * k);
                v.abgr |= 0x20u << 8;
                dim(v, 0.9f * (1.0f - smooth(0.0f, 0.75f, h)));
                continue;
            }
            mark(v, std::min(soft * tall, 6.0f) * std::max(h * std::sqrt(h), own.hang),
                 std::min(0.4f * soft * tall, 1.0f) * smooth(0.15f, 0.6f, std::hypot(v.x, v.z) / std::max(reach, 0.01f)) *
                     std::max(smooth(0.1f, 0.4f, h), own.hang));
            if (own.hang <= 0.0f) dim(v, 0.9f * (1.0f - smooth(0.0f, 0.75f, h)));  // dark at the root, among its own leaves
        }
        return;
    }
    if (!leaves) return;  // a bare tree
    const auto at = [&](u32 i) { return P3{verts[i].x, verts[i].y, verts[i].z}; };
    std::vector<f32> away(verts.size(), 0.0f);
    f32 farthest = 0.0f, c[3] = {0, 0, 0}, cn = 0.0f;
    for (usize i = 0; i < verts.size(); ++i) {
        if (kind[i] != Leaf) continue;
        f32 d2 = 1e30f;
        for (usize t = 0; t + 2 < wood.size(); t += 3)
            d2 = std::min(d2, toTriangle2(at(static_cast<u32>(i)), at(wood[t]), at(wood[t + 1]), at(wood[t + 2])));
        away[i] = std::sqrt(d2);
        farthest = std::max(farthest, away[i]);
        c[0] += verts[i].x, c[1] += verts[i].y, c[2] += verts[i].z, cn += 1.0f;
    }
    for (f32& q : c) q /= std::max(cn, 1.0f);
    f32 wide = 0.01f, high = 0.01f;
    for (usize i = 0; i < verts.size(); ++i)
        if (kind[i] == Leaf)
            wide = std::max(wide, std::hypot(verts[i].x - c[0], verts[i].z - c[2])),
            high = std::max(high, std::fabs(verts[i].y - c[1]));
    std::vector<f32> deep(own.hang > 0.0f ? verts.size() : 0, 0.0f);  // how far below the top of its run, 1 = the lowest
    if (own.hang > 0.0f)
        for (const PlantRun& r : runs) {
            if (!r.leaf) continue;
            f32 rl = 1e30f, rh = -1e30f;
            for (u32 i = r.start; i < r.start + r.count; ++i)
                rl = std::min(rl, -verts[idx[i]].y * down), rh = std::max(rh, -verts[idx[i]].y * down);
            for (u32 i = r.start; i < r.start + r.count; ++i)
                deep[idx[i]] = (rh + verts[idx[i]].y * down) / std::max(rh - rl, 0.01f);
        }
    const f32 whole = std::max(std::min(0.6f * farthest, 0.2f * tall), 0.1f);
    for (usize i = 0; i < verts.size(); ++i) {
        if (kind[i] != Leaf) continue;
        ClothVertex& v = verts[i];
        const f32 h = (-v.y * down - lo) / tall;
        f32 k = std::max(std::min(away[i] / whole, 1.0f), own.hang > 0.0f ? own.hang * deep[i] : 0.0f);
        if (own.still > 0.0f) k *= smooth(own.still - 0.2f, own.still, h);
        mark(v, std::min(soft * tall, 4.0f) * k, std::min(0.6f * soft * tall, 1.2f) * k);
        // The crown is lit as one round body, not as the flat sheets it is made of (S. 25.12 «деревьям тоже не хватает
        // объёма»): light on the sun's side and above, dark beneath.
        if (tall < 20.0f || own.soft > 0.0f) continue;
        // and no light gets into its middle or under it (S. 26.12 «и листве на деревьях и кустах»)
        const f32 up = -(v.y - c[1]) * down / high, out = std::hypot((v.x - c[0]) / wide, (v.z - c[2]) / wide, up);
        dim(v, (1.0f - smooth(0.15f, 0.85f, out)) * 0.75f + 0.45f * smooth(0.1f, -0.9f, up));
        const f32 d[3] = {v.x - c[0], v.y - c[1], v.z - c[2]}, len = std::hypot(d[0], d[1], d[2]);
        if (len < 0.01f) continue;
        const f32 m = 0.75f * smooth(0.0f, 0.5f, k);
        const f32 n[3] = {v.nx * (1.0f - m) + d[0] / len * m, v.ny * (1.0f - m) + d[1] / len * m,
                          v.nz * (1.0f - m) + d[2] / len * m};
        const f32 l = std::hypot(n[0], n[1], n[2]);
        if (l > 0.05f) v.nx = n[0] / l, v.ny = n[1] / l, v.nz = n[2] / l;
    }
}

namespace {
// A sign that hangs from a bracket (S. 27.12 «вывески должны болтаться от ветра, но не извиваться как листва»).
struct SignRule {
    const char* name[2];  // the file's (cp949, UTF-8)
    const char* tex;      // and a texture it has: other folders have files of the same name
    f32 hook;             // the hook's place, a part of the model's height: what lies wholly below it swings
    bool cut;             // the bracket and the board are on one sheet
    bool only;            // nothing but the triangles of that texture
};
constexpr SignRule kSigns[] = {
    {{"\xb5\xd5\xb1\xd9\xb5\xee", "\xeb\x91\xa5\xea\xb7\xbc\xeb\x93\xb1"}, "rc_wall005", 0.940f, false, false},  // 둥근등, Rachel's lanterns on a wall
    {{"\xb0\xa1\xb7\xce\xb5\xee" "02", "\xea\xb0\x80\xeb\xa1\x9c\xeb\x93\xb1" "02"}, "rachel_light01", 0.785f, false, false},  // 가로등02, the ones on her street lamps
    {{"\xbf\xdc\xba\xce\xb5\xee", "\xec\x99\xb8\xeb\xb6\x80\xeb\x93\xb1"}, "rachel_light01", 1.0f, false, false},  // 외부등, and those alone
    {{"\xc0\xaf\xb3\xeb_\xb9\xab\xb1\xe2\xc1\xa1\xb0\xa3\xc6\xc7", "\xec\x9c\xa0\xeb\x85\xb8_\xeb\xac\xb4\xea\xb8\xb0\xec\xa0\x90\xea\xb0\x84\xed\x8c\x90"}, "w_signboard", 0.900f, false, false},  // 유노_무기점간판, Juno's weapon shop
    {{"\xb0\xa3\xc6\xc7" "2", "\xea\xb0\x84\xed\x8c\x90" "2"}, "ja_wtj2", 0.800f, false, false},  // 간판2, Jawaii
    {{"\xbb\xf3\xc1\xa1\xb0\xa3\xc6\xc7" "02", "\xec\x83\x81\xec\xa0\x90\xea\xb0\x84\xed\x8c\x90" "02"}, "rc_st002", 0.800f, true, false},  // 상점간판02, Rachel
    {{"\xbf\xa9\xb0\xfc\xb0\xa3\xc6\xc7", "\xec\x97\xac\xea\xb4\x80\xea\xb0\x84\xed\x8c\x90"}, "bif_p35", 0.800f, true, false},  // 여관간판, Mora's inn
    {{"xmas_\xbb\xea\xc5\xb8\xb0\xa3\xc6\xc7", "xmas_\xec\x82\xb0\xed\x83\x80\xea\xb0\x84\xed\x8c\x90"}, "santasign_02", 0.730f, false, true},  // xmas_산타간판, Lutie: the plank
    {{"\xb0\xa3\xc6\xc7_\xb5\xb5\xb1\xb8\xc1\xa1", "\xea\xb0\x84\xed\x8c\x90_\xeb\x8f\x84\xea\xb5\xac\xec\xa0\x90"}, "be_tosign", 0.745f, false, false},  // 간판_도구점, Comodo's
    {{"\xb0\xa3\xc6\xc7_\xb9\xab\xb1\xe2\xc1\xa1", "\xea\xb0\x84\xed\x8c\x90_\xeb\xac\xb4\xea\xb8\xb0\xec\xa0\x90"}, "be_wesign", 0.856f, false, false},  // 간판_무기점
    {{"\xb0\xa3\xc6\xc7_\xbb\xf3\xc1\xa1", "\xea\xb0\x84\xed\x8c\x90_\xec\x83\x81\xec\xa0\x90"}, "be_stsign", 0.440f, false, false},  // 간판_상점
    {{"\xb0\xa3\xc6\xc7_\xc1\xd6\xc1\xa1", "\xea\xb0\x84\xed\x8c\x90_\xec\xa3\xbc\xec\xa0\x90"}, "be_basign", 0.737f, false, false},  // 간판_주점
    {{"\xb0\xa3\xc6\xc7_\xc4\xab\xc1\xf6\xb3\xeb", "\xea\xb0\x84\xed\x8c\x90_\xec\xb9\xb4\xec\xa7\x80\xeb\x85\xb8"}, "be_casign", 0.868f, false, false},  // 간판_카지노
    {{"\xb0\xa3\xc6\xc7_\xc4\xab\xc7\xc1\xb6\xf3", "\xea\xb0\x84\xed\x8c\x90_\xec\xb9\xb4\xed\x94\x84\xeb\x9d\xbc"}, "be_kasign", 0.866f, false, false},  // 간판_카프라
    {{"\xb0\xa3\xc6\xc7_\xc8\xc7\xb6\xf3\xb4\xed\xbd\xba", "\xea\xb0\x84\xed\x8c\x90_\xed\x9b\x8c\xeb\x9d\xbc\xeb\x8c\x84\xec\x8a\xa4"}, "be_husign", 0.592f, false, false},  // 간판_훌라댄스
};
const SignRule* signRuleOf(const std::string& bare, const std::vector<std::string>& tex) {
    const SignRule* rule = nullptr;
    for (const SignRule& r : kSigns)
        if ((bare == r.name[0] || bare == r.name[1]) &&
            std::any_of(tex.begin(), tex.end(), [&r](const std::string& t) { return bareName(t) == r.tex; }))
            rule = &r;
    return rule;
}
bool isBalloonName(const std::string& bare) {  // 풍선
    return bare.find("\xc7\xb3\xbc\xb1") != std::string::npos || bare.find("\xed\x92\x8d\xec\x84\xa0") != std::string::npos;
}
}  // namespace

int swaySign(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches,
             const std::vector<std::string>& tex, const std::string& file, f32 down) {
    const std::string n = bareName(file);
    const SignRule* const rule = signRuleOf(n, tex);
    if (!rule || verts.empty()) return 0;
    f32 lo = 1e30f, hi = -1e30f;
    for (const ClothVertex& v : verts) lo = std::min(lo, -v.y * down), hi = std::max(hi, -v.y * down);
    const f32 hook = lo + (hi - lo) * rule->hook, slack = (hi - lo) * 0.004f;
    // It swings off its board: the largest upright triangle's face.
    f32 best = 0.0f, fx = 0.0f, fz = 1.0f;
    std::vector<std::vector<u32>> parts;
    std::vector<std::vector<usize>> swing(batches.size());
    int found = 0;
    for (usize b = 0; b < batches.size(); ++b) {
        parts.emplace_back(idx.begin() + batches[b].first, idx.begin() + batches[b].first + batches[b].second);
        if (rule->only && (b >= tex.size() || bareName(tex[b]) != rule->tex)) continue;
        const std::vector<u32>& p = parts.back();
        // the highest point of each piece (triangles that share a corner): a bar lies partly below the hook
        std::vector<usize> parent(p.size() / 3);
        std::iota(parent.begin(), parent.end(), usize{0});
        const auto find = [&parent](usize i) {
            while (parent[i] != i) i = parent[i] = parent[parent[i]];
            return i;
        };
        std::map<std::tuple<i64, i64, i64>, usize> at;
        for (usize i = 0; i < parent.size() * 3; ++i) {
            const ClothVertex& v = verts[p[i]];
            const auto [it, fresh] = at.emplace(std::make_tuple(std::llround(static_cast<f64>(v.x) * 200.0),
                                                                std::llround(static_cast<f64>(v.y) * 200.0),
                                                                std::llround(static_cast<f64>(v.z) * 200.0)), i / 3);
            if (!fresh) parent[find(i / 3)] = find(it->second);
        }
        std::vector<f32> top(parent.size(), -1e30f);
        for (usize i = 0; i < parent.size() * 3; ++i) top[find(i / 3)] = std::max(top[find(i / 3)], -verts[p[i]].y * down);
        for (usize t = 0; t + 2 < p.size(); t += 3) {
            const ClothVertex &q = verts[p[t]], &r = verts[p[t + 1]], &s = verts[p[t + 2]];
            if (!rule->cut && top[find(t / 3)] > hook + slack) continue;
            const P3 e = sub({r.x, r.y, r.z}, {q.x, q.y, q.z}), g = sub({s.x, s.y, s.z}, {q.x, q.y, q.z});
            const f32 nx = e.y * g.z - e.z * g.y, nz = e.x * g.y - e.y * g.x, level = std::hypot(nx, nz);
            if (level > best) best = level, fx = nx / level, fz = nz / level;
            swing[b].push_back(t / 3);
            ++found;
        }
    }
    if (!found) return 0;
    if (fx + 0.01f * fz < 0.0f) fx = -fx, fz = -fz;
    const bool large = hook - lo > 4.0f * kSwayReach;  // too deep for the fine measure
    const f32 full = (large ? 16.0f : 4.0f) * kSwayReach;
    const u32 way = byteOf(fx * 0.5f + 0.5f) | ((large ? 0xe0u : 0xd0u) << 8) | (byteOf(fz * 0.5f + 0.5f) << 16);
    idx.clear();
    for (usize b = 0; b < parts.size(); ++b) {
        const usize first = verts.size();
        cutCloth(verts, parts[b], swing[b], rule->cut ? usize{8} : usize{1});  // 1: only corners of its own
        for (usize i = first; i < verts.size(); ++i)
            verts[i].abgr = way | (byteOf(std::max(hook + verts[i].y * down, 0.0f) / full) << 24);
        batches[b] = {static_cast<u32>(idx.size()), static_cast<u32>(parts[b].size())};
        idx.insert(idx.end(), parts[b].begin(), parts[b].end());
    }
    return found;
}

bool isSpinningModel(const std::string& file) {
    const std::string n = bareName(file);
    for (const char* w : {"\xbc\xf6\xc1\xa4\xc3\xbc\xba\xed\xb7\xe7" "03", "\xec\x88\x98\xec\xa0\x95\xec\xb2\xb4\xeb\xb8\x94\xeb\xa3\xa8" "03", "\xbc\xf6\xc1\xa4\xc3\xbc\xbf\xbb\xb7\xce" "03", "\xec\x88\x98\xec\xa0\x95\xec\xb2\xb4\xec\x98\x90\xeb\xa1\x9c" "03", "\xbc\xf6\xc1\xa4\xc3\xbc\xc7\xce\xc5\xa9" "03", "\xec\x88\x98\xec\xa0\x95\xec\xb2\xb4\xed\x95\x91\xed\x81\xac" "03"})  // 수정체 블루, 옐로, 핑크
        if (n == w) return true;
    return false;
}

bool isSwingingModel(const std::string& file, const std::vector<std::string>& tex) {
    const std::string n = bareName(file);
    if (n == "\xb9\xfa\xc5\xeb" || n == "\xeb\xb2\x8c\xed\x86\xb5") return true;  // 벌통: the wind has its leaves, it swings itself
    return !(isPlantModel(file) || isFlagModel(file) || isVineModel(file) || isHangingModel(file) || isSpinningModel(file) ||
             isBalloonName(n) || signRuleOf(n, tex) || std::any_of(tex.begin(), tex.end(), isSailTexture));
}

void spinModel(std::vector<ClothVertex>& verts) {
    for (ClothVertex& v : verts) v.abgr = 0xff00f000u;
}

int swayBalloons(std::vector<ClothVertex>& verts, const std::vector<u32>& idx, const std::string& file, f32 down) {
    const std::string n = bareName(file);
    if (!isBalloonName(n)) return 0;
    const usize tris = idx.size() / 3;
    std::vector<usize> parent(tris);
    std::iota(parent.begin(), parent.end(), usize{0});
    const auto find = [&parent](usize i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::map<std::tuple<i64, i64, i64>, usize> at;
    for (usize i = 0; i < tris * 3; ++i) {
        const ClothVertex& v = verts[idx[i]];
        const auto [it, fresh] = at.emplace(std::make_tuple(std::llround(static_cast<f64>(v.x) * 200.0),
                                                            std::llround(static_cast<f64>(v.y) * 200.0),
                                                            std::llround(static_cast<f64>(v.z) * 200.0)), i / 3);
        if (!fresh) parent[find(i / 3)] = find(it->second);
    }
    struct Piece {
        usize tris = 0;
        f32 lo = 1e30f, hi = -1e30f, x = 0.0f, z = 0.0f;
        f32 topX = 0.0f, topZ = 0.0f;  // over its highest corner
    };
    std::map<usize, Piece> pieces;
    f32 lo = 1e30f, hi = -1e30f;
    for (usize i = 0; i < tris * 3; ++i) {
        const ClothVertex& v = verts[idx[i]];
        const f32 h = -v.y * down;
        Piece& p = pieces[find(i / 3)];
        if (h > p.hi) p.hi = h, p.topX = v.x, p.topZ = v.z;
        p.lo = std::min(p.lo, h), p.x += v.x, p.z += v.z;
        if (i % 3 == 0) ++p.tris;
        lo = std::min(lo, h), hi = std::max(hi, h);
    }
    for (ClothVertex& v : verts) v.abgr = 0;
    int found = 0;
    for (const auto& [ball, b] : pieces) {
        if (b.tris < 32 || b.lo < lo + 0.3f * (hi - lo)) continue;  // the pot
        const f32 bx = b.x / static_cast<f32>(b.tris * 3), bz = b.z / static_cast<f32>(b.tris * 3);
        usize string = ball;
        f32 near2 = 1e30f;
        for (const auto& [k, s] : pieces) {
            if (s.tris > 4) continue;
            const f32 d2 = (s.topX - bx) * (s.topX - bx) + (s.topZ - bz) * (s.topZ - bz) + (s.hi - b.lo) * (s.hi - b.lo);
            if (d2 < near2) near2 = d2, string = k;
        }
        const f32 held = string == ball ? lo : pieces[string].lo;
        const u32 own = static_cast<u32>(found * 47 % 256) | 0xff00u;  // each to its own time
        for (usize i = 0; i < tris * 3; ++i) {
            const usize of = find(i / 3);
            if (of != ball && of != string) continue;
            ClothVertex& v = verts[idx[i]];
            const f32 h = of == ball ? b.lo : std::min(-v.y * down, b.lo);  // a balloon goes whole
            v.abgr = own | (byteOf((h - held) / (4.0f * kSwayReach)) << 24);
        }
        ++found;
    }
    return found;
}

int swayVines(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches, f32 down) {
    const std::vector<ClothSheet> sheets = findCloth(verts, idx, down);
    usize tris = 0;
    for (const ClothSheet& s : sheets) tris += s.tris.size();
    if (sheets.empty() || tris * 3 != idx.size() || tris > 64) return 0;  // it creeps on the ground, or is a whole thicket
    std::vector<u32> out;
    for (auto& [start, count] : batches) {
        std::vector<u32> part(idx.begin() + start, idx.begin() + start + count);
        for (const ClothSheet& s : sheets) {
            std::vector<usize> here;
            for (const usize t : s.tris)
                if (t * 3 >= start && t * 3 < static_cast<usize>(start) + count) here.push_back(t - start / 3);
            if (here.empty()) continue;
            const usize first = verts.size();
            cutCloth(verts, part, here, usize{8});
            // along its own sheet: there may be a rock right behind it
            const u32 way = byteOf(s.dirZ * 0.5f + 0.5f) | (0xa0u << 8) | (byteOf(-s.dirX * 0.5f + 0.5f) << 16);
            for (usize i = first; i < verts.size(); ++i) {
                const f32 k = std::clamp((verts[i].y - s.top) * down / std::max(s.height, 0.01f), 0.0f, 1.0f);
                verts[i].abgr = way | (byteOf(0.05f * s.height * k * std::sqrt(std::sqrt(k)) / (4.0f * kSwayReach)) << 24);
            }
        }
        start = static_cast<u32>(out.size());
        count = static_cast<u32>(part.size());
        out.insert(out.end(), part.begin(), part.end());
    }
    idx = std::move(out);
    return static_cast<int>(sheets.size());
}

int swayLamps(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<PlantRun>& runs,
              const std::vector<std::string>& tex, f32 down) {
    using Place = std::tuple<i64, i64, i64>;
    const auto placeOf = [&verts](u32 i) {
        const ClothVertex& v = verts[i];
        return Place(std::llround(static_cast<f64>(v.x) * 50.0), std::llround(static_cast<f64>(v.y) * 50.0),
                     std::llround(static_cast<f64>(v.z) * 50.0));
    };
    struct Lamp {
        f32 x0 = 1e30f, x1 = -1e30f, z0 = 1e30f, z1 = -1e30f, top = -1e30f, hook = -1e30f;
    };
    // the pieces of the lamps' texture: triangles that share a corner
    std::vector<usize> tris;
    for (const PlantRun& r : runs)
        if (r.from < tex.size() && bareName(tex[r.from]) == "tree4_3")
            for (u32 t = r.start; t + 2 < r.start + r.count; t += 3) tris.push_back(t);
    if (tris.empty()) return 0;
    std::vector<usize> parent(tris.size());
    std::iota(parent.begin(), parent.end(), usize{0});
    const auto find = [&parent](usize i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::map<Place, usize> at;
    for (usize i = 0; i < tris.size(); ++i)
        for (usize k = 0; k < 3; ++k) {
            const auto [it, fresh] = at.emplace(placeOf(idx[tris[i] + k]), i);
            if (!fresh) parent[find(i)] = find(it->second);
        }
    std::map<usize, usize> number;
    std::vector<Lamp> lamps;
    std::map<usize, usize> lampOf;  // a triangle's place in idx -> its lamp
    for (usize i = 0; i < tris.size(); ++i) {
        const auto [it, fresh] = number.emplace(find(i), lamps.size());
        if (fresh) lamps.emplace_back();
        lampOf[tris[i]] = it->second;
        Lamp& l = lamps[it->second];
        for (usize k = 0; k < 3; ++k) {
            const ClothVertex& v = verts[idx[tris[i] + k]];
            l.x0 = std::min(l.x0, v.x), l.x1 = std::max(l.x1, v.x), l.z0 = std::min(l.z0, v.z), l.z1 = std::max(l.z1, v.z);
            l.top = std::max(l.top, -v.y * down);
        }
    }
    // the rope over a lamp: what stands upright in its middle and ends at its top
    for (Lamp& l : lamps) l.hook = l.top;
    for (const PlantRun& r : runs) {
        if (r.leaf) continue;
        for (u32 t = r.start; t + 2 < r.start + r.count; t += 3) {
            if (lampOf.count(t)) continue;
            for (usize n = 0; n < lamps.size(); ++n) {
                Lamp& l = lamps[n];
                const f32 cx = (l.x0 + l.x1) * 0.5f, cz = (l.z0 + l.z1) * 0.5f;
                f32 lo = 1e30f, hi = -1e30f, off = 0.0f;
                for (u32 k = 0; k < 3; ++k) {
                    const ClothVertex& v = verts[idx[t + k]];
                    off = std::max(off, std::hypot(v.x - cx, v.z - cz));
                    lo = std::min(lo, -v.y * down), hi = std::max(hi, -v.y * down);
                }
                if (off > 0.25f * (l.x1 - l.x0) || std::fabs(lo - l.top) > 0.4f * (hi - lo) || hi < l.top + 1.0f) continue;
                l.hook = std::max(l.hook, hi);
                lampOf[t] = n;
                break;
            }
        }
    }
    // each on a run of its own, with its own corners
    std::vector<u32> laid;
    laid.reserve(idx.size());
    std::vector<PlantRun> cut;
    for (const PlantRun& r : runs) {
        PlantRun rest = r, hung{0, 0, r.clear, true, r.from};
        std::vector<u32> lampIdx;
        rest.start = static_cast<u32>(laid.size());
        for (u32 t = r.start; t + 2 < r.start + r.count; t += 3) {
            const auto it = lampOf.find(t);
            if (it == lampOf.end()) {
                laid.insert(laid.end(), idx.begin() + t, idx.begin() + t + 3);
                continue;
            }
            const Lamp& l = lamps[it->second];
            for (u32 k = 0; k < 3; ++k) {
                ClothVertex v = verts[idx[t + k]];
                const f32 deep = std::max(l.hook + v.y * down, 0.0f);
                v.abgr = static_cast<u32>(it->second * 37u & 0xffu) | 0x0000ff00u | (byteOf(deep / (4.0f * kSwayReach)) << 24);
                lampIdx.push_back(static_cast<u32>(verts.size()));
                verts.push_back(v);
            }
        }
        rest.count = static_cast<u32>(laid.size()) - rest.start;
        if (rest.count) cut.push_back(rest);
        hung.start = static_cast<u32>(laid.size()), hung.count = static_cast<u32>(lampIdx.size());
        laid.insert(laid.end(), lampIdx.begin(), lampIdx.end());
        if (hung.count) cut.push_back(hung);
    }
    idx = std::move(laid);
    runs = std::move(cut);
    return static_cast<int>(lamps.size());
}

void swayHanging(std::vector<ClothVertex>& verts, f32 down) {
    f32 top = -1e30f;
    for (const ClothVertex& v : verts) top = std::max(top, -v.y * down);
    for (ClothVertex& v : verts)
        v.abgr = 0x0000ff00u | (byteOf((top + v.y * down) / (4.0f * kSwayReach)) << 24);
}

namespace {
// The sails among the ships' textures: each holds planks and ropes as well, so by the place on it.
struct SailRule {
    const char* tex;            // the file's name
    f32 u0, u1, v0, v1;         // the triangles that lie in here
    f32 su = 0.0f, sv = -1.0f;  // and below the line v > su * u + sv
    bool loose = false;         // a pennant: held at u0 alone
};
constexpr SailRule kSails[] = {
    {"al-ship5", -0.01f, 1.01f, 0.44f, 1.01f},                       // Alberta's ship: the canvas (the furled ones rest)
    {"al-ship4", 0.53f, 0.93f, 0.55f, 0.80f},                        // its jibs
    {"al-ship4", 0.53f, 0.93f, 0.88f, 1.01f},
    {"sail", -0.01f, 1.01f, 0.40f, 1.01f, -0.6f, 0.93f},             // Izlude's
    {"beach_sail01", 0.15f, 1.01f, -0.01f, 1.01f},                   // Comodo's boats
    {"russia_ship05", -0.01f, 1.01f, -0.01f, 1.01f},                 // Moscovia's, with the sun
    {"russia_ship04", -0.01f, 1.01f, 0.765f, 1.01f, 0.0f, -1.0f, true},  // its pennant
};
}  // namespace

bool isSailTexture(const std::string& tex) {
    const std::string n = bareName(tex);
    return std::any_of(std::begin(kSails), std::end(kSails), [&](const SailRule& r) { return n == r.tex; });
}

bool isRailTexture(const std::string& tex) { return bareName(tex) == "pron-flo-bloc"; }

int swaySails(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches,
              const std::vector<std::string>& tex) {
    int sails = 0;
    std::vector<std::vector<u32>> parts;
    for (const auto& [start, count] : batches) parts.emplace_back(idx.begin() + start, idx.begin() + start + count);
    using Place = std::tuple<i64, i64, i64>;
    const auto placeOf = [&](u32 i) {
        const ClothVertex& v = verts[i];
        return Place(std::llround(static_cast<f64>(v.x) * 50.0), std::llround(static_cast<f64>(v.y) * 50.0),
                     std::llround(static_cast<f64>(v.z) * 50.0));
    };
    for (const SailRule& rule : kSails)
        for (usize b = 0; b < parts.size() && b < tex.size(); ++b) {
            if (bareName(tex[b]) != rule.tex) continue;
            std::vector<u32>& part = parts[b];
            std::vector<usize> tris;
            for (usize t = 0; t * 3 + 2 < part.size(); ++t) {
                bool in = true;
                for (usize k = 0; k < 3; ++k) {
                    const ClothVertex& v = verts[part[t * 3 + k]];
                    in = in && v.u >= rule.u0 && v.u <= rule.u1 && v.v >= rule.v0 && v.v <= rule.v1 &&
                         v.v > rule.su * v.u + rule.sv;
                }
                if (in) tris.push_back(t);
            }
            // the pieces, each a sail of its own
            std::vector<usize> parent(tris.size());
            std::iota(parent.begin(), parent.end(), usize{0});
            const auto find = [&](usize i) {
                while (parent[i] != i) i = parent[i] = parent[parent[i]];
                return i;
            };
            std::map<Place, usize> at;
            for (usize i = 0; i < tris.size(); ++i)
                for (usize k = 0; k < 3; ++k)
                    if (const auto [it, fresh] = at.emplace(placeOf(part[tris[i] * 3 + k]), i); !fresh)
                        parent[find(i)] = find(it->second);
            std::map<usize, std::vector<usize>> pieces;
            for (usize i = 0; i < tris.size(); ++i) pieces[find(i)].push_back(tris[i]);
            for (const auto& [root, piece] : pieces) {
                // its rim: the edges of one triangle alone (a cloth drawn from both sides counts once)
                std::map<std::pair<Place, Place>, std::pair<int, std::pair<u32, u32>>> edges;
                std::map<std::tuple<Place, Place, Place>, int> seen;
                f32 n[3] = {0, 0, 0}, longest = 0.0f;
                for (const usize t : piece) {
                    Place p[3] = {placeOf(part[t * 3]), placeOf(part[t * 3 + 1]), placeOf(part[t * 3 + 2])};
                    for (usize k = 0; k < 3; ++k) {
                        const ClothVertex &q = verts[part[t * 3 + k]], &w = verts[part[t * 3 + (k + 1) % 3]];
                        longest = std::max(longest, std::hypot(q.x - w.x, q.y - w.y, q.z - w.z));
                    }
                    Place o[3] = {p[0], p[1], p[2]};
                    std::sort(o, o + 3);
                    if (seen[std::make_tuple(o[0], o[1], o[2])]++) continue;
                    const ClothVertex& q = verts[part[t * 3]];
                    const f32 s = q.nx * n[0] + q.ny * n[1] + q.nz * n[2] < 0.0f ? -1.0f : 1.0f;
                    n[0] += q.nx * s, n[1] += q.ny * s, n[2] += q.nz * s;
                    for (usize k = 0; k < 3; ++k) {
                        auto& e = edges[std::minmax(p[k], p[(k + 1) % 3])];
                        ++e.first;
                        e.second = {part[t * 3 + k], part[t * 3 + (k + 1) % 3]};
                    }
                }
                const f32 level = std::hypot(n[0], n[2]);
                if (level < 1e-3f || longest <= 0.0f) continue;  // lies flat: an awning
                std::vector<std::pair<Vec3, Vec3>> rim;
                for (const auto& [key, e] : edges)
                    if (e.first == 1) {
                        const ClothVertex &q = verts[e.second.first], &w = verts[e.second.second];
                        rim.push_back({Vec3{q.x, q.y, q.z}, Vec3{w.x, w.y, w.z}});
                    }
                const auto off = [&rim](const ClothVertex& v) {  // how far from the rim
                    f32 best = 1e30f;
                    for (const auto& [q, w] : rim) {
                        const f32 d[3] = {w.x - q.x, w.y - q.y, w.z - q.z};
                        const f32 dd = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
                        const f32 k = dd > 0.0f ? std::clamp(((v.x - q.x) * d[0] + (v.y - q.y) * d[1] + (v.z - q.z) * d[2]) / dd,
                                                             0.0f, 1.0f) : 0.0f;
                        best = std::min(best, std::hypot(v.x - q.x - d[0] * k, v.y - q.y - d[1] * k, v.z - q.z - d[2] * k));
                    }
                    return best;
                };
                int cuts = 0;
                while (cuts < 4 && (piece.size() << (2 * (cuts + 1))) <= 4096) ++cuts;
                ClothSheet sheet;
                sheet.tris = piece;
                const usize firstNew = verts.size();
                cutCloth(verts, part, sheet.tris, usize{1} << cuts);
                f32 deep = 0.0f;
                std::vector<f32> far(verts.size() - firstNew);
                for (usize i = 0; i < far.size(); ++i) deep = std::max(deep, far[i] = off(verts[firstNew + i]));
                const u32 way = byteOf(n[0] / level * 0.5f + 0.5f) | (0xa0u << 8) | (byteOf(n[2] / level * 0.5f + 0.5f) << 16);
                for (usize i = 0; i < far.size(); ++i) {
                    ClothVertex& v = verts[firstNew + i];
                    const f32 w = rule.loose ? std::clamp((v.u - rule.u0) / (rule.u1 - rule.u0), 0.0f, 1.0f)
                                             : std::sin(1.5708f * std::clamp(far[i] / std::max(deep, 0.01f), 0.0f, 1.0f));
                    v.abgr = way | (byteOf(0.3f * deep * w / (4.0f * kSwayReach)) << 24);
                }
                ++sails;
            }
        }
    if (!sails) return 0;
    idx.clear();
    for (usize b = 0; b < parts.size(); ++b) {
        batches[b] = {static_cast<u32>(idx.size()), static_cast<u32>(parts[b].size())};
        idx.insert(idx.end(), parts[b].begin(), parts[b].end());
    }
    return sails;
}

namespace {
struct CanvasRule {
    const char* tex;            // the file's name
    f32 u0, u1, v0, v1;         // the triangles that lie in here
    // a line of flags runs along u or v (held at both ends); a pennant is held at u0 (which may be the right one); what
    // hangs, at v0; stiff: hangs so too, but swings as a board; solid: not cloth; banner: a pennant that swings as far
    // as a flag of its length; banner v: the same, held at v0; awning: a tent over a window, it rattles; flag v: a banner v
    // that rattles; load: a lantern with its chain, a plate, a string of fish: hangs from its top as one piece, and only
    // what lies wholly in the place counts; beads: strings of them, held at u0, each swings by itself
    enum : char { Tent, LineU, LineV, Pennant, Hang, Stiff, Solid, Banner, BannerV, Awning, FlagV, Load, Beads } kind = Tent;
    f32 hook = -1.0f;           // a load: the v its bracket ends at, if that is on the same sheet
};
constexpr CanvasRule kCanvas[] = {
    {"pron-frm2", -0.01f, 1.01f, 0.61f, 1.01f},    // the stalls of Prontera, Izlude, Alberta: fruit
    {"pron-bak2", -0.01f, 1.01f, 0.61f, 1.01f},    // bread
    {"pron-meatm2", -0.01f, 0.93f, 0.61f, 1.01f},  // meat
    {"pron-fishm1", -0.01f, 0.76f, -0.01f, 0.45f},  // fish
    {"pron-floshp1", -0.01f, 0.83f, -0.01f, 0.56f},  // flowers
    {"pron-floshp2", 0.74f, 1.01f, 0.40f, 1.01f, CanvasRule::LineV},
    {"izld-market7", -0.01f, 1.01f, -0.01f, 1.01f},  // Izlude's market in the middle
    {"izld-market5", -0.01f, 0.50f, 0.67f, 1.01f, CanvasRule::LineU},
    {"izld-market5", 0.75f, 0.99f, 0.67f, 0.87f, CanvasRule::Pennant},
    {"mo-shop1", -0.01f, 0.80f, -0.01f, 1.01f},    // Morroc's carpet sellers
    {"mo-shop2", -0.01f, 0.73f, -0.01f, 0.48f},
    {"mo-shop4", -0.01f, 0.57f, 0.0f, 0.96f, CanvasRule::Hang},  // and what they hung on a rope
    {"morc_mo-shop2", -0.01f, 0.62f, -0.01f, 0.48f},  // the same in the ruins
    // S. 26.12: «тент в пайоне не колышится», «на столбе флаг и элементы», «в моррок руинах», «тенты на домах»
    {"py_tt1", -0.01f, 0.62f, -0.01f, 1.01f},  // Payon's tent
    {"py_tt1", 0.70f, 1.01f, 0.40f, 1.01f},
    {"pay_gan copy", 0.08f, 0.31f, 0.13f, 0.84f, CanvasRule::LineV},   // its shop signs: the cloth between two sticks
    {"pay_gan copy", 0.75f, 0.98f, 0.30f, 1.0f, CanvasRule::LineV},
    {"pay_gan copy", 0.39f, 0.76f, 0.135f, 0.55f, CanvasRule::Hang},  // and the things on strings
    {"pay_gan copy", 0.39f, 0.76f, 0.53f, 0.95f, CanvasRule::Hang},
    {"pay_gan copy", 0.79f, 1.01f, 0.07f, 0.31f, CanvasRule::Hang},
    {"pe_j_01", -0.01f, 1.01f, -0.01f, 1.01f, CanvasRule::LineU},  // its ropes with rags
    {"al-hou-w4", -0.01f, 0.80f, -0.01f, 0.23f},     // the blue awning on Prontera's houses
    {"rct_012", -0.01f, 1.01f, -0.01f, 0.505f},      // Rachel's tool shop: the carpets for a roof
    {"rc_st007", 0.475f, 1.01f, -0.01f, 0.37f, CanvasRule::Awning},  // a shop's awning
    {"rc_st007", 0.88f, 0.49f, 0.64f, 0.99f, CanvasRule::Beads},     // the beads before its front (S. 2027-01-02)
    {"rc_st007", 1.01f, 0.68f, 0.64f, 0.91f, CanvasRule::Beads},     // and in its window
    {"prihouse05", 0.27f, 0.54f, 0.48f, 1.01f, CanvasRule::Awning},  // the awnings on her houses, their sides
    {"prihouse01", 0.88f, 1.01f, 0.24f, 0.44f, CanvasRule::Awning},
    {"prihouse01", 0.29f, 0.64f, -0.01f, 0.14f, CanvasRule::Load},   // the lamp over the door, its chain
    {"prihouse01", 0.81f, 0.95f, -0.01f, 0.30f, CanvasRule::Load},
    {"rc_wall005", 0.84f, 0.92f, 0.70f, 1.01f, CanvasRule::Load},    // the cloister's lanterns
    {"rc_wall005", 0.77f, 0.84f, 0.42f, 0.61f, CanvasRule::Load},
    {"aru_boardws", -0.01f, 0.04f, 0.59f, 0.83f, CanvasRule::Load},  // the signpost's four letters on their chains
    {"aru_boardws", 0.74f, 1.01f, -0.01f, 0.44f, CanvasRule::Load},
    {"aru_boardws02", 0.20f, 1.01f, -0.01f, 0.86f, CanvasRule::Load},
    {"pron-fishm2", -0.01f, 0.20f, 0.62f, 1.01f, CanvasRule::Load},  // the fishmonger's strings of fish
    {"taipepper_01", -0.01f, 1.01f, -0.01f, 1.01f, CanvasRule::Load},  // and of peppers
    {"rc_ob001", -0.01f, 1.01f, -0.01f, 1.01f, CanvasRule::LineU},
    {"tru_mo6 copy", 0.45f, 0.82f, 0.76f, 0.98f},    // the inn's awning and its two signs
    {"tru_mo6 copy", -0.01f, 0.38f, 0.69f, 0.99f, CanvasRule::Stiff},
    {"tru_mo7 copy", -0.01f, 0.48f, 0.45f, 0.82f, CanvasRule::Stiff},
    {"aru_boardws", 0.39f, 0.53f, 0.35f, 0.74f, CanvasRule::Stiff},  // the chain in the eagle's beak
    {"rc_sr005", -0.01f, 0.86f, 0.35f, 1.01f},       // Rachel's stalls, in Morroc's ruins and Veins too
    {"rc_sr055", -0.01f, 0.86f, 0.35f, 1.01f},
    {"rc_st003", -0.01f, 0.925f, 0.30f, 1.01f},
    {"rc_st033", -0.01f, 0.925f, 0.30f, 1.01f},
    {"hg_hunter04", 0.03f, 0.64f, 0.27f, 0.52f, CanvasRule::Stiff},  // Hugel (S. 27.12): what hangs there
    {"hg_misc04", 0.60f, 1.01f, 0.33f, 1.01f, CanvasRule::Stiff},
    {"hg_gate03", 0.38f, 1.0f, 0.40f, 0.68f, CanvasRule::Pennant},
    {"hu_fru03", -0.01f, 0.91f, -0.01f, 0.46f, CanvasRule::Stiff},
    {"hu_bak", 0.59f, 0.83f, 0.39f, 0.61f, CanvasRule::Stiff},
    {"whi_ming10 copy", 0.33f, 0.55f, 0.51f, 0.69f, CanvasRule::Stiff},  // the tavern's mug in its ring
    {"whi_ming10 copy", 0.04f, 0.33f, 0.46f, 0.72f, CanvasRule::Stiff},
    {"whi_jap3 copy", 0.15f, 0.37f, 0.42f, 0.73f, CanvasRule::Stiff},
    {"whi_jap7 copy", 0.02f, 1.01f, 0.13f, 0.33f, CanvasRule::Hang},
    {"whi_jap1 copy", 0.12f, 0.26f, 0.02f, 0.24f, CanvasRule::Hang},
    {"pron-bak1", 0.60f, 0.955f, 0.17f, 0.58f, CanvasRule::Stiff},  // the stalls of Prontera as well
    {"pron-meatm1", 0.68f, 0.98f, 0.42f, 0.69f, CanvasRule::Stiff},
    {"pron-meatm1", 0.78f, 1.01f, -0.01f, 0.35f, CanvasRule::Stiff},
    {"pron-meatm1", -0.01f, 0.46f, 0.25f, 0.44f, CanvasRule::Stiff},
    {"hg_misc09", -0.01f, 1.0f, -0.01f, 0.47f},      // Hugel
    {"hu_bak", -0.01f, 1.01f, -0.01f, 0.38f},
    {"hu_bak", -0.01f, 0.51f, 0.36f, 0.745f},
    {"hu_fru", -0.01f, 1.01f, -0.01f, 0.665f},
    {"hu_fru", -0.01f, 1.01f, 0.80f, 1.01f},
    {"hu_piz", -0.01f, 1.01f, -0.01f, 0.51f},
    {"hu_piz", -0.01f, 0.57f, 0.49f, 0.94f},
    {"hu_pala", -0.01f, 1.01f, -0.01f, 0.90f},
    {"whi_jap1 copy", 0.505f, 0.98f, -0.01f, 1.01f},
    {"sage_entrance01", 0.68f, 1.01f, 0.66f, 1.0f, CanvasRule::Hang},  // the flags on Juno's gate (S. 27.12)
    {"sage_entrance03", 0.50f, 0.84f, 0.66f, 1.0f, CanvasRule::Hang},
    {"st_w006", -0.01f, 0.72f, 0.66f, 1.01f, CanvasRule::Banner},  // the banners on Einbroch's hotel (S. 01.01)
    {"st_rail", -0.01f, 0.20f, -0.01f, 1.01f, CanvasRule::Stiff},    // the hooks on chains under the overhead rails (S. 01.01)
    {"cc_bank03", 0.01f, 0.53f, 0.11f, 0.62f, CanvasRule::BannerV},  // Lighthalzen (S. 01.01): the bank's two
    {"lt_ka001", 0.57f, 1.01f, 0.23f, 0.99f, CanvasRule::BannerV},   // the merchants' guild
    {"cc_juwel12", 0.59f, 1.01f, -0.01f, 0.99f, CanvasRule::Banner},  // the jeweller's, under its pole
    {"cc_juwel12", -0.01f, 0.61f, -0.01f, 0.87f, CanvasRule::Load, 0.15f},  // his ring (S. 2027-01-02)
    {"cc_weapon16", -0.01f, 0.95f, -0.01f, 0.49f, CanvasRule::Awning},  // the weapon shop's awning
    {"cc_misc08", -0.01f, 1.01f, -0.01f, 0.505f, CanvasRule::Awning},   // the patched one in the slums
    {"cc_misc08", 0.49f, 1.01f, 0.89f, 1.01f, CanvasRule::Awning},
    {"cc_alchemy03", -0.01f, 0.80f, -0.01f, 0.38f, CanvasRule::Load},   // the alchemists' board
    {"lt_o002", -0.01f, 0.32f, 0.52f, 0.89f, CanvasRule::FlagV},     // the flags on the walls
    {"lh_bw005", 0.48f, 0.81f, 0.52f, 0.89f, CanvasRule::FlagV},
    {"lt_m006", 0.40f, 0.83f, 0.03f, 0.26f, CanvasRule::Hang},       // the slums' washing
    {"des_min08", -0.01f, 0.71f, -0.01f, 0.25f},     // Veins: the awnings of its houses (S. 27.12)
    {"des_min207", 0.49f, 1.01f, -0.01f, 0.51f},
    {"des_inn00", -0.01f, 0.51f, -0.01f, 0.51f},
    {"sage_shp01", 0.09f, 0.90f, 0.44f, 0.83f},      // Juno
    {"sage_house03", -0.01f, 1.01f, -0.01f, 0.29f, CanvasRule::Hang},  // and all else that hangs in Juno (S. 27.12)
    {"sage_tool03", -0.01f, 0.525f, -0.01f, 1.01f, CanvasRule::Hang},
    {"sage_tool03", 0.515f, 1.01f, -0.01f, 1.01f, CanvasRule::Hang},
    {"sage_weapon5", -0.01f, 1.01f, 0.21f, 1.01f},
    {"sage_magic_6", 0.33f, -0.01f, 0.47f, 0.70f, CanvasRule::Pennant},
    {"sage_magic_6", -0.02f, 0.48f, -0.02f, 0.34f, CanvasRule::Pennant},
    {"sage_bar05", 0.20f, 0.50f, 0.50f, 0.89f, CanvasRule::Hang},
    {"sage_bar05", 0.02f, 0.49f, -0.01f, 0.49f, CanvasRule::Stiff},   // the whale
    {"sage_shp04", 0.42f, 0.70f, 0.64f, 1.01f, CanvasRule::Stiff},   // the cow's head, the basket
    {"sage_shp04", 0.68f, 1.01f, 0.58f, 1.01f, CanvasRule::Stiff},
    {"sage_shp07", 0.29f, 0.49f, 0.56f, 1.01f, CanvasRule::Stiff},   // the scales, the garlic
    {"sage_shp07", -0.01f, 0.38f, -0.01f, 0.48f, CanvasRule::Stiff},
    {"sage_shp07", 0.60f, 1.01f, 0.20f, 1.01f, CanvasRule::LineU},
    {"sage_shp03", -0.01f, 0.545f, -0.01f, 0.32f},
    {"sage_shp04", -0.01f, 0.545f, -0.01f, 0.32f},
    {"sage_bar02", 0.52f, 1.01f, 0.61f, 0.87f},
    {"sage_tool04", -0.01f, 1.01f, 0.84f, 1.01f, CanvasRule::LineU},
    {"alde_para01", -0.01f, 0.73f, 0.55f, 1.01f},    // Al De Baran's parasols
    {"alde_para02", -0.01f, 0.73f, 0.55f, 1.01f},
    {"j_yatai01", -0.01f, 0.66f, -0.01f, 0.20f, CanvasRule::Hang},  // Amatsu's stall: the curtain and the banner
    {"j_yatai01", 0.65f, 0.95f, -0.01f, 0.83f, CanvasRule::Hang},
    {"ch_bal", -0.01f, 1.01f, -0.01f, 1.01f, CanvasRule::LineU},    // Louyang's washing
    {"gten-1", 0.10f, 0.80f, -0.01f, 1.01f},         // the gypsies' tents
    {"gten-1", 0.37f, 0.64f, 0.68f, 0.94f, CanvasRule::Solid},
    {"gten-2", 0.20f, 0.80f, -0.01f, 1.01f},
    {"nght-1", -0.01f, 1.01f, -0.01f, 0.565f},
    {"nght-1", -0.01f, 1.01f, 0.58f, 0.77f},
    {"nght-2", -0.01f, 1.01f, -0.01f, 0.565f},
    {"nght-3", -0.01f, 1.01f, -0.01f, 0.565f},
    {"nght-4", -0.01f, 1.01f, -0.01f, 1.01f},
    {"desert_tent01", 0.112f, 1.01f, -0.01f, 0.55f},  // the desert's: Veins, the expedition's camp
    {"desert_tent02", 0.112f, 1.01f, -0.01f, 0.55f},
    {"desert_tent03", 0.112f, 1.01f, -0.01f, 0.51f},
    {"desert_tent03", 0.13f, 0.26f, 0.03f, 0.17f, CanvasRule::Solid},
    {"desert_tent04", -0.01f, 0.92f, -0.01f, 0.51f},
    {"desert_tent04", 0.04f, 0.97f, 0.52f, 0.88f},
    {"aru_dadachun01", -0.01f, 0.71f, -0.01f, 0.845f},
    {"aru_dadachun02", -0.01f, 1.01f, -0.01f, 1.01f},
    {"aru_dadachun03", -0.01f, 1.01f, 0.14f, 1.01f},
    {"aru_dachun04", -0.01f, 0.48f, 0.64f, 1.01f},
    {"camp_mtent01", -0.01f, 0.77f, -0.01f, 1.01f},
    {"camp_mtent02", 0.0f, 1.01f, 0.07f, 1.01f},
    {"camp_mtent02", -0.01f, 0.13f, 0.30f, 0.73f, CanvasRule::Solid},
    {"camp_mtent02", 0.87f, 1.01f, 0.56f, 0.74f, CanvasRule::Solid},
    {"camp_mtent03", -0.01f, 0.56f, 0.355f, 1.01f},  // the awning before it
    {"goblin01", -0.01f, 0.51f, -0.01f, 0.32f},      // the goblins'
    {"goblin01", -0.01f, 1.01f, 0.43f, 1.01f},
    {"goblin02", -0.01f, 0.51f, -0.01f, 0.32f},
    {"goblin02", -0.01f, 1.01f, 0.43f, 1.01f},
    {"ni_mar01", 0.10f, 0.88f, -0.01f, 1.01f},       // Niflheim's market
    {"ni_mar01", -0.01f, 0.38f, 0.0f, 0.37f, CanvasRule::Hang},
    {"ni_mar01", 0.60f, 1.01f, 0.0f, 0.37f, CanvasRule::Hang},
    {"ni_mar02", 0.10f, 0.88f, -0.01f, 1.01f},
    {"ni_mar03", -0.01f, 1.01f, 0.195f, 1.01f},
    {"ni_mar04", -0.01f, 0.88f, 0.185f, 1.01f},
};
// What hangs as one piece and has no way of its own off the cloth.
bool hangs(const CanvasRule& r) {
    return r.kind == CanvasRule::Stiff || r.kind == CanvasRule::Load || r.kind == CanvasRule::Beads;
}

// The pieces of triangles (`at` = their first places in `idx`) that share a corner: which piece each is of.
std::vector<usize> piecesOf(const std::vector<ClothVertex>& verts, const std::vector<u32>& idx, const std::vector<usize>& at) {
    std::vector<usize> parent(at.size());
    std::iota(parent.begin(), parent.end(), usize{0});
    const auto find = [&parent](usize i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    std::map<std::tuple<i64, i64, i64>, usize> corner;
    for (usize i = 0; i < at.size() * 3; ++i) {
        const ClothVertex& v = verts[idx[at[i / 3] + i % 3]];
        const auto [it, fresh] = corner.emplace(std::make_tuple(std::llround(static_cast<f64>(v.x) * 100.0),
                                                                std::llround(static_cast<f64>(v.y) * 100.0),
                                                                std::llround(static_cast<f64>(v.z) * 100.0)), i / 3);
        if (!fresh) parent[find(i / 3)] = find(it->second);
    }
    for (usize i = 0; i < parent.size(); ++i) parent[i] = find(i);
    return parent;
}

struct Bounds {
    f32 lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    void add(const ClothVertex& v) {
        const f32 p[3] = {v.x, v.y, v.z};
        for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], p[k]), hi[k] = std::max(hi[k], p[k]);
    }
    bool touches(const Bounds& o, f32 gap) const {
        for (int k = 0; k < 3; ++k)
            if (lo[k] > o.hi[k] + gap || o.lo[k] > hi[k] + gap) return false;
        return true;
    }
    void join(const Bounds& o) {
        for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], o.lo[k]), hi[k] = std::max(hi[k], o.hi[k]);
    }
};
}  // namespace

bool isCanvasTexture(const std::string& tex) {
    const std::string n = bareName(tex);
    return std::any_of(std::begin(kCanvas), std::end(kCanvas), [&](const CanvasRule& r) { return n == r.tex; });
}

int swayCanvas(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<PlantRun>& runs,
               const std::vector<std::string>& tex, f32 down) {
    struct Part {
        std::vector<u32> idx;
        const CanvasRule* rule = nullptr;  // null: the frame
        usize from = 0;
    };
    std::vector<Part> parts;
    std::vector<P3> frame;
    usize canvas = 0, boards = 0;  // of the canvas, what is not cut
    for (usize r = 0; r < runs.size(); ++r) {
        std::vector<Part> mine(1);
        mine[0].from = r;
        const std::string name = r < tex.size() ? bareName(tex[r]) : std::string();
        std::vector<usize> at;
        std::vector<const CanvasRule*> ruleOf;
        for (u32 t = runs[r].start; t + 2 < runs[r].start + runs[r].count; t += 3) {
            const CanvasRule* is = nullptr;
            for (const CanvasRule& rule : kCanvas) {
                if (name != rule.tex) continue;
                bool in = true;
                for (u32 k = 0; k < 3; ++k) {
                    const ClothVertex& v = verts[idx[t + k]];
                    in = in && v.u >= std::min(rule.u0, rule.u1) && v.u <= std::max(rule.u0, rule.u1) && v.v >= rule.v0 && v.v <= rule.v1;
                }
                if (in) is = rule.kind == CanvasRule::Solid ? nullptr : &rule;
            }
            at.push_back(t), ruleOf.push_back(is);
        }
        if (std::any_of(ruleOf.begin(), ruleOf.end(), [](const CanvasRule* q) { return q && q->kind == CanvasRule::Load; })) {
            const std::vector<usize> piece = piecesOf(verts, idx, at);
            std::vector<bool> whole(at.size(), true);
            for (usize i = 0; i < at.size(); ++i)
                if (!ruleOf[i] || ruleOf[i]->kind != CanvasRule::Load) whole[piece[i]] = false;
            for (usize i = 0; i < at.size(); ++i)
                if (ruleOf[i] && ruleOf[i]->kind == CanvasRule::Load && !whole[piece[i]]) ruleOf[i] = nullptr;
        }
        for (usize i = 0; i < at.size(); ++i) {
            const u32 t = static_cast<u32>(at[i]);
            const CanvasRule* const is = ruleOf[i];
            Part* p = nullptr;
            for (Part& m : mine)
                if (m.rule == is) p = &m;
            if (!p) p = &mine.emplace_back(Part{{}, is, r});
            for (u32 k = 0; k < 3; ++k) {
                p->idx.push_back(idx[t + k]);
                const ClothVertex& v = verts[idx[t + k]];
                if (!is) frame.push_back({v.x, v.y, v.z});
            }
            if (is) ++canvas;
            if (is && hangs(*is)) ++boards;
        }
        for (Part& m : mine)
            if (!m.idx.empty()) parts.push_back(std::move(m));
    }
    if (canvas == 0) return 0;
    for (const Part& p : parts)  // a line of flags holds the tent at its ends, as the plain ropes do
        if (p.rule && (p.rule->kind == CanvasRule::LineU || p.rule->kind == CanvasRule::LineV))
            for (const u32 i : p.idx) frame.insert(frame.end(), 3, P3{verts[i].x, verts[i].y, verts[i].z});

    f32 lo = 1e30f, hi = -1e30f, c[3] = {0, 0, 0};
    for (const ClothVertex& v : verts) {
        lo = std::min(lo, -v.y * down), hi = std::max(hi, -v.y * down);
        c[0] += v.x, c[2] += v.z;
    }
    c[0] /= static_cast<f32>(verts.size()), c[2] /= static_cast<f32>(verts.size());
    // The way of each corner: off the cloth, upward (outward where it stands), the mean of all the cloth that meets there,
    // so its two sides and the pieces beside it go together. One number of cuts for the same reason.
    using Place = std::tuple<i64, i64, i64>;
    const auto placeOf = [](const ClothVertex& v) {
        return Place(std::llround(static_cast<f64>(v.x) * 50.0), std::llround(static_cast<f64>(v.y) * 50.0),
                     std::llround(static_cast<f64>(v.z) * 50.0));
    };
    std::map<Place, P3> way;
    f32 top = -1e30f, hem = 1e30f;  // of the tents' cloth
    for (const Part& p : parts) {
        if (!p.rule || hangs(*p.rule)) continue;
        for (usize t = 0; t + 2 < p.idx.size(); t += 3) {
            const ClothVertex &a = verts[p.idx[t]], &b = verts[p.idx[t + 1]], &d = verts[p.idx[t + 2]];
            const P3 e = sub({b.x, b.y, b.z}, {a.x, a.y, a.z}), f = sub({d.x, d.y, d.z}, {a.x, a.y, a.z});
            P3 n{e.y * f.z - e.z * f.y, e.z * f.x - e.x * f.z, e.x * f.y - e.y * f.x};  // as long as it is large
            const f32 len = std::sqrt(dot(n, n)), up = -n.y * down;
            const f32 out = n.x * (a.x + b.x + d.x - 3.0f * c[0]) + n.z * (a.z + b.z + d.z - 3.0f * c[2]);
            if (up < -0.1f * len || (up < 0.1f * len && out < 0.0f)) n = {-n.x, -n.y, -n.z};
            for (const ClothVertex* v : {&a, &b, &d}) {
                P3& w = way[placeOf(*v)];
                w.x += n.x, w.y += n.y, w.z += n.z;
                if (p.rule->kind == CanvasRule::Tent) top = std::max(top, -v->y * down), hem = std::min(hem, -v->y * down);
            }
        }
    }
    int cuts = 0;
    while (cuts < 3 && ((canvas - boards) << (2 * (cuts + 1))) <= 2000) ++cuts;
    // the stall's height, but on a house the awning's own: it would be a hem's breadth of it, and stand still
    const f32 tall = std::max(std::min(hi - lo, 3.0f * std::max(top - hem, 0.0f)), 0.1f);
    // The loads: what touches hangs on one hook, whatever its texture.
    std::vector<Bounds> loads;
    for (const Part& p : parts) {
        if (!p.rule || p.rule->kind != CanvasRule::Load) continue;
        std::vector<usize> at(p.idx.size() / 3);
        for (usize i = 0; i < at.size(); ++i) at[i] = i * 3;
        const std::vector<usize> piece = piecesOf(verts, p.idx, at);
        std::map<usize, Bounds> box;
        for (usize i = 0; i < p.idx.size(); ++i) box[piece[i / 3]].add(verts[p.idx[i]]);
        for (const auto& [id, b] : box) loads.push_back(b);
    }
    constexpr f32 kGap = 0.4f;
    for (usize i = 0; i < loads.size(); ++i)
        for (usize j = i + 1; j < loads.size();)
            if (loads[i].touches(loads[j], kGap)) {
                loads[i].join(loads[j]);
                loads.erase(loads.begin() + static_cast<std::ptrdiff_t>(j));
                j = i + 1;
            } else {
                ++j;
            }
    std::vector<u32> laid;
    std::vector<PlantRun> cut;
    for (Part& p : parts) {
        const usize first = verts.size();
        f32 above = -1e30f, below = 1e30f;
        for (const u32 i : p.idx) above = std::max(above, -verts[i].y * down), below = std::min(below, -verts[i].y * down);
        if (p.rule && p.rule->kind == CanvasRule::Stiff) {
            for (usize t = 0; t + 2 < p.idx.size(); t += 3) {
                ClothVertex q[3] = {verts[p.idx[t]], verts[p.idx[t + 1]], verts[p.idx[t + 2]]};
                const P3 e = sub({q[1].x, q[1].y, q[1].z}, {q[0].x, q[0].y, q[0].z});
                const P3 g = sub({q[2].x, q[2].y, q[2].z}, {q[0].x, q[0].y, q[0].z});
                f32 nx = e.y * g.z - e.z * g.y, nz = e.x * g.y - e.y * g.x;
                const f32 s = (nx + 0.01f * nz < 0.0f ? -1.0f : 1.0f) / std::max(std::hypot(nx, nz), 1e-6f);
                nx *= s, nz *= s;
                // it is a plain sheet: each half has a corner on the hook's height
                const f32 hook = std::max({-q[0].y * down, -q[1].y * down, -q[2].y * down});
                for (usize k = 0; k < 3; ++k) {
                    const f32 deep = hook + q[k].y * down;
                    q[k].abgr = byteOf(nx * 0.5f + 0.5f) | (0xd0u << 8) | (byteOf(nz * 0.5f + 0.5f) << 16) |
                                (byteOf(deep / (4.0f * kSwayReach)) << 24);
                    p.idx[t + k] = static_cast<u32>(verts.size());
                    verts.push_back(q[k]);
                }
            }
        } else if (p.rule && hangs(*p.rule)) {
            const bool beads = p.rule->kind == CanvasRule::Beads;
            std::vector<usize> tris(p.idx.size() / 3);
            std::iota(tris.begin(), tris.end(), usize{0});
            std::vector<usize> own(tris.size());  // the load each triangle is of
            for (usize t = 0; t < tris.size(); ++t) {
                Bounds b;
                for (usize k = 0; k < 3; ++k) b.add(verts[p.idx[t * 3 + k]]);
                for (usize l = 0; l < loads.size(); ++l)
                    if (loads[l].touches(b, 0.01f)) own[t] = l;
            }
            const usize n = beads || p.rule->hook >= 0.0f ? 8 : 1;
            cutCloth(verts, p.idx, tris, n);
            const usize each = (n + 1) * (n + 2) / 2;  // the corners of one cut triangle, in the order of `tris`
            f32 v0 = 1e30f, v1 = -1e30f;
            for (usize i = first; i < verts.size(); ++i) v0 = std::min(v0, verts[i].v), v1 = std::max(v1, verts[i].v);
            for (usize i = first; i < verts.size(); ++i) {
                ClothVertex& v = verts[i];
                f32 hook = above, when = 0.0f;  // when: its own time, 25 a whole round of the byte (sway.sh)
                if (beads) {  // a string stands at one place of the row; its end comes a little later than its top
                    when = 0.08f + 0.06f * std::sin(0.45f * (v.x + v.z)) + 0.003f * (above + v.y * down);
                } else {
                    const usize l = own[(i - first) / each];
                    if (l < loads.size()) hook = std::max(-loads[l].lo[1] * down, -loads[l].hi[1] * down);
                    if (p.rule->hook >= 0.0f) hook = above - (above - below) * (p.rule->hook - v0) / std::max(v1 - v0, 0.01f);
                    when = static_cast<f32>(l % 7) * 0.09f;
                }
                v.abgr = byteOf(when) | 0x0000ff00u | (byteOf(std::max(hook + v.y * down, 0.0f) / (4.0f * kSwayReach)) << 24);
            }
        } else if (p.rule) {
            // the way rides through the cutting in the tangent's place, which is put back after
            std::vector<usize> tris(p.idx.size() / 3);
            std::iota(tris.begin(), tris.end(), usize{0});
            std::vector<ClothVertex> ways(p.idx.size());
            std::vector<u32> wayIdx(p.idx.size());
            for (usize i = 0; i < p.idx.size(); ++i) {
                ways[i] = verts[p.idx[i]];
                const P3 w = way[placeOf(ways[i])];
                const f32 len = std::max(std::sqrt(dot(w, w)), 1e-6f);
                ways[i].tx = w.x / len, ways[i].ty = w.y / len, ways[i].tz = w.z / len;
                wayIdx[i] = static_cast<u32>(i);
            }
            const usize wayFirst = ways.size();
            cutCloth(ways, wayIdx, tris, usize{1} << cuts);
            cutCloth(verts, p.idx, tris, usize{1} << cuts);
            for (usize i = first; i < verts.size(); ++i) {
                ClothVertex& v = verts[i];
                const ClothVertex& q = ways[wayFirst + i - first];
                f32 reach = 0.0f;
                if (p.rule->kind == CanvasRule::Tent) {
                    f32 d2 = 1e30f;
                    for (usize t = 0; t + 2 < frame.size(); t += 3)
                        d2 = std::min(d2, toTriangle2({v.x, v.y, v.z}, frame[t], frame[t + 1], frame[t + 2]));
                    const f32 h = -v.y * down;
                    reach = std::min(0.14f * std::sqrt(d2), 1.6f) * smooth(0.0f, 0.2f, (top - h) / tall) *
                            smooth(0.02f, 0.25f, (h - lo) / tall);
                } else if (p.rule->kind == CanvasRule::Awning) {  // held by the wall and its poles, free at the hem
                    f32 d2 = 1e30f;
                    for (usize t = 0; t + 2 < frame.size(); t += 3)
                        d2 = std::min(d2, toTriangle2({v.x, v.y, v.z}, frame[t], frame[t + 1], frame[t + 2]));
                    reach = std::min(0.22f * std::sqrt(d2), 1.8f);
                } else if (p.rule->kind == CanvasRule::Pennant) {
                    reach = 1.0f * std::clamp((v.u - p.rule->u0) / (p.rule->u1 - p.rule->u0), 0.0f, 1.0f);
                } else if (p.rule->kind == CanvasRule::Banner || p.rule->kind == CanvasRule::BannerV || p.rule->kind == CanvasRule::FlagV) {
                    const f32 k = p.rule->kind == CanvasRule::Banner ? (v.u - p.rule->u0) / (p.rule->u1 - p.rule->u0)
                                                                     : (v.v - p.rule->v0) / (p.rule->v1 - p.rule->v0);
                    reach = std::min(0.2f * (above - below), kSwayReach) * std::clamp(k, 0.0f, 1.0f);
                } else if (p.rule->kind == CanvasRule::Hang) {
                    reach = 1.3f * std::clamp((v.v - p.rule->v0) / (p.rule->v1 - p.rule->v0), 0.0f, 1.0f);
                } else {  // held at both ends
                    const f32 k = p.rule->kind == CanvasRule::LineU ? (v.u - p.rule->u0) / (p.rule->u1 - p.rule->u0)
                                                                    : (v.v - p.rule->v0) / (p.rule->v1 - p.rule->v0);
                    reach = 1.8f * std::sin(3.14159f * std::clamp(k, 0.0f, 1.0f));
                }
                const f32 len = std::max(std::hypot(q.tx, q.ty, q.tz), 1e-6f);
                const bool rattles = p.rule->kind == CanvasRule::Awning || p.rule->kind == CanvasRule::FlagV;
                v.abgr = byteOf(q.tx / len * 0.5f + 0.5f) | ((rattles ? 0xbbu : 0xb4u) << 8) | (byteOf(q.tz / len * 0.5f + 0.5f) << 16) |
                         (byteOf(reach / kSwayReach) << 24);
            }
        }
        cut.push_back({static_cast<u32>(laid.size()), static_cast<u32>(p.idx.size()), nullptr, p.rule != nullptr, p.from});
        laid.insert(laid.end(), p.idx.begin(), p.idx.end());
    }
    idx = std::move(laid);
    runs = std::move(cut);
    return static_cast<int>(canvas);
}

f32 swayTime(double seconds) {
    constexpr double kLoop = 20.0 * 3.14159265358979323846;
    const double t = std::fmod(std::max(seconds, 0.0), kLoop);
    return static_cast<f32>(std::max(t, 0.001));
}

}  // namespace uaro
