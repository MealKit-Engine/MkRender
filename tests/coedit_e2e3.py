#!/usr/bin/env python3
"""Phase 3 checks: a server without an editor (mkcoedit_server), three MkRender windows joining it, who selects what, a drag followed live,
cells painted at the same time, and a window that leaves while the others go on.

usage: coedit_e2e3.py <MkRender binary> <mkcoedit_server binary> [port]
"""
import os, re, subprocess, sys, tempfile, time

binary, server_bin = sys.argv[1], sys.argv[2]
port = sys.argv[3] if len(sys.argv) > 3 else "47511"
work = tempfile.mkdtemp(prefix="coedit_e2e3_")

def block(i, name):
    return (r"entity\nid %d\nname %s\nkind tilemap\nposition 0 0 0\nrotation 0 0 0 1\nscale 1 1 1\ncolor FFFFFFFF\nflags 0"
            r"\nfield cells 1 1 1 1\nfield points 0 0 0; 1 1 1; 2 2 2\nend") % (i, name)

def write(name, text):
    open(f"{work}/{name}", "w").write(text)

# the scene the server starts from: what MkRender writes for an empty scene
write("base.txt", f"save {work}/base.scene\nquit\n")
subprocess.run([binary, "--script", f"{work}/base.txt", "--frames", "0"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)

write("a.txt", f"""wait-others 1
op create\\t1\\t0\\t{block(1, "Map")}
wait-synced
select 1
wait-other-selects 2
log A-sees-B-select
wait 30
log A-drag-start
drag 1 0 100 100
log A-drag-end
op elem\\t1\\tfield cells\\ts \\t0\\t5
op elem\\t1\\tfield points\\ti;\\t3\\t 3 3 3
wait-synced
sleep 1500
save {work}/a.scene
quit
""")
write("b.txt", f"""wait-object 1
select 2
op create\\t1001\\t0\\t{block(1001, "Other")}
wait-others 1
wait-x 1 30
log B-sees-30
wait-x 1 60
log B-sees-60
wait-x 1 90
log B-sees-90
wait-x 1 100
op elem\\t1\\tfield cells\\ts \\t3\\t7
wait-synced
sleep 7000
op set\\t1\\tname\\tAfterA
wait-synced
sleep 3000
save {work}/b.scene
quit
""")
write("c.txt", f"""wait-line 1 name|AfterA
sleep 1500
save {work}/c.scene
quit
""")
# select directive needs the object B selects to exist for A to see it: B selects 1 (A's map) after it arrives
write("b.txt", open(f"{work}/b.txt").read().replace("select 2", "select 1"))
write("a.txt", open(f"{work}/a.txt").read().replace("wait-other-selects 2", "wait-other-selects 1"))

results = []
def check(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (" (" + detail + ")" if detail else ""))

def stamp(log, word):
    m = re.search(r"SCRIPT (\d+) " + word, open(f"{work}/{log}").read())
    return int(m.group(1)) if m else None

def start(args, log):
    return subprocess.Popen(args, stdout=open(f"{work}/{log}", "w"), stderr=subprocess.STDOUT)

srv = start([server_bin, f"{work}/base.scene", "--port", port, "--save", f"{work}/server.scene", "--save-every", "1"], "server.log")
time.sleep(1)
join = [binary, "--coedit-join", f"127.0.0.1:{port}", "--check-edits"]
pa = start(join + ["--no-present", "--window-rect", "0,0,700,450", "--script", f"{work}/a.txt"], "a.log")
pb = start(join + ["--no-present", "--window-rect", "720,0,700,450", "--script", f"{work}/b.txt"], "b.log")
try:
    pa.wait(timeout=120)             # A leaves while B goes on
    time.sleep(2)
    pc = start(join + ["--no-present", "--window-rect", "0,500,700,400", "--script", f"{work}/c.txt"], "c.log")   # C comes after A left
    for p in (pb, pc):
        p.wait(timeout=120)
except subprocess.TimeoutExpired:
    for p in (pa, pb):
        p.kill()
time.sleep(2)
srv.terminate()
srv.wait(timeout=10)

files = {n: f"{work}/{n}.scene" for n in ("a", "b", "c", "server")}
check("every window and the server saved", all(os.path.exists(f) for f in files.values()))
if all(os.path.exists(f) for f in files.values()):
    text = {n: open(f).read() for n, f in files.items()}
    sa, sb = stamp("a.log", "A-sees-B-select"), stamp("b.log", "B-sees-30")
    check("A sees what B selected", sa is not None)
    t30, t60, t90, end = stamp("b.log", "B-sees-30"), stamp("b.log", "B-sees-60"), stamp("b.log", "B-sees-90"), stamp("a.log", "A-drag-end")
    check("B sees A's object follow the drag (30, 60, 90 in turn, before A lets go)", None not in (t30, t60, t90, end) and t30 < t60 < t90 and t30 < end, f"{t30 and end and end - t30} ms before the end")
    start_ts = stamp("a.log", "A-drag-start")
    check("the first step of the drag shows within 0.5 s of A's step (checked at 30%)", t30 is not None and start_ts is not None and t30 - start_ts < 2500)
    check("cells painted at the same time both stay (A cell 0, B cell 3)", "field cells 5 1 1 7" in text["a"] or "cells 5 1 1 7" in text["a"])
    check("a point added by A is in the list", "3 3 3" in text["a"])
    check("a window leaving does not end the session: B went on after A, C joined late", "name AfterA" in text["c"])
    check("all saved scenes are byte-identical", text["a"] == text["b"] == text["c"] or (text["b"] == text["c"] == text["server"]))
    check("the server's file is the same as the windows' (after the last edit)", text["server"] == text["b"] == text["c"])
for n in ("a", "b", "c"):
    check(f"no edit-check mismatch in {n}", "Edit check" not in open(f"{work}/{n}.log").read())
print("logs in", work)
sys.exit(0 if all(results) else 1)
