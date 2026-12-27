#!/usr/bin/env python3
"""Unsaved work after a crash: a window with an edited scene and painted files is killed, the next one with the project gets all of it back
as unsaved changes. Also only painted files (the scene that uses them opens), a scene without a file yet, a scene whose file is gone, and a
clean end that leaves nothing. The question itself is MkKit's (its own tests); here the script line `recover-unsaved` answers it.

usage: recovery_e2e.py <MkRender binary>      (by hand, it needs a screen: xvfb-run; about a minute, the cases run at the same time)
"""
import os, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor

binary = os.path.abspath(sys.argv[1])
work = tempfile.mkdtemp(prefix="recovery_e2e_")
HEAD = "# MealKit scene\n@format scene 5\n\nsun 0.4 0.8 0.3\n"
H, T = "terrain/t.png", "terrain/t.scatter"

def entity(id, name, kind="solid", fields=""):
    return f"\nentity\nid {id}\nname {name}\nkind {kind}\nposition 0 0 0\nrotation 0 0 0 1\nscale 8 2 8\ncolor FFFFFFFF\nflags 0\n{fields}end\n"

class Case:
    def __init__(self, name):
        self.name, self.dir = name, f"{work}/{name.replace(chr(32), chr(95))}"   # script words take no spaces
        self.project, self.kept = f"{self.dir}/project", f"{self.dir}/kept"
        assets = f"{self.project}/assets"
        os.makedirs(f"{assets}/scenes")
        os.makedirs(f"{assets}/terrain")
        open(f"{self.project}/mealkit.project", "w").write("name RecoveryTest\nscene scenes/main.scene\n")
        open(f"{assets}/scenes/main.scene", "w").write(HEAD + entity(1, "Main"))
        self.arena = f"{assets}/scenes/arena.scene"
        open(self.arena, "w").write(HEAD + entity(1, "Arena") + entity(2, "Ground", "terrain", f"field heightmap {H}\n") +
                                    entity(3, "Grass", "scatter", f"field file {T}\n"))
        open(f"{assets}/{T}", "w").write("@format scatter 1\ni 90 0 90 0 1\n")
        # The arena as MkRender writes it, and a flat heightmap
        self.wait(self.start(f"save {self.arena}\nnewmaps {H} terrain/s.png\nquit\n", self.arena))
        self.before = open(self.arena).read()

    def start(self, script, file=None):
        path = f"{self.dir}/script{len(os.listdir(self.dir))}.txt"
        open(path, "w").write(script)
        # --frames: a run of its own that reads and writes no settings of the user; MEALKIT_RECOVERY_DIR keeps the recovery on
        args = [binary, "--project", self.project, "--script", path, "--frames", "100000000", "--no-present"] + (["--file", file] if file else [])
        return subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env={**os.environ, "MEALKIT_RECOVERY_DIR": self.kept})

    def wait(self, process):
        return process.communicate(timeout=60)[0].decode(errors="replace")

    def index(self):
        for folder, _, files in os.walk(self.kept):
            if "index.txt" in files:
                return open(f"{folder}/index.txt").read()
        return ""

    def crash(self, script, file=None):
        process = self.start(script + "sleep 1000000\n", file)
        until = time.time() + 40
        while not self.index() and time.time() < until:
            time.sleep(0.2)
        time.sleep(0.3)
        process.kill()
        process.wait()
        self.check(self.index(), "the unsaved work was kept")

    def recover(self, more=""):
        out = f"{self.dir}/out"
        log = self.wait(self.start(f"recover-unsaved\nwait 3\nsave {out}.scene\ndump h {H} {out}.png\ndump t {T} {out}.scatter\n{more}quit\n"))
        self.check("nothing to recover" not in log, "the next start finds it")
        self.log = log
        return [open(f"{out}{e}", "rb").read() for e in (".scene", ".png", ".scatter")]

    def check(self, good, what):
        print(f"{'ok  ' if good else 'FAIL'} {self.name}: {what}", flush=True)
        failures.extend([] if good else [what])

failures = []
PAINT = f"asset {H} h 33 2 2 2 2 {'aaaa' * 4}\nasset {T} a 1 0 1 0 1;2 0 2 0 1\n"
EDIT = "op set\\t1\\tname\\tEdited\n"

def everything():
    c = Case("scene and painting")
    c.crash(f"{EDIT}{PAINT}dump h {H} {c.dir}/want.png\ndump t {T} {c.dir}/want.scatter\n", c.arena)
    scene, height, scatter = c.recover(f"undo\nwait 3\nsave {c.dir}/undone.scene\n")
    c.check(scene.decode() == c.before.replace("name Arena", "name Edited"), "the scene is the edited one, not the main scene")
    c.check(height == open(f"{c.dir}/want.png", "rb").read(), "the painted heightmap is the same")
    c.check(scatter == open(f"{c.dir}/want.scatter", "rb").read() and scatter.count(b"\ni ") == 3, "the painted scatter layer is the same")
    c.check(open(f"{c.dir}/undone.scene").read() == c.before, "one undo brings back the saved scene")
    c.check(open(c.arena).read() == c.before, "the project's file wasn't touched")
    c.check(not c.index(), "a clean end leaves nothing")

def painting():
    c = Case("painting only")
    c.crash(PAINT, c.arena)
    scene, height, scatter = c.recover()
    c.check(scene.decode() == c.before, "the scene that uses the files is open")
    c.check(scatter.count(b"\ni ") == 3, "the painted scatter layer is back")

def unnamed():
    c = Case("new scene")
    c.crash(EDIT, f"{c.project}/assets/box.gltf")   # a model opens in a new scene of its own (this one has no file: a box is drawn)
    scene, _, _ = c.recover()
    c.check(b"name Edited" in scene, "the scene without a file is back")
    c.check("Recovered untitled.scene" in c.log, "it still has no file")

def gone():
    c = Case("file gone")
    c.crash(EDIT, c.arena)
    os.remove(c.arena)
    scene, _, _ = c.recover()
    c.check(scene.decode() == c.before.replace("name Arena", "name Edited"), "the scene is back")
    c.check(not os.path.exists(c.arena), "its file is written by a save only")

with ThreadPoolExecutor() as pool:
    for case in [pool.submit(f) for f in (everything, painting, unnamed, gone)]:
        case.result()
shutil.rmtree(work, ignore_errors=True)
print("FAILED" if failures else "PASS")
sys.exit(1 if failures else 0)
