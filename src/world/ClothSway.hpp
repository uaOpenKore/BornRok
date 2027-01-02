#pragma once
#include <string>
#include <utility>
#include <vector>

#include "core/Types.hpp"

namespace uaro {

// Flags in the wind (S. 25.12 «а можно флагам добавить качание на ветру?»). A flag of the maps' models is a flat sheet of
// two triangles: it is found by its shape, cut into a fine mesh and told how far and which way each point may move; the
// wave itself is the vertex shader's (sway.sh). The amount rides in the vertex colour, which the model shaders do not use:
// rgb = the way (model space, 0.5 = none), a = how far (kSwayReach at 1). 0 = still. The green says what it is, for the
// way is level: 0x80 a flag, 0xa0 a sail (4 times the reach, a broad slow belly), 0xb4 a tent (its way also goes up: what
// is missing to a length of 1), 0xbb the same, but it rattles, 0 a plant (a = how far the wind bends
// it, red = how far its leaves shake), 0xff a thing that hangs (a = how deep below its hook, 4 times the reach),
// 0xd0 a stiff sign (the same, rgb = the way it swings), 0xe0 a large one (16 times the reach), 0xf0 it turns about itself.
struct ClothVertex {  // the model renderers' vertex
    f32 x, y, z;
    f32 u, v;
    u32 abgr;
    f32 nx, ny, nz;
    f32 tx, ty, tz;
};

inline constexpr f32 kSwayReach = 8.0f;  // model units; the same number in sway.sh

// A sheet that hangs from its upper edge.
struct ClothSheet {
    std::vector<usize> tris;  // its triangles: their places in the index list / 3
    f32 dirX = 0.0f, dirZ = 0.0f;  // the way it swings: level, off its face
    f32 top = 0.0f, height = 0.0f;
    f32 width = 0.0f;
    f32 longest = 0.0f;  // its longest edge
};

// A model that holds a flag, by its file's name (cp949 or UTF-8, any folder).
bool isFlagModel(const std::string& file);

bool isPlantModel(const std::string& file);
// What has leaves but is no plant by its name (S. 27.12): Comodo's table under palm leaves (4 units high, placed 11 times
// larger), the face at Umbala's dungeon with leaves for hair and beard, flower pots. Its crown is not thickened nor lit as one.
struct LeafRule {
    f32 soft = 0.0f;   // how far the leaves go, a part of the height; 0 = a plant like any other: by the height
    f32 still = 0.0f;  // they move from this part of the height up
    f32 hang = 0.0f;   // so much of it the lowest ones move, however near to the wood or the ground
    bool whole = false;  // it has no stem: all of it bends, if it is low
    bool skirt = false;  // a fir's branches apart from its trunk, a low cone: held in the middle, the rim moves
};
LeafRule leafRule(const std::string& file);
bool isVineModel(const std::string& file);
bool isBridgeModel(const std::string& file);  // 다리; not 사다리, a ladder
bool isHangingModel(const std::string& file);
// A ship's canvas is on it (S. 25.12 «паруса не колышатся»).
bool isSailTexture(const std::string& tex);
// See-through and no leaf: the iron rail round the flower beds of Alberta and Al De Baran stands (S. 27.12).
bool isRailTexture(const std::string& tex);

// Every vertex still: before the sheets are marked, for a model without any too.
void stillCloth(std::vector<ClothVertex>& verts);

// The thin upright sheets among the triangles `idx`; `down` = +1 when y grows downwards (RSM), -1 upwards (gr2).
std::vector<ClothSheet> findCloth(const std::vector<ClothVertex>& verts, const std::vector<u32>& idx, f32 down);

// Cuts the sheet's triangles finer (their places in `idx` are filled, the rest appended) and marks all its points.
void swayCloth(std::vector<ClothVertex>& verts, std::vector<u32>& idx, const ClothSheet& sheet, f32 down);

// Marks every sheet of a model; `batches` = the runs of `idx` (start, count), kept in their order and lengthened. Returns
// how many sheets there were.
int swayModel(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches, f32 down);

// A plant's triangles: its leaves and its wood. S. 25.12 «я думаю стволы деревьев не нужно колыхать - это уберёт кучу
// проблем»: things hang on the trunks (signs, lanterns, Umbala's bridges), so only the leaves move.
struct PlantRun {
    u32 start = 0, count = 0;                // in the index list
    const std::vector<u8>* clear = nullptr;  // kLeafMask * kLeafMask: 1 where its texture is see-through; null = nowhere
    bool leaf = false;
    usize from = 0;                          // the run it was part of
    u32 inner = 0;                           // how many of its last indices are thickenCrown's: not needed far off
};
inline constexpr int kLeafMask = 64;

// Every run cut into wood and leaves: a piece with see-through texture on it is a leaf, though the bark may be on the same
// texture. `idx` is put in the new order; the runs keep theirs.
void splitLeaves(const std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<PlantRun>& runs);

// A second, smaller and turned set of a tree's leaf sheets inside its crown: two or three crossed sheets are all most crowns
// are made of.
void thickenCrown(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<PlantRun>& runs);

// A leaf is held where it is nearest to the wood and moves the more the farther from it, on every tier alike; the wood
// stands. What has no wood (grass, reeds), and a low plant without leaves of its own, bends from the ground up. The crown
// is lit as one round body.
void swayPlant(std::vector<ClothVertex>& verts, const std::vector<u32>& idx, const std::vector<PlantRun>& runs, f32 down,
               const LeafRule& own = {});

// The straw lamps under Comodo's palms (S. 27.12): opaque, so splitLeaves takes them for wood. Each swings on its rope (or
// on the branch it hangs from) in its own time. After swayPlant, which lays the runs `tex` names (PlantRun::from). Returns
// how many lamps.
int swayLamps(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<PlantRun>& runs,
              const std::vector<std::string>& tex, f32 down);

// A sign on its bracket, known by the file's name and its texture: the board and its chains swing as one stiff thing about
// the hook, off the board's face; the bracket stands. `batches` as in swayModel. Returns how many triangles; 0 = no such sign.
int swaySign(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches,
             const std::vector<std::string>& tex, const std::string& file, f32 down);

// Balloons on strings (S. 27.12, Hugel's): each swings about where its string is held. How many; 0 = no such model.
int swayBalloons(std::vector<ClothVertex>& verts, const std::vector<u32>& idx, const std::string& file, f32 down);

// The crystals that hover over Rachel's pillars turn round and round (S. 27.12); the shader leaves the tilted ones, which
// grow out of a rock, as they are.
bool isSpinningModel(const std::string& file);
// Its parts' own slight swing by keys is played: bridges, chains, bells, pendulums, a beehive (S. 01.01 «для всех включи»).
// Not where the wind moves it already: plants, flags, vines, lanterns, balloons, the signs of swaySign.
bool isSwingingModel(const std::string& file, const std::vector<std::string>& tex);
void spinModel(std::vector<ClothVertex>& verts);

// Vines (S. 27.12 «лианы на деревьях не качаются»): every upright sheet is cut finer, held by its upper edge and swings to
// the sides, never off its sheet. `batches` as in swayModel. Returns how many sheets; 0 = not that kind, nothing changed.
int swayVines(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches, f32 down);

// Swings about its highest point, all of it together (S. 25.12: Comodo's lanterns).
void swayHanging(std::vector<ClothVertex>& verts, f32 down);

// The sails among a ship's triangles (`tex` = the texture of each batch): cut finer, they belly out, the rim held by the
// yards and ropes. The indices are laid out anew. Returns how many.
int swaySails(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<std::pair<u32, u32>>& batches,
              const std::vector<std::string>& tex);

// Tents, awnings and lines of little flags (S. 26.12: Izlude's, the stalls', Morroc's), told by the texture and the place
// on it.
bool isCanvasTexture(const std::string& tex);

// Splits every run into frame and canvas (`leaf`), as splitLeaves does; the canvas is cut finer and billows between the
// places that hold it: the frame, its top and the ground. `tex` = the texture of each run. Returns how many triangles of
// canvas there were; with 0 nothing was changed.
int swayCanvas(std::vector<ClothVertex>& verts, std::vector<u32>& idx, std::vector<PlantRun>& runs,
               const std::vector<std::string>& tex, f32 down);

// The seconds the shaders get: repeats without a jump (every wave in sway.sh is a multiple of 0.1), never 0 (= still).
f32 swayTime(double seconds);

}  // namespace uaro
