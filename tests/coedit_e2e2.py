#!/usr/bin/env python3
"""Phase 2 checks with two MkRender windows: LAN mode with a room token, and a joiner whose connection breaks and comes back.

usage: coedit_e2e2.py <MkRender binary> [port]
(Both windows run on this computer: the LAN mode listens on every network card, the joiner uses 127.0.0.1. A second computer needs the same
command lines with the host's address; that part is not tested here.)
"""
import os, re, subprocess, sys, tempfile, time

binary = sys.argv[1]
port = sys.argv[2] if len(sys.argv) > 2 else "47411"
token = "t0k3n9"
work = tempfile.mkdtemp(prefix="coedit_e2e2_")

def block(i, name, parent=None):
    p = (r"parent %d\n" % parent) if parent else ""
    return r"entity\nid %d\nname %s\nkind solid\n%sposition 0 0 0\nrotation 0 0 0 1\nscale 1 1 1\ncolor FFFFFFFF\nflags 0\nend" % (i, name, p)

a = f"""wait-peers 2
op create\\t1\\t0\\t{block(1, "P1")}
op create\\t2\\t0\\t{block(2, "P2")}
wait-synced
wait-object 1001
wait 20
op set\\t1\\tparent\\t2
wait-synced
wait-line 2 name|Offline
log A-saw-offline-edit
wait 120
save {work}/a.scene
wait 60
quit
"""
b = f"""wait-object 2
op create\\t1001\\t0\\t{block(1001, "B1")}
wait-synced
wait 20
drop
op set\\t2\\tname\\tOffline
op set\\t2\\tparent\\t1
op set\\t1001\\tposition\\t4 5 6
wait-connected
wait-synced
log B-back
wait 180
save {work}/b.scene
wait 120
quit
"""
for n, t in (("a", a), ("b", b)):
    open(f"{work}/{n}.txt", "w").write(t)

results = []
def check(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (" (" + detail + ")" if detail else ""))

# a joiner with the wrong token is refused
pa = subprocess.Popen([binary, "--no-present", "--window-rect", "0,0,700,450", "--coedit-lan", port, "--coedit-token", token, "--script", f"{work}/a.txt", "--check-edits"], stdout=open(f"{work}/a.log", "w"), stderr=subprocess.STDOUT)
time.sleep(3)
bad = subprocess.Popen([binary, "--coedit-join", f"127.0.0.1:{port}", "--coedit-token", "wrong", "--script", f"{work}/none.txt", "--frames", "30"], stdout=open(f"{work}/bad.log", "w"), stderr=subprocess.STDOUT)
bad.wait(timeout=60)
check("a wrong room token is refused", "wrong room token" in open(f"{work}/bad.log").read())
pb = subprocess.Popen([binary, "--no-present", "--window-rect", "720,0,700,450", "--coedit-join", f"127.0.0.1:{port}", "--coedit-token", token, "--script", f"{work}/b.txt", "--check-edits"], stdout=open(f"{work}/b.log", "w"), stderr=subprocess.STDOUT)
for p in (pa, pb):
    try:
        p.wait(timeout=150)
    except subprocess.TimeoutExpired:
        p.kill()

sa, sb = f"{work}/a.scene", f"{work}/b.scene"
have = os.path.exists(sa) and os.path.exists(sb)
check("both windows saved their scene", have)
if have:
    ta, tb = open(sa).read(), open(sb).read()
    check("the changes made while disconnected arrived (name, position)", "name Offline" in ta and "position 4 5 6" in ta)
    check("the parent cycle (A: 1 under 2, B: 2 under 1) was refused the same way on both", ta == tb and not ("parent 2" in ta and "parent 1" in ta))
    check("saved files are byte-identical", ta == tb)
    chk = subprocess.run([binary, "--check-scene", sa], capture_output=True, text=True)
    check("the scene reads back unchanged", "SCENE same" in chk.stdout + chk.stderr)
for n in ("a", "b"):
    log = open(f"{work}/{n}.log").read()
    check(f"no edit-check mismatch in {n}", "Edit check" not in log)
print("logs in", work)
sys.exit(0 if all(results) else 1)
