#!/usr/bin/env python3
"""Which items can a player get on our server? sources(root) -> {item id: where from}. What is not in it has no source.

Read from the server's own files: the drops of the monsters that appear (placed, called by scripts, by branches or by
other monsters), shops, the items the loaded scripts give, boxes, forging and brewing. Run by itself: prints the
equipment and the cards without a source."""
import os, re, sys

WORD = re.compile(r"[.@$#']*[A-Za-z_][\w.]*\$?")
GIVES = {"getitem": (0,), "getitem2": (0, 5, 6, 7, 8), "getnameditem": (0,), "rentitem": (0,), "rentitem2": (0, 5, 6, 7, 8), "makeitem": (0,),
         "npcshopitem": None, "npcshopadditem": None, "enchant_set": (2,)}
CALLS = {"monster": (4,), "areamonster": (6,), "summon": (1,)}

def sources(root):
    def lines(path):
        p = os.path.join(root, path)
        if os.path.exists(p):
            for l in open(p, encoding="latin-1"):
                s = l.rstrip("\r\n")
                if s.strip() and not s.lstrip().startswith("//"):
                    yield s
    num = lambda x: int(x) if re.fullmatch(r"-?\d+", x.strip()) else 0

    # ---- the databases
    items, by_name, scripts = {}, {}, {}
    for db in ("db/item_db.txt", "db/item_db2.txt"):
        for l in lines(db):
            f = l.split(",", 19)
            if len(f) == 20 and f[0].strip().isdigit():
                i = int(f[0])
                items[i] = (f[2].strip(), num(f[3]))
                by_name[f[1].strip().lower()] = i
                scripts[i] = f[19]
    drops, mob_name = {}, {}
    for db in ("db/mob_db.txt", "db/mob_db2.txt"):
        for l in lines(db):
            f = l.split("//")[0].split(",")
            if len(f) > 40 and f[0].strip().isdigit():
                m = int(f[0])
                mob_name[m] = f[2].strip()
                drops[m] = [num(f[k]) for k in range(32, min(len(f) - 1, 58), 2) if num(f[k]) and num(f[k + 1]) > 0]
    groups = {}
    def group_file(path):
        for l in lines(path):
            m = re.match(r"\s*import\s*:\s*(\S+)", l)
            if m: group_file(m[1]); continue
            f = l.split("//")[0].split(",")
            if len(f) >= 2 and num(f[0]): groups.setdefault(num(f[0]), set()).add(num(f[1]))
    group_file("db/item_group_db.txt")
    consts = {}
    for l in lines("db/const.txt"):
        f = l.split()
        if len(f) >= 2 and re.fullmatch(r"-?(0x)?[0-9A-Fa-f]+", f[1]): consts[f[0].lower()] = int(f[1], 0)

    # ---- the loaded scripts
    files, seen = [], set()
    def conf(path):
        if path in seen: return
        seen.add(path)
        for l in lines(path):
            m = re.match(r"\s*(npc|import)\s*:\s*(\S+)", l)
            if m and m[1] == "import": conf(m[2])
            elif m and m[2] not in seen: seen.add(m[2]); files.append(m[2])
    conf("npc/scripts_main.conf")

    got, mobs, todo_mob = {}, {}, []
    def item(i, why):
        if i in items and i not in got: got[i] = why
    def give(v, why):
        if v < 0:
            for i in groups.get(-v, ()): item(i, why)
        else: item(v, why)
    def mob(m, why):
        if m in mob_name and m not in mobs: mobs[m] = why; todo_mob.append(m)

    def args(text, at):  # the arguments of a command that starts at `at`, and where they end
        while at < len(text) and text[at] in " \t": at += 1
        depth, out, st, q = 0, [], at, False
        paren = at < len(text) and text[at] == "("
        if paren: at += 1; st = at
        while at < len(text):
            c = text[at]
            if c == '"': q = not q
            elif not q:
                if c in "([": depth += 1
                elif c in ")]":
                    if depth == 0: break
                    depth -= 1
                elif c == "," and depth == 0: out.append(text[st:at]); st = at + 1
                elif c in ";{}": break
            at += 1
        out.append(text[st:at])
        return out, at

    texts = []
    for path in files:
        raw = []
        for l in lines(path):
            p = [x for x in l.split("\t") if x]
            if len(p) >= 4 and p[1] in ("monster", "boss_monster"): mob(num(p[3].split(",")[0]), "spawn " + p[0].split(",")[0]); continue
            if len(p) >= 4 and p[1] in ("shop", "cashshop"):
                for t in p[3].split(",")[1:]: item(num(t.split(":")[0]), "shop " + p[2].split("::")[0] + " " + p[0])
                continue
            raw.append(re.sub(r'(?<![:"/])//(?=[^"]*$).*', "", l))
        texts.append((path, re.sub(r"/\*.*?\*/", "", "\n".join(raw), flags=re.S)))

    func_args = {}   # a function's or a label's name -> argument number -> [(expression, file)]
    assign = {}      # (file or "" for a global one, variable) -> [expression]
    where = lambda v, path: "" if v.startswith(("$", "#")) or not v.startswith((".", "@")) else path
    calls, sets = [], []
    bodies = {}      # file -> [(start, function name)]
    for path, t in texts:
        for m in re.finditer(r"\b(set|setarray|cleararray|copyarray|callfunc|callsub)\b", t):
            a, _ = args(t, m.end())
            if m[1] in ("callfunc", "callsub"):
                f = a[0].strip().strip('"')
                key = f if m[1] == "callfunc" else path + ":" + f
                calls.append((key, a[1:], path, m.start()))
            elif len(a) > 1:
                v = re.match(r"\s*([.@$#']*\w+\$?)", a[0])
                if v: sets.append((v[1], a[1:], path, m.start()))
        for m in re.finditer(r"(?<![\w.@$#])([.@$#]+\w+)(?:\[[^\]\n]*\])?\s*=(?!=)\s*([^;\n]+)", t): sets.append((m[1], [m[2]], path, m.start()))
        b = [(m.start(), m[1].strip()) for m in re.finditer(r"^function\s+script\s+([^\t{]+)", t, re.M)]
        b += [(m.start(), None) for m in re.finditer(r"^[^\s/][^\t\n]*\t+(?:script|duplicate)", t, re.M) if not m[0].startswith("function")]
        b += [(m.start(), path + ":" + m[1]) for m in re.finditer(r"^\s*(\w+):\s*$", t, re.M)]
        bodies[path] = sorted(b, key=lambda x: x[0])

    for key, _, _, _ in calls: func_args.setdefault(key, {})
    def func_at(path, at):  # the function or the label a place belongs to
        for start, name in reversed(bodies.get(path, ())):
            if start <= at and (name is None or name in func_args): return name
        return None
    for key, a, path, at in calls:
        for k, e in enumerate(a): func_args[key].setdefault(k, []).append((e, path, func_at(path, at)))
        func_args[key].setdefault("*", []).extend((e, path, func_at(path, at)) for e in a)
    for v, a, path, at in sets: assign.setdefault((where(v, path), v), []).extend((e, path, func_at(path, at)) for e in a)
    for path, t in texts:
        for m in re.finditer(r"\breturn\b([^;\n]+);", t):
            fn = func_at(path, m.start())
            if fn: assign.setdefault(("returns", fn), []).append((m[1], path, fn))
    parsed = {}
    def look(expr, path):  # the numbers in an expression, and what else it depends on: variables, arguments
        if (expr, path) in parsed: return parsed[expr, path]
        out, more = set(), set()
        for m in re.finditer(r'\bgetd\s*\(\s*"([^"\[]+)', expr):  # the name is put together: every variable that starts so
            more.update(k for k in assign if k[1].startswith(m[1]) and k[0] in ("", path))
        e = re.sub(r'"([^"]*)"', lambda m: m[1].replace(":", " , ") if re.fullmatch(r"[\d:, ]+", m[1]) else str(by_name.get(m[1].lower(), " ")), expr)
        e = re.sub(r"\b(countitem|checkquest|strcharinfo|isequipped|getequipid)\s*\([^()]*\)", " ", e)
        for m in re.finditer(r"\brand\s*\(\s*(\d+)\s*,\s*(\d+)\s*\)", e):
            if int(m[2]) - int(m[1]) < 400: out.update(range(int(m[1]), int(m[2]) + 1))
        for m in re.finditer(r"(\d+)\s*\+\s*rand\s*\(\s*(\d+)\s*\)", e): out.update(range(int(m[1]), int(m[1]) + min(int(m[2]), 400)))
        for m in re.finditer(r"(?<![\w.@$#])(\d{3,})\s*\+\s*[.@$(]|[\w)\]]\s*\+\s*(\d{3,})(?!\w)", e): out.update(range(int(m[1] or m[2]), int(m[1] or m[2]) + 20))
        for m in re.finditer(r"\bgetarg\s*\(\s*(\d+)", e): more.add(int(m[1]))
        for m in re.finditer(r'\bcall(func|sub)\s*\(\s*"?(\w+)', expr): more.add(("returns", m[2] if m[1] == "func" else path + ":" + m[2]))
        if re.search(r"\bgetarg\s*\(\s*[^\d\s]", e): more.add("*")  # any of them
        e = re.sub(r"\[[^\]]*\]", " ", e)  # an index is no item
        for m in re.finditer(r"(?<![\w.@$#])-?\d+(?!\w)", e): out.add(int(m[0]))
        for m in WORD.finditer(e):
            w = m[0]
            if w.lower() in by_name: out.add(by_name[w.lower()])
            elif w.lower() in consts: out.add(consts[w.lower()])
            if w[0] in ".@$" and (where(w, path), w) in assign: more.add((where(w, path), w))
        parsed[expr, path] = out, more
        return out, more
    # the variables and the functions' arguments as one graph: the numbers flow along it until nothing new comes
    nums, users = {}, {}
    def depends(expr, path, fn):
        out, more = look(expr, path)
        return out, [d if isinstance(d, tuple) else (fn, d) for d in more if isinstance(d, tuple) or fn]
    def node(key, exprs):
        have = nums.setdefault(key, set())
        for e, p2, fn in exprs:
            out, deps = depends(e, p2, fn)
            have |= out
            for d in deps: users.setdefault(d, set()).add(key)
    for key, exprs in assign.items(): node(key, exprs)
    for fn, a in func_args.items():
        for k, exprs in a.items(): node((fn, k), exprs)
    todo = [k for k in nums if nums[k]]
    while todo:
        k = todo.pop()
        for u in users.get(k, ()):
            n = len(nums[u])
            nums[u] |= nums[k]
            if len(nums[u]) > n: todo.append(u)
    def values(expr, path, at):  # every number an expression can come to, roughly
        out, deps = depends(expr, path, func_at(path, at))
        return out.union(*(nums.get(d, ()) for d in deps))

    def run(path, t, why):
        for m in re.finditer(r"(?<![\w.@$#'\"])(" + "|".join(list(GIVES) + list(CALLS)) + r")\b(?!\s*=)", t):
            a, _ = args(t, m.end())
            if m[1] in GIVES:
                for k in GIVES[m[1]] if GIVES[m[1]] is not None else range(len(a)):
                    if k < len(a):
                        for v in values(a[k], path, m.start()):
                            for n in range(3 if m[1] == "enchant_set" else 1): give(v + n, why)  # a stone of three strengths
            else:
                for k in CALLS[m[1]]:
                    if k < len(a):
                        for v in values(a[k], path, m.start()):
                            if v > 1000: mob(v, "called by " + why)
    for path, t in texts: run(path, t, "script " + path)

    # ---- what the server gives by itself
    for l in lines("conf/char_athena.conf"):
        m = re.match(r"start_(?:weapon|armor|items?)\s*:\s*(.+)", l)
        if m:
            for v in re.findall(r"\d+", m[1]): item(int(v), "a new character")
    for m in list(range(1324, 1364)): mob(m, "castle treasure")
    for name in ("mob_branch", "mob_boss", "mob_poring", "mob_pouch"):
        for l in lines("db/" + name + ".txt"): mob(num(l.split(",")[0]), name)
    for l in lines("db/achievement_db.txt"):
        for v in re.findall(r"\b\d{3,}\b", l.split("//")[0]): item(int(v), "achievement")
    skills = {}
    for l in lines("db/skill_db.txt"):
        f = l.split("//")[0].split(",")
        if len(f) > 15: skills[num(f[0])] = f[15].strip()
    callers = {}
    for db in ("db/mob_skill_db.txt", "db/mob_skill_db2.txt"):
        for l in lines(db):
            f = l.split("//")[0].split(",")
            if len(f) > 12 and re.search(r"SUMMON|METAMORPH|TRANSFORM|MOBPROV|CALLSLAVE", skills.get(num(f[3]), "")):
                callers.setdefault(num(f[0]), set()).update(num(x) for x in f[12:17] if num(x) > 1000)
    made = []
    for l in lines("db/produce_db.txt"):
        f = [num(x) for x in l.split("//")[0].split(",")]
        if f[0]: made.append((f[0], [m for m in f[4::2] if m]))
    for l in lines("db/create_arrow_db.txt"):
        f = [num(x) for x in l.split("//")[0].split(",")]
        for k in range(1, len(f), 2): made.append((f[k], [f[0]]))
    eggs = [(num(f[3]), num(f[0])) for f in (l.split(",") for l in lines("db/pet_db.txt")) if len(f) > 4]

    done = set()
    while True:  # one thing leads to another: a box to its content, a monster to its drops
        before = (len(got), len(mobs), len(done))
        while todo_mob:
            m = todo_mob.pop()
            for i in drops.get(m, ()): item(i, "drop of " + mob_name[m])
            for s in callers.get(m, ()): mob(s, "called by " + mob_name[m])
        for i in list(got):
            if i in done: continue
            done.add(i)
            s = scripts[i]
            run("item %d" % i, s, "from " + items[i][0])
            for m in re.finditer(r"bAddMonsterDropItem(?:Group)?\s*,\s*(\d+)", s): item(int(m[1]), "bonus of " + items[i][0])
        for p, mats in made:
            if p not in got and all(m in got for m in mats): item(p, "crafted")
        for e, m in eggs:
            if m in mobs: item(e, "tamed")
        if before == (len(got), len(mobs), len(done)): break
    return got, items, mobs, mob_name

if __name__ == "__main__":
    got, items, mobs, mob_name = sources(sys.argv[1] if len(sys.argv) > 1 else "/root/uAthena")
    if len(sys.argv) > 2:
        for i in map(int, sys.argv[2:]): print(i, items.get(i), "<-", got.get(i))
        sys.exit()
    for t, name in ((4, "weapons"), (5, "armor"), (6, "cards"), (10, "ammunition")):
        have = [i for i in items if items[i][1] == t]
        none = [i for i in have if i not in got]
        print("== %s: %d, without a source %d" % (name, len(have), len(none)))
        print("; ".join("%d %s" % (i, items[i][0]) for i in none))
    print("monsters that appear: %d of %d" % (len(mobs), len(mob_name)))
