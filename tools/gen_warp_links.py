#!/usr/bin/env python3
# Regenerate src/world/WarpLinks.cpp from the server (S. 2026-12-15, seamless warps): every warp portal the
# map-server loads (a "warp" NPC, and a touch script of the warp sprite whose warps all go to one map: <map>,<x>,<y>,<dir> warp <name> <spanx>,<spany>,<to map>,<tx>,<ty>), so the
# client knows where a map's portals stand and where they lead -- the map it should prepare in the background
# when the player walks up to one. Follows the npc: / import: lines from npc/scripts_main.conf like the
# map-server (delnpc: is not used by our scripts). Usage (from the client root):
#   python3 tools/gen_warp_links.py /path/to/uAthena
import os, re, sys

root = sys.argv[1] if len(sys.argv) > 1 else "../uAthena"
OUT = "src/world/WarpLinks.cpp"
WARP = re.compile(r"^([A-Za-z0-9_@\-]+)(?:\.gat)?,(\d+),(\d+)(?:,\d+)?\t+warp\t+[^\t]+\t+(\d+),(\d+),([A-Za-z0-9_@\-]+)(?:\.gat)?,(\d+),(\d+)")

# A warp made as a script (S. 17.12: pay_dun03 -> pay_dun04 is "script payd04r 45,2,2,{ ... warp "pay_dun04",x,y }",
# a random spot of four): an OnTouch script with the warp sprite (45) whose warps all go to one map.
SCRIPT45 = re.compile(r"^([A-Za-z0-9_@\-]+)(?:\.gat)?,(\d+),(\d+),\d+\t+script\t+[^\t]+\t+(45|111|-1),(?:\d+,\d+,?)?\{")
# ...and an invisible touch area (sprite -1) only for these dungeon passages (S. 18.12 «да»): taken all, the
# job-quest traps would add ~50 false links.
TOUCH_PAIRS = {("jupe_gate", "juperos_02"), ("juperos_02", "jupe_gate"), ("juperos_01", "juperos_02"),
               ("spl_fild01", "nyd_dun01"), ("mosk_in", "mosk_dun02")}
# ...and a clicked hidden NPC (sprite 111) whose warps all go to one OTHER map (S. 18.12: the mosk_dun01/02/03
# milestones, "Step forward." -> warp "mosk_dun02",165,30 -- the only way between those dungeons, so without them
# the client never put them side by side). Same-map 111 jumps (castle switches) are left out.
SWARP = re.compile(r'warp\s+"([A-Za-z0-9_@\-]+)(?:\.gat)?"\s*,\s*(\d+)\s*,\s*(\d+)')

seen, links = set(), set()
def load_conf(path):
    if path in seen or not os.path.exists(os.path.join(root, path)):
        return
    seen.add(path)
    for line in open(os.path.join(root, path), encoding="utf-8", errors="replace"):
        s = line.strip()
        if s.startswith("//"):
            continue
        m = re.match(r"(npc|import)\s*:\s*(\S+)", s)
        if not m:
            continue
        if m.group(1) == "import":
            load_conf(m.group(2))
        else:
            load_npc(m.group(2))

def load_npc(path):
    if path in seen:
        return
    seen.add(path)
    p = os.path.join(root, path)
    if not os.path.exists(p):
        return
    comment = False
    script = None
    for line in open(p, encoding="utf-8", errors="replace"):
        s = line.rstrip("\r\n")
        if comment:  # inside /* ... */
            if "*/" in s:
                comment = False
            continue
        if s.lstrip().startswith("/*") and "*/" not in s:
            comment = True
            continue
        if script is not None:  # inside a touch-warp script: its warp "map",x,y lines, to its closing brace
            for w in SWARP.finditer(s):
                script[4].append((w.group(1).lower(), int(w.group(2)), int(w.group(3))))
            if s.startswith("}"):
                fm, x, y, sprite, dests = script
                maps = {d[0] for d in dests}
                # one map only (a random spot on it, as pay_dun03 -> pay_dun04); not a menu of places
                if len(maps) == 1 and not maps & {"savepoint", "random"} and (sprite == "45" or (sprite == "111" and fm not in maps)
                                                                     or (sprite == "-1" and (fm, next(iter(maps))) in TOUCH_PAIRS)):
                    to, tx, ty = dests[0]
                    links.add((fm, x, y, to, tx, ty))
                script = None
            continue
        m = WARP.match(s)
        if m:
            fm, x, y, sx, sy, to, tx, ty = m.groups()
            links.add((fm.lower(), int(x), int(y), to.lower(), int(tx), int(ty)))
            continue
        m = SCRIPT45.match(s)
        if m and not s.rstrip().endswith("}"):
            script = (m.group(1).lower(), int(m.group(2)), int(m.group(3)), m.group(4), [])

load_conf("npc/scripts_main.conf")
rows = sorted(links)
with open(OUT, "w", encoding="utf-8") as o:
    o.write("// Auto-generated from the server's warp portals (tools/gen_warp_links.py) -- do not edit.\n")
    o.write("// %d portals on %d maps, sorted by map then cell.\n" % (len(rows), len({r[0] for r in rows})))
    o.write('#include "world/WarpLinks.hpp"\n\n#include <algorithm>\n#include <cstring>\n\nnamespace uaro {\n\n')
    o.write("static const WarpLink kWarpLinks[] = {\n")
    for r in rows:
        o.write('    {"%s", %d, %d, "%s", %d, %d},\n' % r)
    o.write("};\n\n")
    o.write("""std::vector<const WarpLink*> warp_links_from(std::string_view from) {
    std::vector<const WarpLink*> out;
    const WarpLink* b = std::begin(kWarpLinks);
    const WarpLink* e = std::end(kWarpLinks);
    const WarpLink* it = std::lower_bound(b, e, from, [](const WarpLink& l, std::string_view m) { return std::string_view(l.from) < m; });
    for (; it != e && std::string_view(it->from) == from; ++it) out.push_back(it);
    return out;
}

std::vector<std::string> warp_neighbors(std::string_view from) {
    std::vector<std::string> out;
    for (const WarpLink* l : warp_links_from(from))
        if (std::string_view(l->to) != from && std::find(out.begin(), out.end(), l->to) == out.end()) out.emplace_back(l->to);
    return out;
}

usize warp_links_count() { return std::size(kWarpLinks); }

}  // namespace uaro
""")
print("%s: %d portals on %d maps, %d conf/npc files read" % (OUT, len(rows), len({r[0] for r in rows}), len(seen)))
