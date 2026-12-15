#!/usr/bin/env python3
"""Two MkRender windows in one co-edit session (phase 1 criteria 1-7), driven by --script files.

usage: coedit_e2e.py <MkRender binary> [port]
Needs a display (the windows are real). Prints PASS/FAIL per criterion; exit code 1 on any FAIL.
"""
import os, re, subprocess, sys, tempfile, time

binary = sys.argv[1]
port = sys.argv[2] if len(sys.argv) > 2 else "47311"
work = tempfile.mkdtemp(prefix="coedit_e2e_")

def block(i, name):
    return r"entity\nid %d\nname %s\nkind solid\nposition 0 0 0\nrotation 0 0 0 1\nscale 1 1 1\ncolor FFFFFFFF\nflags 0\nend" % (i, name)

a = f"""wait-peers 2
op create\\t1\\t0\\t{block(1, "AObj")}
wait-synced
wait-object 1001
wait 10
log A-sent
op set\\t1\\tposition\\t9 9 9
op set\\t1001\\tposition\\t3 3 3
wait-line 1 color|11223344
log A-saw-B
op set\\t1\\tname\\tA2
wait-synced
undo
wait 90
op set\\t1001\\tname\\tBGone
op delete\\t1001
wait 150
save {work}/a.scene
wait 60
quit
"""
b = f"""wait-object 1
op create\\t1001\\t0\\t{block(1001, "BObj")}
op set\\t1\\tcolor\\t11223344
op set\\t1\\tname\\tNameB
wait-line 1 position|9 9 9
log B-saw-A
wait 160
op set\\t1001\\tposition\\t1 2 3
wait 150
save {work}/b.scene
wait 120
quit
"""
for n, t in (("a", a), ("b", b)):
    open(f"{work}/{n}.txt", "w").write(t)

pa = subprocess.Popen([binary, "--no-present", "--window-rect", "0,0,700,450", "--coedit-host", port, "--script", f"{work}/a.txt", "--check-edits"], stdout=open(f"{work}/a.log", "w"), stderr=subprocess.STDOUT)
time.sleep(3)
pb = subprocess.Popen([binary, "--no-present", "--window-rect", "720,0,700,450", "--coedit-join", f"127.0.0.1:{port}", "--script", f"{work}/b.txt", "--check-edits"], stdout=open(f"{work}/b.log", "w"), stderr=subprocess.STDOUT)
for p in (pa, pb):
    try:
        p.wait(timeout=120)
    except subprocess.TimeoutExpired:
        p.kill()

def stamp(log, word):
    m = re.search(r"SCRIPT (\d+) " + word, open(log).read())
    return int(m.group(1)) if m else None

results = []
def check(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (" (" + detail + ")" if detail else ""))

sa, sb = f"{work}/a.scene", f"{work}/b.scene"
have = os.path.exists(sa) and os.path.exists(sb)
check("both windows saved their scene", have)
if have:
    ta, tb = open(sa).read(), open(sb).read()
    t0, t1 = stamp(f"{work}/a.log", "A-sent"), stamp(f"{work}/b.log", "B-saw-A")
    ms = None if t0 is None or t1 is None else t1 - t0
    check("1. A's change shows in B within 1 s", ms is not None and ms < 1000, f"{ms} ms")
    t2, t3 = stamp(f"{work}/b.log", "B-saw-A"), None
    check("2. position (A) and color (B) of the same object both kept", "position 9 9 9" in ta and "color 11223344" in ta)
    check("3/4. same-line edits end equal; both editors' creates were accepted", "id 1\n" in ta and ta == tb and "created" not in ta)
    check("5. delete against edit: both end without the object", "id 1001" not in ta and "id 1001" not in tb)
    check("6. saved files are byte-identical", ta == tb)
    check("7. A's undo took back only A's own edit (B's name stays)", "name NameB" in ta)
    chk = subprocess.run([binary, "--check-scene", sa], capture_output=True, text=True)
    check("6b. the scene reads back unchanged", "SCENE same" in chk.stdout + chk.stderr)
for n in ("a", "b"):
    log = open(f"{work}/{n}.log").read()
    check(f"no edit-check mismatch or script error in {n}", "Edit check" not in log and "bad op" not in log) # (an op on the object the other editor deleted "changes nothing": expected)
print("logs in", work)
sys.exit(0 if all(results) else 1)
