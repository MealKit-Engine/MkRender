#!/usr/bin/env python3
"""Brush strokes through the real brush code (a script holds the brush on a point like a held mouse button): terrain raise, scatter paint,
an undo, a window that joins late, and a window that starts from another heightmap file (it must be told).

usage: coedit_e2e5.py <MkRender binary> <mkcoedit_server binary> [port]
"""
import os, subprocess, sys, tempfile, time

binary, server_bin = sys.argv[1], sys.argv[2]
port = sys.argv[3] if len(sys.argv) > 3 else "47513"
work = tempfile.mkdtemp(prefix="coedit_e2e5_")
project, assets = f"{work}/project", f"{work}/project/assets"
H, S, T = "terrain/t.png", "terrain/t_splat.png", "terrain/t.scatter"   # asset paths: a session takes no others
os.makedirs(f"{assets}/terrain")
open(f"{project}/mealkit.project", "w").write("name CoeditTest\n")

def write(name, text):
    open(f"{work}/{name}", "w").write(text)

def run(name, text):
    write(name, text)
    subprocess.run([binary, "--project", project, "--script", f"{work}/{name}", "--frames", "0", "--no-present"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)

terrain = (r"entity\nid 1\nname Ground\nkind terrain\nposition 0 0 0\nrotation 0 0 0 1\nscale 32 10 32\ncolor FFFFFFFF\nflags 0"
           rf"\nfield heightmap {H}\nfield splatmap {S}\nend")
scatter = (r"entity\nid 2\nname Grass\nkind scatter\nposition 0 0 0\nrotation 0 0 0 1\nscale 1 1 1\ncolor FFFFFFFF\nflags 0"
           rf"\nfield file {T}\nfield density 0.5\nend")
run("base.txt", f"op create\\t1\\t0\\t{terrain}\nop create\\t2\\t0\\t{scatter}\nsave {assets}/base.scene\nnewmaps {H} {S}\nquit\n")

write("a.txt", f"""wait-object 2
wait-others 1
brush 1 8 0 8 0 40
wait 5
wait-height-above {H} 24 24 3e8
log A-raised
wait-scatter-min {T} 3
undo
wait-height {H} 24 24 3e8
sleep 2500
dump h {H} {work}/a.h
dump t {T} {work}/a.t
quit
""")
write("b.txt", f"""wait-object 2
wait-others 1
wait-height-above {H} 24 24 3e8
brush 2 -8 0 -8 10 60
wait 5
wait-height {H} 24 24 3e8
sleep 2500
dump h {H} {work}/b.h
dump t {T} {work}/b.t
quit
""")
write("c.txt", f"""wait-scatter-min {T} 3
wait-height {H} 24 24 3e8
sleep 1500
dump h {H} {work}/c.h
dump t {T} {work}/c.t
quit
""")
write("d.txt", f"""sleep 2500
quit
""")

results = []
def check(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (" (" + detail + ")" if detail else ""))

def start(args, log):
    return subprocess.Popen(args, stdout=open(f"{work}/{log}", "w"), stderr=subprocess.STDOUT)

srv = start([server_bin, f"{assets}/base.scene", "--port", port], "server.log")
time.sleep(1)
join = [binary, "--project", project, "--coedit-join", f"127.0.0.1:{port}", "--check-edits", "--no-present"]
pa = start(join + ["--window-rect", "0,0,700,450", "--script", f"{work}/a.txt"], "a.log")
pb = start(join + ["--window-rect", "720,0,700,450", "--script", f"{work}/b.txt"], "b.log")
try:
    for p in (pa, pb):
        p.wait(timeout=120)
    time.sleep(1)
    pc = start(join + ["--window-rect", "0,500,700,400", "--script", f"{work}/c.txt"], "c.log")
    pc.wait(timeout=120)
    run("flat.txt", f"newmaps {H} {S} 1234\nquit\n")             # another start file for D
    pd = start(join + ["--window-rect", "720,500,700,400", "--script", f"{work}/d.txt"], "d.log")
    pd.wait(timeout=120)
except subprocess.TimeoutExpired:
    for p in (pa, pb):
        p.kill()
time.sleep(1)
srv.terminate()
srv.wait(timeout=10)

got = {n: {k: (open(f"{work}/{n}.{k}", "rb").read() if os.path.exists(f"{work}/{n}.{k}") else None) for k in "ht"} for n in "abc"}
check("every window wrote its files", all(v is not None for n in got.values() for v in n.values()))
if all(v is not None for n in got.values() for v in n.values()):
    check("the scatter brush put instances on the ground", got["a"]["t"].count(b"\ni ") >= 3)
    for k, label in (("h", "heightmap"), ("t", "scatter file")):
        check(f"{label}: A and B end identical", got["a"][k] == got["b"][k])
        check(f"{label}: C, who joined late, has the same", got["c"][k] == got["a"][k])
a_log = open(f"{work}/a.log").read()
check("A's raise reached B and the undo came back (waits in the scripts)", "A-raised" in a_log)
check("a window that starts from another heightmap is told", "is not the same as another editor's" in open(f"{work}/d.log").read())
for n in "abc":
    log = open(f"{work}/{n}.log").read()
    check(f"no edit-check mismatch or brush warning in {n}", "Edit check" not in log and "is not the same" not in log)
print("logs in", work)
sys.exit(0 if all(results) else 1)
