#!/usr/bin/env python3
# Regenerate src/game/MvpIds.inc from the server: every monster with MVP experience (mob_db MEXP > 0). The client
# draws the champion aura (EF_GREEN99_3/5/6) on them, as the kRO client's monster_size_effect_new.lub does for every
# MVP (S. 22.12). Usage (from the client root):  python3 tools/gen_mvp_ids.py /path/to/uAthena
import os, sys

root = sys.argv[1] if len(sys.argv) > 1 else "../uAthena"
ids = set()
for name in ("db/mob_db.txt", "db/mob_db2.txt"):
    p = os.path.join(root, name)
    if not os.path.exists(p):
        continue
    for line in open(p, encoding="utf-8", errors="replace"):
        f = line.strip().split(",")
        if len(f) > 30 and f[0].isdigit() and f[30].strip().isdigit() and int(f[30]) > 0:
            ids.add(int(f[0]))
out = ["// Auto-generated from the server's mob_db MEXP > 0 (tools/gen_mvp_ids.py) -- do not edit."]
row = []
for i in sorted(ids):
    row.append(str(i))
    if len(row) == 16:
        out.append(", ".join(row) + ",")
        row = []
if row:
    out.append(", ".join(row) + ",")
open("src/game/MvpIds.inc", "w").write("\n".join(out) + "\n")
print(len(ids), "MVPs")
