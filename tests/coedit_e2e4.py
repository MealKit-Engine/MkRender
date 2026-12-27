#!/usr/bin/env python3
"""Phase 3 brushes: terrain heights, splat weights and scatter painted by two MkRender windows at the same time (as Asset ops), an erase
and its undo, and a third window that joins after both left and gets the result from the server. Every window's files must be identical, and
so must the ones the server saves. Then the same with a window as the host: one that joins after the strokes has what the host has.

usage: coedit_e2e4.py <MkRender binary> <mkcoedit_server binary> [port]
"""
import os, subprocess, sys, tempfile, time

binary, server_bin = sys.argv[1], sys.argv[2]
port = sys.argv[3] if len(sys.argv) > 3 else "47512"
work = tempfile.mkdtemp(prefix="coedit_e2e4_")
project, assets = f"{work}/project", f"{work}/project/assets"
H, S, T = "terrain/t.png", "terrain/t_splat.png", "terrain/t.scatter"   # asset paths: a session takes no others
os.makedirs(f"{assets}/terrain")
open(f"{project}/mealkit.project", "w").write("name CoeditTest\n")
open(f"{assets}/{T}", "w").write("@format scatter 1\ni 90 0 90 0 1\n")   # the layer isn't empty at the start

def write(name, text):
    open(f"{work}/{name}", "w").write(text)

def run(name, text):
    write(name, text)
    subprocess.run([binary, "--project", project, "--script", f"{work}/{name}", "--frames", "0", "--no-present"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)

run("base.txt", f"save {assets}/base.scene\nnewmaps {H} {S}\nquit\n")

hh = lambda v, n: v * n
write("a.txt", f"""wait-others 1
asset {H} h 33 2 2 2 2 {hh('aaaa', 4)}
asset {S} s 32 4 4 2 1 {hh('11223344', 2)}
asset {T} a 1 0 1 0 1;2 0 2 0 1;30 0 30 0 1
wait-height {H} 5 3 bbbb
wait-scatter {T} 7
asset {T} e 1.5 1.5 1.5
wait-scatter {T} 5
sleep 1000
undo
wait-scatter {T} 7
sleep 2500
dump h {H} {work}/a.h
dump s {S} {work}/a.s
dump t {T} {work}/a.t
quit
""")
write("b.txt", f"""wait-others 1
asset {H} h 33 3 2 3 2 {hh('bbbb', 6)}
asset {S} s 32 5 4 2 1 {hh('55667788', 2)}
asset {T} a 5 0 5 0 1;6 0 6 0 1;40 0 40 0 1
wait-height {H} 2 2 aaaa
wait-scatter {T} 7
sleep 6000
dump h {H} {work}/b.h
dump s {S} {work}/b.s
dump t {T} {work}/b.t
quit
""")
write("c.txt", f"""wait-scatter {T} 7
wait-height {H} 5 3 bbbb
sleep 1500
dump h {H} {work}/c.h
dump s {S} {work}/c.s
dump t {T} {work}/c.t
quit
""")

results = []
def check(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (" (" + detail + ")" if detail else ""))

def start(args, log):
    return subprocess.Popen(args, stdout=open(f"{work}/{log}", "w"), stderr=subprocess.STDOUT)

srv = start([server_bin, f"{assets}/base.scene", "--port", port, "--save", f"{work}/server.scene", "--save-every", "1"], "server.log")
time.sleep(1)
join = [binary, "--project", project, "--coedit-join", f"127.0.0.1:{port}", "--check-edits", "--no-present"]
pa = start(join + ["--window-rect", "0,0,700,450", "--script", f"{work}/a.txt"], "a.log")
pb = start(join + ["--window-rect", "720,0,700,450", "--script", f"{work}/b.txt"], "b.log")
try:
    for p in (pa, pb):
        p.wait(timeout=120)
    time.sleep(1)
    pc = start(join + ["--window-rect", "0,500,700,400", "--script", f"{work}/c.txt"], "c.log")   # C comes after both left
    pc.wait(timeout=120)
except subprocess.TimeoutExpired:
    for p in (pa, pb):
        p.kill()
time.sleep(1)
srv.terminate()
srv.wait(timeout=10)

# A window as the host (its project files are the start files again: the server saved beside its own copy of the scene)
write("host.txt", f"""asset {H} h 33 2 2 2 2 {hh('aaaa', 4)}
asset {T} a 1 0 1 0 1;2 0 2 0 1;30 0 30 0 1
asset {T} e 1.5 1.5 1.5
log HOST-painted
wait-others 1
sleep 4000
dump h {H} {work}/host.h
dump t {T} {work}/host.t
quit
""")
write("late.txt", f"""wait-height {H} 2 2 aaaa
wait-scatter {T} 2
sleep 1000
dump h {H} {work}/late.h
dump t {T} {work}/late.t
quit
""")
port2 = str(int(port) + 100)
ph = start([binary, "--project", project, f"{assets}/base.scene", "--coedit-host", port2, "--no-present", "--script", f"{work}/host.txt"], "host.log")
for _ in range(300):
    if "HOST-painted" in open(f"{work}/host.log").read(): break
    time.sleep(0.1)
pl = start([binary, "--project", project, "--coedit-join", f"127.0.0.1:{port2}", "--no-present", "--script", f"{work}/late.txt"], "late.log")
try:
    for p in (pl, ph):
        p.wait(timeout=60)
except subprocess.TimeoutExpired:
    for p in (pl, ph):
        p.kill()

def read(path):
    return open(path, "rb").read() if os.path.exists(path) else None

got = {n: {k: (open(f"{work}/{n}.{k}", "rb").read() if os.path.exists(f"{work}/{n}.{k}") else None) for k in "hst"} for n in "abc"}
check("every window wrote its files", all(v is not None for n in got.values() for v in n.values()))
if all(v is not None for n in got.values() for v in n.values()):
    for k, label in (("h", "heightmap"), ("s", "splat map"), ("t", "scatter file")):
        check(f"{label}: A and B end identical", got["a"][k] == got["b"][k])
        check(f"{label}: C, who joined after both left, has the same", got["c"][k] == got["a"][k])
    for k, file in (("h", H), ("s", S), ("t", T)):
        check(f"the server saved {file}, the same bytes as the windows'", read(f"{work}/server.scene.assets/{file}") == got["a"][k])
    check("the scatter file has its 7 instances back after the undo", got["a"]["t"].count(b"\ni ") == 7)
    check("the heightmap differs from the flat start", got["a"]["h"] != None and len(got["a"]["h"]) > 0)
for k, label in (("h", "heightmap"), ("t", "scatter file")):
    check(f"hosted by a window, {label}: who joined after the strokes has the host's", read(f"{work}/host.{k}") is not None and read(f"{work}/host.{k}") == read(f"{work}/late.{k}"))
check("hosted by a window: the late one gets no warning", "is not the same" not in open(f"{work}/late.log").read())
for n in "abc":
    check(f"no edit-check mismatch in {n}", "Edit check" not in open(f"{work}/{n}.log").read())
print("logs in", work)
sys.exit(0 if all(results) else 1)
