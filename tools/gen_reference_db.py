#!/usr/bin/env python3
# Regenerate src/resource/EmbeddedReference.cpp -- the data of the in-game Reference window (S. 2026-11-23, after
# uaRO HD's «Довідник»): monsters (level, HP, exp, element, race, size, ATK/DEF, drops with chances, MVP drops)
# and where each one is spawned, items (type, prices, weight, ATK/DEF, slots, equip level), all from the server.
# Follows npc/scripts_main.conf like the map-server. Usage (from the client root):
#   python3 tools/gen_reference_db.py /path/to/uAthena
import os, re, struct, sys, zlib

root = sys.argv[1] if len(sys.argv) > 1 else "../uAthena"
OUT = "src/resource/EmbeddedReference.cpp"

def num(x):
    x = x.strip()
    try:
        return int(x, 0)
    except ValueError:
        return 0

def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'

mobs = {}
for name in ("db/mob_db.txt", "db/mob_db2.txt"):
    p = os.path.join(root, name)
    if not os.path.exists(p):
        continue
    for line in open(p, encoding="utf-8", errors="replace"):
        s = line.split("//")[0].strip()
        f = s.split(",")
        if len(f) < 56 or not f[0].strip().isdigit():
            continue
        mid = int(f[0])
        drops = []
        for k in range(38, 56, 2):
            iid, rate = num(f[k]), num(f[k + 1])
            if iid > 0 and rate > 0:
                drops.append((iid, rate, 1 if k == 54 else 0))
        mvp = []
        for k in range(32, 38, 2):
            iid, rate = num(f[k]), num(f[k + 1])
            if iid > 0 and rate > 0:
                mvp.append((iid, rate, 2))
        mobs[mid] = dict(name=f[3].strip(), lv=num(f[4]), hp=num(f[5]), exp=num(f[7]), jexp=num(f[8]),
                         atk1=num(f[10]), atk2=num(f[11]), df=num(f[12]), mdf=num(f[13]), size=num(f[22]),
                         race=num(f[23]), ele=num(f[24]), mode=num(f[25]), mexp=num(f[30]), drops=mvp + drops)

STAT = {"bStr": "STR", "bAgi": "AGI", "bVit": "VIT", "bInt": "INT", "bDex": "DEX", "bLuk": "LUK", "bAllStats": "All stats",
        "bMaxHP": "Max HP", "bMaxSP": "Max SP", "bMaxHPrate": "Max HP %", "bMaxSPrate": "Max SP %", "bAtk": "ATK",
        "bDef": "DEF", "bMdef": "MDEF", "bHit": "HIT", "bFlee": "FLEE", "bFlee2": "Perfect Dodge", "bCritical": "CRIT",
        "bAspdRate": "ASPD %", "bMatkRate": "MATK %", "bAtkRate": "ATK %", "bSpeedRate": "Move speed %",
        "bHPrecovRate": "HP recovery %", "bSPrecovRate": "SP recovery %", "bCastrate": "Cast time %",
        "bUseSPrate": "SP cost %", "bDelayRate": "Skill delay %", "bBaseAtk": "ATK", "bMatk": "MATK"}
def amount(x):
    x = x.strip()
    m = re.match(r"rand\(\s*(-?\d+)\s*,\s*(-?\d+)\s*\)", x)
    return "%s-%s" % (m.group(1), m.group(2)) if m else x
def args2(x):
    d = 0
    for i, c in enumerate(x):
        if c == "(": d += 1
        elif c == ")": d -= 1
        elif c == "," and d == 0: return x[:i], x[i + 1:]
    return x, "0"
# skill id / constant (TF_HIDING) -> its name ("Hiding"), from the server's skill_db (S. 2026-12-04: "скилл не по
# коду указывать, а нормально писать")
SKILL = {}
for line in open(os.path.join(root, "db", "skill_db.txt"), encoding="utf-8", errors="replace"):
    f = [x.strip() for x in line.split("//")[0].split(",")]
    if len(f) >= 17 and f[0].isdigit():
        SKILL[f[0]] = SKILL[f[15]] = ",".join(f[16:]).strip() or f[15]
def skname(x):
    x = x.strip().strip('"').strip()
    return SKILL.get(x, x)
SKILL_FX = [  # (regex on one statement, text); {s} = the skill's name, {l} = its level, {n} = the number
    (r'skill\s+("?\w+"?)\s*,\s*(\d+)(?:\s*,.*)?$', "Enables skill {s} Lv.{l}"),
    (r'itemskill\s+("?\w+"?)\s*,\s*(\d+)(?:\s*,.*)?$', "Casts {s} Lv.{l}"),
    (r'bonus2\s+bSkillAtk\s*,\s*("?\w+"?)\s*,\s*(.+)$', "{s} damage +{l}%"),
    (r'bonus2\s+bCastrate\s*,\s*("?\w+"?)\s*,\s*(-?\d+)$', "{s} cast time {l}%"),
    (r'bonus2\s+bSkillHeal\s*,\s*("?\w+"?)\s*,\s*(-?\d+)$', "{s} heal +{l}%"),
    (r'bonus3\s+bAutoSpell\s*,\s*("?\w+"?)\s*,\s*(\d+)\s*,\s*(\d+)$', "Autocast {s} Lv.{l} on attack ({n}/10 %)"),
    (r'bonus3\s+bAutoSpellWhenHit\s*,\s*("?\w+"?)\s*,\s*(\d+)\s*,\s*(\d+)$', "Autocast {s} Lv.{l} when hit ({n}/10 %)"),
    (r'bonus3\s+bAddEffOnSkill\s*,\s*("?\w+"?)\s*,\s*Eff_(\w+)\s*,\s*(\d+)$', "{s}: {l} chance {n}/100 %"),
    (r'skilleffect\s+("?\w+"?)\s*,\s*(\d+)$', None),
]
def summary(script):
    out = []
    for st in [t.strip() for t in script.split(";") if t.strip()]:
        hit = False
        for rx, text in SKILL_FX:
            m = re.match(rx, st)
            if m:
                hit = True
                if text:
                    g = m.groups() + ("",)
                    out.append(text.format(s=skname(g[0]), l=g[1].replace("_", " ").title() if not g[1].lstrip("-").isdigit() else g[1], n=g[2]))
                break
        if hit:
            continue
        m = re.match(r"itemheal\s+(.+)$", st)
        if m:
            a1, a2 = args2(m.group(1))
            hp, sp = amount(a1), amount(a2)
            if hp not in ("0", ""): out.append("Restores %s HP" % hp)
            if sp not in ("0", ""): out.append("Restores %s SP" % sp)
            continue
        m = re.match(r"percentheal\s+(.+)$", st)
        if m:
            a1, a2 = args2(m.group(1))
            if a1.strip() != "0": out.append("Restores %s%% HP" % a1.strip())
            if a2.strip() != "0": out.append("Restores %s%% SP" % a2.strip())
            continue
        m = re.match(r"bonus\s+(\w+)\s*,\s*(-?\w+)$", st)
        if m and m.group(1) in STAT:
            v = m.group(2)
            out.append("%s %s%s" % (STAT[m.group(1)], "+" if not v.startswith("-") else "", v))
            continue
        m = re.match(r"sc_start\s+SC_(\w+)\s*,\s*(\d+)", st)
        if m:
            out.append("Effect: %s (%d s)" % (m.group(1).replace("_", " ").title(), int(m.group(2)) // 1000))
            continue
        if st.startswith(("getitem", "if", "else", "set ", "end", "{", "}", "specialeffect", "misceffect")) or len(st) > 70:
            continue
        out.append(st)
        if len(out) >= 8:
            break
    return "; ".join(out)[:300]
items = {}
use_script = {}
for name in ("db/item_db.txt", "db/item_db2.txt"):
    p = os.path.join(root, name)
    if not os.path.exists(p):
        continue
    for line in open(p, encoding="utf-8", errors="replace"):
        s = line.strip()
        if not s or s.startswith("//"):
            continue
        f = s.split(",", 19)
        if len(f) < 17 or not f[0].strip().isdigit():
            continue
        sc = ""
        if len(f) > 19:
            use_script[int(f[0])] = f[19].split("},{")[0].strip().lstrip("{") if num(f[3]) in (0, 2, 11, 18) else ""
            m = re.match(r"\s*\{(.*?)\}", f[19])
            if m: sc = summary(m.group(1))
        items[int(f[0])] = dict(name=f[2].strip(), type=num(f[3]), buy=num(f[4]), sell=num(f[5]),
                                w=num(f[6]), atk=num(f[7]), df=num(f[8]), slots=num(f[10]), elv=num(f[16]), sc=sc,
                                wlv=num(f[15]), refineable=1 if f[17].strip() in ("", "1") else 0)

# What opening an item gives: {box: [(item, amount, chance %)]}
const = {}
for line in open(os.path.join(root, "db/const.txt"), encoding="utf-8", errors="replace"):
    f = line.split("//")[0].split()
    if len(f) >= 2 and re.fullmatch(r"-?\d+", f[1]):
        const[f[0]] = int(f[1])
groups = {}  # group -> {item: its share of the draws}, as itemdb_read_itemgroup_sub reads them
def read_group(path):
    for line in open(os.path.join(root, path), encoding="utf-8", errors="replace"):
        if line.startswith("//"):
            continue
        m = re.match(r"import:\s*(\S+)", line)
        if m:
            read_group(m.group(1))
            continue
        f = line.split(",")
        if len(f) >= 3 and f[0].strip().isdigit() and num(f[1]) in items:
            g = groups.setdefault(int(f[0]), {})
            g[num(f[1])] = g.get(num(f[1]), 0) + num(re.match(r"\s*(\d*)", f[2]).group(1))
read_group("db/item_group_db.txt")
def drawn(x):
    """The item expression of a getitem -> {item: chance}"""
    x = x.strip()
    if x.isdigit():
        return {int(x): 1.0}
    m = re.fullmatch(r"groupranditem\s*\(\s*(\w+)\s*\)", x)
    if m:
        g = groups.get(int(m[1]) if m[1].isdigit() else const.get(m[1], 0), {})
        return {i: c / sum(g.values()) for i, c in g.items() if c}
    m = re.fullmatch(r"rand\(\s*(\d+)\s*,\s*(\d+)\s*\)", x)
    ids = range(int(m[1]), int(m[2]) + 1) if m else []
    m = re.fullmatch(r'callfunc\s*\(\s*"F_RandMes"\s*,\s*(\d+)\s*,([\d\s,]+)\)', x)
    if m:
        ids = [int(v) for v in m[2].split(",")][:int(m[1])]
    return {i: ids.count(i) / len(ids) for i in ids}
boxes = {}
for iid, script in use_script.items():
    if iid not in items:
        continue
    gives = {}  # (item, amount) -> the chance that no statement gives it
    sides = re.search(r"set\s+(\.@\w+)\s*,\s*rand\(1,(\d+)\)", script)
    for st in script.split(";"):
        m = re.search(r"(?:^|\s|\))getitem\s+(.+)$", st.strip())
        if not m:
            continue
        a = args2(m[1])
        if not a[1].strip().isdigit():
            print("a box with an amount not understood:", iid, st.strip()); continue
        odds = 1.0
        if re.match(r"(else\s+)?if\b", st.strip()):  # the joke boxes: if (.@r == 6) getitem ...
            if not (sides and re.search(re.escape(sides[1]) + r"\s*==\s*\d+\s*\)\s*getitem", st)):
                print("a box with a condition not understood:", iid, st.strip()); continue
            odds = 1.0 / int(sides[2])
        got = drawn(a[0])
        if not got:
            print("a box with contents not understood:", iid, st.strip())
        for i, p in got.items():
            if i in items and i != iid:
                k = (i, int(a[1]))
                gives[k] = gives.get(k, 1.0) * (1.0 - p * odds)
    if gives:
        boxes[iid] = sorted(((i, n, 100.0 * (1.0 - no)) for (i, n), no in gives.items()), key=lambda c: (-round(c[2], 6), c[0]))
sys.dont_write_bytecode = True
import item_sources
box_found = item_sources.sources(root)[0]

refine_rows = []
for line in open(os.path.join(root, "db/refine_db.txt"), encoding="utf-8", errors="replace"):
    s = line.split("//")[0].strip()
    if s:
        refine_rows.append([num(x) for x in s.split(",") if x.strip()])
refine_rows = refine_rows[:5]
# db/pet_db.txt: the tameable monsters -> lure item and capture rate (per 10000), for the target card's chance
pets = {}
for line in open(os.path.join(root, "db/pet_db.txt"), encoding="utf-8", errors="replace"):
    f = line.split("//")[0].split(",")
    if len(f) > 13 and f[0].strip().isdigit():
        pets[int(f[0])] = (num(f[3]), num(f[13]), num(f[4]))
# db/produce_db.txt: what each craftable item is made with (its required skill), for the craft list's chance
produce = {}
for line in open(os.path.join(root, "db/produce_db.txt"), encoding="utf-8", errors="replace"):
    f = line.split("//")[0].split(",")
    if len(f) > 3 and f[0].strip().isdigit():
        iid, sk = int(f[0]), num(f[2])
        if iid not in produce or sk == 228:  # an item made by several skills: Pharmacy wins
            produce[iid] = sk
assert len(refine_rows) == 5 and all(len(r) >= 13 for r in refine_rows), "refine_db.txt: 5 rows of 13 numbers"

spawns = {}  # mob -> {map: [count, delay]}
npcs = []     # (map, name, x, y, kind 0 npc / 1 shop, sprite class, key of what it sells)
sells = {}    # key (a shop's or a script's unique name) -> [(item, price, -1 = the item's own)]
script_shops = {}  # a script's unique name -> the shops it opens (callshop)
SPRITE = {}   # an NPC's sprite may be a name (4_M_SAGE_A)
if os.path.exists(os.path.join(root, "db/npc_sprite_db.txt")):
    for line in open(os.path.join(root, "db/npc_sprite_db.txt"), encoding="utf-8", errors="replace"):
        f = line.split("//")[0].strip().split(",")
        if len(f) >= 2 and re.match(r"-?\d+$", f[0]):
            SPRITE[f[1].strip().upper()] = int(f[0])
UNSEEN = {-1, 111, 139}
def unique(n):  # "Shown#x::unique", or the whole name
    return n.split("::")[-1].strip()
warps = []    # (map, x, y, to, tx, ty, 1 = an NPC to talk to)
shop_items = {}  # item id -> "npc name (map x,y)" of the first shop selling it
hidden_shops = []  # (unique name, shown name, item ids) of the shops without a place on a map, opened by a script (callshop)
script_strings = set()  # every "text" in the loaded scripts: a hidden shop that none of them names cannot be opened
def npc_name(n):
    n = n.split("::")[0]
    return n.split("#")[0].strip()
seen = set()
def load_conf(path):
    if path in seen or not os.path.exists(os.path.join(root, path)):
        return
    seen.add(path)
    for line in open(os.path.join(root, path), encoding="utf-8", errors="replace"):
        s = line.strip()
        if s.startswith("//"):
            continue
        m = re.match(r"(npc|import)\s*:\s*(\S+)", s)
        if m:
            (load_conf if m.group(1) == "import" else load_npc)(m.group(2))
# S. 2026-12-05: most dungeons are entered through a script NPC (`warp "prt_sewb1",131,247;`), not a warp object.
# A placed script NPC that warps to 1-3 other maps counts as a warp from its cell (more = a teleporter, left out).
SCRIPT_WARP = re.compile(r'\bwarp\s*\(?\s*"([A-Za-z0-9_@]+?)(?:\.gat)?"\s*,\s*(\d+)\s*,\s*(\d+)')
def flush_script_warps(cur):
    if cur and 1 <= len(cur[3]) <= 3:
        for to, (tx, ty) in cur[3].items():
            if cur[0] == "new_zone01":  # Shion throws out those who are no novices: no way for a novice
                continue
            warps.append((cur[0], cur[1], cur[2], to, tx, ty, 1))
def sprite_id(s):  # -1 = none, or a name nobody knows
    return int(s) if re.match(r"-?\d+$", s) else SPRITE.get(s.upper(), -1)
def load_npc(path):
    p = os.path.join(root, path)
    if not os.path.exists(p):
        return
    cur = None  # (map, x, y, {to: (tx, ty)}) of the placed script NPC being read
    script = None  # the unique name of the script being read
    for line in open(p, encoding="utf-8", errors="replace"):
        if line.lstrip().startswith("//"):
            continue
        script_strings.update(re.findall(r'"([^"]*)"', line))
        parts = [x for x in line.rstrip("\r\n").split("\t") if x != ""]
        if len(parts) >= 3 and parts[1] in ("script", "warp", "shop", "cashshop", "monster", "boss_monster", "mapflag") \
                or len(parts) >= 3 and parts[1].startswith("duplicate("):
            flush_script_warps(cur)
            cur = None
            script = unique(parts[2]) if parts[1] == "script" else None
            a = parts[0].split(",")
            if parts[1] == "script" and len(a) >= 3 and a[0].strip() != "-":
                cur = (a[0].replace(".gat", "").strip(), num(a[1]), num(a[2]), {})
        if script:
            for name in re.findall(r'\bcallshop\s*\(?\s*"([^"]+)"', line.split("//")[0]):
                script_shops.setdefault(script, []).append(name)
        if cur is not None:
            for to, tx, ty in SCRIPT_WARP.findall(line):
                if to != cur[0] and to not in ("SavePoint", "Random"):
                    cur[3].setdefault(to, (int(tx), int(ty)))
        if len(parts) >= 4 and parts[1] == "warp":
            a, b = parts[0].split(","), parts[3].split(",")
            if len(a) >= 3 and len(b) >= 5:
                warps.append((a[0].replace(".gat", "").strip(), num(a[1]), num(a[2]), b[2].replace(".gat", "").strip(), num(b[3]), num(b[4]), 0))
            continue
        if len(parts) >= 4 and (parts[1] in ("script", "shop", "cashshop") or parts[1].startswith("duplicate(")):
            a = parts[0].split(",")
            spr = parts[3].split(",")[0].strip()
            if parts[1] in ("shop", "cashshop"):
                ids = [tok.split(":")[0].strip() for tok in parts[3].split(",")[1:]]
                ids = [int(i) for i in ids if i.isdigit()]
                sells[unique(parts[2])] = [(int(i), int(v)) for i, v in re.findall(r"(?:^|,)\s*(\d+)\s*:\s*(-?\d+)", parts[3])]
                if a[0].strip() == "-":
                    hidden_shops.append((parts[2].split("::")[-1].strip(), npc_name(parts[2]), ids))
                    ids = []
                for iid in ids:
                    if iid not in shop_items:
                        shop_items[iid] = "%s (%s %s,%s)" % (npc_name(parts[2]), a[0].replace(".gat", "").strip(), a[1].strip() if len(a) > 1 else "", a[2].strip() if len(a) > 2 else "")
            if len(a) >= 3 and a[0] != "-" and sprite_id(spr) not in UNSEEN:
                nm = npc_name(parts[2])
                if nm:
                    npcs.append((a[0].replace(".gat", "").strip(), nm, num(a[1]), num(a[2]), 0 if parts[1] in ("script",) or parts[1].startswith("duplicate(") else 1, sprite_id(spr),
                                 parts[1][10:].rstrip(") ") if parts[1].startswith("duplicate(") else unique(parts[2])))
            continue
        if len(parts) < 4 or parts[1] not in ("monster", "boss_monster"):
            continue
        mp = parts[0].split(",")[0].replace(".gat", "").strip()
        f = parts[3].split(",")
        if not f[0].strip().isdigit():
            continue
        mob, cnt = int(f[0]), (num(f[1]) if len(f) > 1 else 1)
        d = num(f[2]) if len(f) > 2 else 0
        e = spawns.setdefault(mob, {}).setdefault(mp, [0, 0])
        e[0] += cnt
        e[1] = max(e[1], d)
    flush_script_warps(cur)
load_conf("npc/scripts_main.conf")
for unique, shown, ids in hidden_shops:
    if unique in script_strings:
        for iid in ids:
            shop_items.setdefault(iid, shown + " (a script's shop)")

# element table: attr_fix.txt, 4 levels x 10 x 10 (rows = attack element, columns = defense element)
attr = []
p = os.path.join(root, "db/attr_fix.txt")
if os.path.exists(p):
    for line in open(p, encoding="utf-8", errors="replace"):
        s2 = line.split("//")[0].strip()
        if not s2 or "\t" in line.split("//")[0] and re.match(r"^\d+,\d+", s2):
            continue
        vals = [v for v in s2.replace(" ", "").split(",") if v != ""]
        if len(vals) == 10 and all(v.lstrip("-").isdigit() for v in vals):
            attr.extend(int(v) for v in vals)
attr = (attr + [100] * 400)[:400]
npcs.sort()
warps.sort()

# The walkable parts of each map, for the way guide (S. 30.12): a house map holds many rooms with no way between them, so
# "the same map" is not enough. Every warp and NPC gets the number of the part it stands in, 1 = the largest, from the
# server's map cache; 0 = not known. A diagonal step needs both its sides free, so 4-connected parts are the right ones.
def load_parts(path):
    parts = {}
    with open(path, "rb") as f:
        data = f.read()
    hs, es, n, _ = struct.unpack_from("<4i", data, 0)
    for i in range(n):
        fn, xs, ys, _, pos, comp, clen = struct.unpack_from("<32s6i", data, hs + i * es)
        fn = fn.split(b"\0")[0].decode("latin-1").replace(".gat", "")
        if not fn or xs <= 0 or ys <= 0:
            continue
        raw = zlib.decompress(data[pos:pos + clen]) if comp else data[pos:pos + xs * ys]
        parts[fn] = (xs, ys, raw)
    return parts
def label(xs, ys, raw):
    free = bytearray(0 if c in (1, 5) else 1 for c in raw)
    for x in range(xs):
        free[(ys - 1) * xs + x] = 0
    for y in range(ys):
        free[y * xs + xs - 1] = 0
    ids, sizes = [0] * (xs * ys), []
    for s in range(xs * ys):
        if not free[s] or ids[s]:
            continue
        k, todo, i = len(sizes) + 1, [s], 0
        ids[s] = k
        while i < len(todo):
            c = todo[i]
            i += 1
            for d in ((c - 1) if c % xs else -1, c + 1 if c % xs < xs - 1 else -1, c - xs, c + xs):
                if 0 <= d < xs * ys and free[d] and not ids[d]:
                    ids[d] = k
                    todo.append(d)
        sizes.append(len(todo))
    rank = {k: r + 1 for r, k in enumerate(sorted(range(1, len(sizes) + 1), key=lambda k: -sizes[k - 1]))}
    return ids, rank, sizes
cache = os.path.join(root, "db/mapinfo.txt")
gats = load_parts(cache) if os.path.exists(cache) else {}
labels = {}
def part_at(mp, x, y):
    if mp not in gats:
        return 0
    xs, ys, raw = gats[mp]
    if mp not in labels:
        labels[mp] = label(xs, ys, raw)
    ids, rank, sizes = labels[mp]
    best = None  # a part of 20 cells or more first: a merchant's own cell behind the counter leads nowhere
    for dy in range(-5, 6):
        for dx in range(-5, 6):
            cx, cy = x + dx, y + dy
            if 0 <= cx < xs and 0 <= cy < ys and ids[cy * xs + cx]:
                k = ids[cy * xs + cx]
                d = (sizes[k - 1] < 20, max(abs(dx), abs(dy)))
                if best is None or d < best[0]:
                    best = (d, k)
    return min(rank[best[1]], 255) if best else 0
mob_ids = sorted(mobs)
item_ids = sorted(items)
with open(OUT, "w", encoding="utf-8") as o:
    o.write("// Auto-generated from the server's db/ + npc/ (tools/gen_reference_db.py) -- do not edit.\n")
    o.write("// %d monsters (%d spawned), %d items.\n" % (len(mob_ids), len(spawns), len(item_ids)))
    o.write('#include "resource/EmbeddedReference.hpp"\n\nnamespace uaro::ref {\n\n')
    o.write("static const Drop kDrops[] = {\n")
    dofs = {}
    n = 0
    for mid in mob_ids:
        dofs[mid] = n
        for iid, rate, kind in mobs[mid]["drops"]:
            o.write("    {%d, %d, %d},\n" % (iid, rate, kind)); n += 1
    o.write("    {0, 0, 0}};\n\nstatic const Spawn kSpawns[] = {\n")
    sofs = {}
    n2 = 0
    for mid in mob_ids:
        sofs[mid] = n2
        for mp, (cnt, d) in sorted(spawns.get(mid, {}).items()):
            o.write("    {%s, %d, %d},\n" % (cstr(mp), cnt, d)); n2 += 1
    o.write('    {"", 0, 0}};\n\nstatic const Mob kMobs[] = {\n')
    for mid in mob_ids:
        m = mobs[mid]
        o.write("    {%d, %s, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d, %d},\n" % (
            mid, cstr(m["name"]), m["lv"], m["hp"], m["exp"], m["jexp"], m["atk1"], m["atk2"], m["df"], m["mdf"],
            m["size"], m["race"], m["ele"], 1 if m["mexp"] > 0 else 0, dofs[mid], len(m["drops"]), sofs[mid],
            len(spawns.get(mid, {})), 1 if m["mode"] & 0x04 else 0,
            1 if (m["mode"] & 0x20) and m["mexp"] == 0 else 0))  # boss: mob_db Mode 0x20, not an MVP
    o.write("};\n\nstatic const Item kItems[] = {\n")
    for iid in item_ids:
        it = items[iid]
        o.write("    {%d, %s, %d, %d, %d, %d, %d, %d, %d, %d, %s, %d, %d},\n" % (iid, cstr(it["name"]), it["type"],
                it["buy"], it["sell"], it["w"], it["atk"], it["df"], it["slots"], it["elv"], cstr(it["sc"]), it["wlv"],
                it["refineable"]))
    o.write("};\n\n")
    # db/refine_db.txt: armor, weapon Lv 1..4 -> the safe level and the +1..+10 chances (status.c percentrefinery)
    o.write("static const RefineRow kRefine[5] = {\n")
    for r in refine_rows:
        o.write("    {%d, {%s}},\n" % (r[2], ", ".join(str(v) for v in r[3:13])))
    o.write("};\nconst RefineRow* refineTable() { return kRefine; }\n\n")
    o.write("static const Pet kPets[] = {\n")
    for mid in sorted(pets):
        o.write("    {%d, %d, %d, %d},\n" % (mid, pets[mid][0], pets[mid][1], pets[mid][2]))
    o.write("};\nconst Pet* pets(std::size_t& n) { n = sizeof(kPets) / sizeof(kPets[0]); return kPets; }\n\n")
    o.write("static const Produce kProduce[] = {\n")
    for iid in sorted(produce):
        o.write("    {%d, %d},\n" % (iid, produce[iid]))
    o.write("};\nconst Produce* produce(std::size_t& n) { n = sizeof(kProduce) / sizeof(kProduce[0]); return kProduce; }\n\n")
    o.write("static const Content kContents[] = {\n")
    at = 0
    first = {}
    for iid in sorted(boxes):
        first[iid] = at
        for i, n_, p in boxes[iid]:
            o.write("    {%d, %d, %sf},\n" % (i, n_, ("%.6g" % p) if "." in "%.6g" % p else "%.6g.0" % p)); at += 1
    o.write("};\nconst Content* contents() { return kContents; }\nstatic const Box kBoxes[] = {\n")
    for iid in sorted(boxes):
        o.write("    {%d, %d, %d, %s},\n" % (iid, first[iid], len(boxes[iid]), "true" if iid in box_found else "false"))
    o.write("};\nconst Box* boxes(std::size_t& n) { n = sizeof(kBoxes) / sizeof(kBoxes[0]); return kBoxes; }\n\n")
    print("%d boxes (%d a player can get), %d contents" % (len(boxes), sum(i in box_found for i in boxes), at))
    o.write("static const Npc kNpcs[] = {\n")
    sales, sale_at = [], {}  # the same goods are written once
    for mp, nm, x, y, k, cls, key in npcs:
        goods = []
        for iid, price in [g for n in ([key] if k == 1 else script_shops.get(key, [])) for g in sells.get(n, [])]:
            if iid in items and iid not in [g[0] for g in goods]:  # the server leaves out what its item db has not
                it = items[iid]
                goods.append((iid, price if price >= 0 else it["buy"] or it["sell"] * 2))
        goods = tuple(goods)
        if goods and goods not in sale_at:
            sale_at[goods] = len(sales)
            sales.extend(goods)
        o.write("    {%s, %s, %d, %d, %d, %d, %d, %d, %d},\n" % (cstr(mp), cstr(nm), x, y, k, cls, part_at(mp, x, y), sale_at.get(goods, 0), len(goods)))
    assert len(sales) < 65536
    o.write('    {"", "", 0, 0, 0, 0, 0, 0, 0}};\nstatic const Sale kSales[] = {\n')
    for g in sales:
        o.write("    {%d, %d},\n" % g)
    o.write("    {0, 0}};\nstatic const MapSize kMapSizes[] = {\n")
    for mp in sorted({n[0] for n in npcs if n[0] in gats}):
        o.write("    {%s, %d, %d},\n" % (cstr(mp), gats[mp][0], gats[mp][1]))
    o.write('    {"", 0, 0}};\nstatic const Warp kWarps[] = {\n')
    for mp, x, y, to, tx, ty, talk in warps:
        o.write("    {%s, %d, %d, %s, %d, %d, %d, %d, %d},\n" % (cstr(mp), x, y, cstr(to), tx, ty, part_at(mp, x, y), part_at(to, tx, ty), talk))
    o.write('    {"", 0, 0, "", 0, 0, 0, 0, 0}};\nstatic const short kAttr[400] = {\n')
    for i in range(0, 400, 20):
        o.write("    " + ", ".join(str(v) for v in attr[i:i + 20]) + ",\n")
    o.write("};\n\n")
    o.write("static const ShopItem kShopItems[] = {\n")
    for iid in sorted(shop_items):
        o.write("    {%d, %s},\n" % (iid, cstr(shop_items[iid])))
    o.write('    {0, ""}};\n')
    o.write("const ShopItem* shopItems(std::size_t& n) { n = sizeof(kShopItems) / sizeof(kShopItems[0]) - 1; return kShopItems; }\n")
    o.write("const Npc* npcs(std::size_t& n) { n = sizeof(kNpcs) / sizeof(kNpcs[0]) - 1; return kNpcs; }\n")
    o.write("const Sale* sales() { return kSales; }\n")
    o.write("const MapSize* mapSizes(std::size_t& n) { n = sizeof(kMapSizes) / sizeof(kMapSizes[0]) - 1; return kMapSizes; }\n")
    o.write("const Warp* warps(std::size_t& n) { n = sizeof(kWarps) / sizeof(kWarps[0]) - 1; return kWarps; }\n")
    o.write("int attrFix(int level, int atk, int def) { return kAttr[((level - 1) * 10 + atk) * 10 + def]; }\n")
    o.write("const Mob* mobs(std::size_t& n) { n = sizeof(kMobs) / sizeof(kMobs[0]); return kMobs; }\n")
    o.write("const Item* items(std::size_t& n) { n = sizeof(kItems) / sizeof(kItems[0]); return kItems; }\n")
    o.write("const Drop* drops() { return kDrops; }\n")
    o.write("const Spawn* spawns() { return kSpawns; }\n\n}  // namespace uaro::ref\n")
print("%s: %d monsters, %d spawned, %d items, %d npcs, %d warps, %d shop items, %d sellers" % (OUT, len(mob_ids), len(spawns), len(item_ids), len(npcs), len(warps), len(shop_items),
      sum(1 for n in npcs if n[4] == 1 or n[6] in script_shops)))
