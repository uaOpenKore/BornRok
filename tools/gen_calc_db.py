#!/usr/bin/env python3
# Regenerate src/resource/EmbeddedCalc.cpp and CalcSkillIds.hpp -- what the build calculator of the Reference window
# (S. 2027-01-01) needs besides EmbeddedReference: the equipment, cards and ammo with their bonus scripts, the monsters'
# stats, the jobs' HP / SP / attack speed / stat bonuses, the skills. All of it is the server's own data.
# Usage (from the client root): python3 tools/gen_calc_db.py /path/to/uAthena
import os, re, sys

root = sys.argv[1] if len(sys.argv) > 1 else "../uAthena"
MAX_ID = 32767  # the server leaves the items above out (ITEMDB_MAX_NAMEID)

def num(x):
    x = x.strip()
    try:
        return int(x, 0)
    except ValueError:
        return 0

def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'

def rows(name):
    p = os.path.join(root, "db", name)
    if not os.path.exists(p):
        return
    for line in open(p, encoding="utf-8", errors="replace"):
        s = line.strip()
        if s and not s.startswith("//"):
            yield s

# const.txt: NAME value [1 = a parameter of the character, not a number]
consts, params = {}, {}
for s in rows("const.txt"):
    f = s.split()
    if len(f) >= 2 and re.match(r"-?(0x)?[0-9a-fA-F]+$", f[1]):
        (params if len(f) > 2 and f[2] == "1" else consts)[f[0].lower()] = (f[0], int(f[1], 0))

skills = {}  # id -> fields of skill_db
skill_by_name = {}
for s in rows("skill_db.txt"):
    f = [x.strip() for x in s.split(",")]
    if len(f) > 16 and f[0].isdigit():
        skills[int(f[0])] = f
        skill_by_name[f[15].lower()] = int(f[0])

def script(src):  # the numbers in place of the names of constants and skills; short
    def word(m):
        w = m.group(0)
        k = w.lower()
        if k in ("if", "else", "set", "end", "bonus", "bonus2", "bonus3", "bonus4", "bonus5", "skill"):
            return k
        if k in params:
            return params[k][0]
        if k in consts:
            # a bonus name stays a name (the client's table is by name), in the spelling of const.txt
            return consts[k][0] if re.match(r"b[A-Z]", consts[k][0]) else str(consts[k][1])
        return w
    src = re.sub(r"/\*.*?\*/", " ", src)
    out = []
    for part in re.split(r'("(?:[^"\\]|\\.)*")', src):
        if part.startswith('"'):
            inner = part[1:-1]
            out.append(str(skill_by_name[inner.lower()]) if inner.lower() in skill_by_name else part)
        else:
            part = re.sub(r"(?<![\w.@$])[A-Za-z_]\w*", word, part)
            part = re.sub(r"\s+", " ", part)
            out.append(re.sub(r" ?([,;{}()=<>!&|+*/-]) ?", r"\1", part))
    return "".join(out).strip()

def first_block(s):  # the text of the first {...}
    d = st = 0
    for i, c in enumerate(s):
        if c == "{":
            d += 1
            if d == 1: st = i + 1
        elif c == "}":
            d -= 1
            if d == 0: return s[st:i]
    return ""

items = {}
for name in ("item_db.txt", "item_db2.txt"):
    for s in rows(name):
        f = s.split(",", 19)
        if len(f) < 20 or not f[0].strip().isdigit() or int(f[0]) > MAX_ID:
            continue
        items.pop(int(f[0]), None)
        t = num(f[3])
        if t not in (4, 5, 6, 10):
            continue
        sc = script(first_block(f[19]))
        if t == 6 and not sc:
            continue
        items[int(f[0])] = (t, num(f[7]), num(f[8]), num(f[6]), num(f[10]), num(f[16]), num(f[15]),
                            1 if f[17].strip() in ("", "1") else 0, num(f[11]), num(f[12]), num(f[13]), num(f[14]), num(f[18]), num(f[9]), sc)

race2 = {}
for s in rows("mob_race2_db.txt"):
    f = [num(x) for x in s.split("//")[0].split(",")]
    for m in f[1:]:
        race2[m] = f[0]
mobs = {}
for name in ("mob_db.txt", "mob_db2.txt"):
    for s in rows(name):
        f = s.split(",")
        if len(f) > 26 and f[0].strip().isdigit():
            mobs[int(f[0])] = tuple(num(x) for x in f[14:20]) + (num(f[25]), race2.get(int(f[0]), 0))

jobs, bonus = {}, {}
for s in rows("job_db1.txt"):
    f = [num(x) for x in s.split("//")[0].split(",")]
    if len(f) >= 28:
        jobs[f[0]] = f
for s in rows("job_db2.txt"):
    f = s.split("//")[0].split(",")
    bonus[num(f[0])] = "".join(str(num(x)) for x in f[1:] if x.strip())
tree = set()
for s in rows("skill_tree.txt"):
    f = s.split("//")[0].split(",")
    if len(f) > 2:
        tree.add(num(f[1]))
def filled(rows_):  # the lines with something in each column: a table of size_fix.txt may have empty cells
    return [[num(x) for x in s.split("//")[0].split(",") if x.strip()] for s in rows_]
size = [r[:23] for r in filled(rows("size_fix.txt")) if len(r) >= 23][:3]
points = [num(s.split("//")[0]) for s in rows("statpoint.txt")][:99]
refine_rows = filled(rows("refine_db.txt"))[:5]
refine, refine_chance = [r[:3] for r in refine_rows], [r[3:13] for r in refine_rows]
# produce_db.txt: item, kind (1..3 forging by weapon level, 11..20 cooking, 21..23 the rest), skill, its level, materials
recipes = []
for s in rows("produce_db.txt"):
    f = [num(x) for x in s.split("//")[0].split(",") if x.strip()]
    if len(f) > 5:
        mats = ",".join("%d:%d" % (f[k], f[k + 1]) for k in range(4, len(f) - 1, 2) if f[k])
        recipes.append((f[0], f[1], f[2], f[3], mats))
recipes.sort(key=lambda r: r[0])
assert len(size) == 3 and len(points) == 99 and len(refine) == 5 and len(jobs) > 50

cast, req, nodex = {}, {}, {}
for s in rows("skill_cast_db.txt"):
    f = s.split("//")[0].split(",")
    cast[num(f[0])] = (f[1].strip(), f[2].strip())
for s in rows("skill_require_db.txt"):
    f = s.split("//")[0].split(",")
    if len(f) > 10: req[num(f[0])] = (f[3].strip(), f[7].strip(), num(f[8]), f[10].strip())
for s in rows("skill_castnodex_db.txt"):
    f = s.split("//")[0].split(",")
    nodex[num(f[0])] = (num(f[1]), num(f[2]) if len(f) > 2 else 0)

def levels(s, n):  # "1:2:3" or "5" -> n numbers, as skill.c's skill_split_atoi repeats the last one
    v = [num(x) for x in s.split(":")] if s else [0]
    return [v[min(i, len(v) - 1)] for i in range(n)]
def run(v):  # the same number at every level is written once
    return ":".join(str(x) for x in (v[:1] if len(set(v)) == 1 else v))

with open("src/resource/CalcSkillIds.hpp", "w") as o:
    o.write("#pragma once\n// GENERATED by tools/gen_calc_db.py from the server's db/skill_db.txt -- do not edit by hand.\n\n"
            "namespace uaro::calc::sk {\n\nenum Id : int {\n")
    seen = set()  # two skills may share a name (MC_VENDING): the first keeps it
    for i in sorted(tree):
        if i in skills and skills[i][15] not in seen:
            seen.add(skills[i][15])
            o.write("    %s = %d,\n" % (skills[i][15], i))
    o.write("};\n\n}  // namespace uaro::calc::sk\n")

with open("src/resource/EmbeddedCalc.cpp", "w") as o:
    o.write("// GENERATED by tools/gen_calc_db.py from the server's db/ -- do not edit by hand.\n"
            '#include "resource/CalcData.hpp"\n\nnamespace uaro::calc {\n\nstatic const ItemRow kItems[] = {\n')
    for i in sorted(items):
        t, atk, df, w, slots, elv, wlv, ref, mask, upper, sex, loc, view, rng, sc = items[i]
        o.write("    {%d, %d, %d, %d, %d, %d, %d, %d, %d, 0x%Xu, %d, %d, %d, %d, %d, %s},\n" % (
            i, t, atk, df, w, slots, elv, wlv, ref, mask & 0xFFFFFFFF, upper, sex, loc, view, rng, cstr(sc)))
    o.write("};\nconst ItemRow* itemRows(std::size_t& n) { n = sizeof(kItems) / sizeof(kItems[0]); return kItems; }\n\nstatic const MobRow kMobs[] = {\n")
    for i in sorted(mobs):
        o.write("    {%d, %s},\n" % (i, ", ".join(str(x) for x in mobs[i])))
    o.write("};\nconst MobRow* mobRows(std::size_t& n) { n = sizeof(kMobs) / sizeof(kMobs[0]); return kMobs; }\n\nstatic const JobRow kJobs[] = {\n")
    for i in sorted(jobs):
        f = jobs[i]
        aspd = (f[5:] + [2000] * 23)[:23]
        o.write("    {%d, %d, %d, %d, {%s}, %s},\n" % (i, f[2], f[3], f[4], ", ".join(map(str, aspd)), cstr(bonus.get(i, ""))))
    o.write("};\nconst JobRow* jobRows(std::size_t& n) { n = sizeof(kJobs) / sizeof(kJobs[0]); return kJobs; }\n\nstatic const SkillRow kSkills[] = {\n")
    for i in sorted(tree):
        if i not in skills: continue
        f = skills[i]
        mx = min(max(num(f[7]), 1), 10)
        kind = {"weapon": 1, "magic": 2, "misc": 3}.get(f[13].lower(), 0)
        c, d = cast.get(i, ("0", "0"))
        sp, weapons, ammo, state = req.get(i, ("0", "99", 0, "none"))
        mask = 0
        if weapons not in ("99", "0", ""):
            for w in weapons.split(":"): mask |= 1 << num(w)
        o.write("    {%d, %s, %s, %d, %d, %d, %d, %d, %d, %d, %d, %d, 0x%Xu, %s, %s, %s, %s, %s, %s},\n" % (
            i, cstr(f[15]), cstr(f[16]), mx, kind, num(f[3]), num(f[5]), num(f[2]), ammo, *nodex.get(i, (0, 0)),
            1 if state == "shield" else 0, mask,
            cstr(run(levels(f[1], mx))), cstr(run(levels(f[4], mx))), cstr(run(levels(f[8], mx))),
            cstr(run(levels(c, mx))), cstr(run(levels(d, mx))), cstr(run(levels(sp, mx)))))
    o.write("};\nconst SkillRow* skillRows(std::size_t& n) { n = sizeof(kSkills) / sizeof(kSkills[0]); return kSkills; }\n\n")
    o.write("static const RecipeRow kRecipes[] = {\n")
    for i, lv, sk_, sklv, mats in recipes:
        o.write("    {%d, %d, %d, %d, %s},\n" % (i, lv, sk_, sklv, cstr(mats)))
    o.write("};\nconst RecipeRow* recipeRows(std::size_t& n) { n = sizeof(kRecipes) / sizeof(kRecipes[0]); return kRecipes; }\n\n")
    o.write("static const unsigned char kRefineChance[5][10] = {%s};\nint refineChance(int wlv, int refine) { return kRefineChance[wlv][refine]; }\n\n" %
            ", ".join("{%s}" % ", ".join(map(str, r)) for r in refine_chance))
    o.write("static const short kSize[3][23] = {\n" + "".join("    {%s},\n" % ", ".join(map(str, r)) for r in size) + "};\n")
    o.write("int sizeFix(int size, int weapon) { return size < 0 || size > 2 || weapon < 0 || weapon > 22 ? 100 : kSize[size][weapon]; }\n\n")
    o.write("static const short kPoints[99] = {%s};\n" % ", ".join(map(str, points)))
    o.write("int statPointsAt(int lv) { return lv < 1 ? 0 : kPoints[(lv > 99 ? 99 : lv) - 1]; }\n\n")
    o.write("static const RefineBonus kRefine[5] = {%s};\nconst RefineBonus* refineBonus() { return kRefine; }\n\n}  // namespace uaro::calc\n" %
            ", ".join("{%d, %d, %d}" % tuple(r) for r in refine))
print("%d items, %d monsters, %d jobs, %d skills" % (len(items), len(mobs), len(jobs), len(tree)))
