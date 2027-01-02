#!/usr/bin/env python3
"""Placement rules (tool/PlaceRules.h) through the window: run twice, erased, painted and moved by hand, undone, saved and opened again, a
layer copied with its rules, and two editors in a session that end up with the same things.

usage: placerules_e2e.py <MkRender binary>      (by hand, it needs a screen: xvfb-run; under a minute)
"""
import os, re, shutil, subprocess, sys, tempfile, time

binary = os.path.abspath(sys.argv[1])
here = os.path.dirname(os.path.abspath(__file__))
work = tempfile.mkdtemp(prefix="placerules_e2e_")
project, assets = f"{work}/project", f"{work}/project/assets"
for folder in ("scenes", "terrain", "models"):
    os.makedirs(f"{assets}/{folder}")
open(f"{project}/mealkit.project", "w").write("name RulesTest\nscene scenes/a.scene\n")
for model in ("rock", "crate"):
    shutil.copy(f"{here}/../samples/level/assets/models/{model}.glb", f"{assets}/models/")

def entity(id, name, kind, fields="", scale="1 1 1"):
    return f"\nentity\nid {id}\nname {name}\nkind {kind}\nposition 0 0 0\nrotation 0 0 0 1\nscale {scale}\ncolor FFFFFFFF\nflags 0\n" + "".join(f"field {f}\n" for f in fields) + "end\n"

H, GRASS, TREES = "terrain/h.png", "terrain/a_3.scatter", "terrain/a_4_placed.scatter"
layer = ["density 0.25", "minScale 1", "maxScale 1", "randomYaw true"]
open(f"{assets}/scenes/a.scene", "w").write(
    "# MealKit scene\n@format scene 6\n\nsun 0.4 0.8 0.3\n" + entity(1, "Ground", "terrain", [f"heightmap {H}"], "64 10 64") +
    entity(2, "Road", "path", ["points -40 0 0; 40 0 0"]) +
    entity(3, "Grass", "scatter", ["model models/rock.glb", "file "] + layer + ["rules as looks; terrain; away-paths 4; seed 1"]) +
    entity(4, "Trees", "scatter", ["model models/crate.glb", "file ", "density 0.02"] + layer[1:] + ["rules as solid; terrain; away-paths 4; seed 1"]))

def start(name, text, *more):
    open(f"{work}/{name}.txt", "w").write(text)
    return subprocess.Popen([binary, "--project", project, "--check-edits", "--script", f"{work}/{name}.txt", "--frames", "1000000", "--no-present", "--lang", "en", *more],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
def run(name, text, *more):
    log = start(name, text, *more).communicate(timeout=60)[0]
    check(f"{name}: no change went past the edit API", "Edit check" not in log, log[-2000:] if "Edit check" in log else "")
    return log
failures = 0
def check(what, ok, detail=""):
    global failures
    failures += not ok
    print(("ok   " if ok else "FAIL ") + what + (f" ({detail})" if detail else ""), flush=True)

def text(name): return open(f"{work}/{name}").read()
def items(name): return [tuple(map(float, l.split()[1:])) for l in text(name).splitlines() if l.startswith("i ")]
def trees(name): # id -> x, z
    found = {}
    for block in text(name).split("\nentity\n")[1:]:
        if "folder Placed by rules/" in block:
            x, _, z = re.search(r"^position (\S+) (\S+) (\S+)", block, re.M).groups()
            found[int(re.search(r"^id (\d+)", block, re.M)[1])] = (float(x), float(z))
    return found

ALL = "command Run all placement rules\nwait 2\n"
W = work
def dump(n): return f"save {W}/{n}.scene\ndump t {GRASS} {W}/{n}.scatter\n"

run("maps", f"newmaps {H} terrain/s.png\nquit\n")
run("again", ALL + dump("one") + ALL + dump("two") + f"undo\nwait 2\nsave {W}/undone.scene\n" + "redo\nwait 2\n" + dump("redone") + "command Save\nwait 5\nquit\n", "--file", "scenes/a.scene")
grass, set1 = items("one.scatter"), trees("one.scene")
check("both layers are filled", len(grass) > 600 and len(set1) > 40, f"{len(grass)} looks, {len(set1)} objects")
check("none near the road", all(abs(i[2]) >= 4 for i in grass) and all(abs(z) >= 4 for _, z in set1.values()))
check("running again changes nothing", text("one.scene") == text("two.scene") and text("one.scatter") == text("two.scatter"))
check("undo takes everything back, redo places it again", not trees("undone.scene") and text("redone.scene") == text("one.scene") and text("redone.scatter") == text("one.scatter"))

ids = sorted(set1)
# In another window: erase and paint grass with the brush, paint one by an op, move a tree, delete one, color one; then another rule
hand = (f"brush 3 -16 0 -16 11 5\nwait 3\nasset {GRASS} a 1 0 0 0 2\nop set\\t{ids[0]}\\tposition\\t1.5 0 1.5\nop delete\\t{ids[1]}\nop set\\t{ids[2]}\\tcolor\\tFF0000FF\n")
rule = "op set\\t{0}\\tfield rules\\t{1}\n"
def rules_of(n, id): return re.search(rf"\nentity\nid {id}\n.*?\nfield rules (.*?)\n", text(n), re.S)[1]
other = "".join(rule.format(i, rules_of("redone.scene", i).replace("away-paths 4", "away-paths 12")) for i in (3, 4))
back = "".join(rule.format(i, rules_of("redone.scene", i)) for i in (3, 4))
run("hand", hand + dump("edited") + ALL + dump("kept") + other + ALL + dump("wide") + back + ALL + dump("back") + "quit\n", "--file", "scenes/a.scene")
hole = lambda n: [i for i in items(n) if (i[0] + 16) ** 2 + (i[2] + 16) ** 2 < 3.9 ** 2]
check("the brush erased a circle", hole("one.scatter") and not hole("edited.scatter"))
check("erased and painted by hand: still so", items("kept.scatter") == items("edited.scatter") and (1, 0, 0, 0, 2) in items("kept.scatter"))
check("moved, deleted and colored objects: still so", trees("kept.scene") == trees("edited.scene") and ids[1] not in trees("kept.scene"))
wide = trees("wide.scene")
check("another rule moves the rest only", wide.get(ids[0]) == (1.5, 1.5) and ids[2] in wide and all(abs(z) >= 12 for i, (_, z) in wide.items() if i not in (ids[0], ids[2])) and
      all(abs(i[2]) >= 12 for i in items("wide.scatter") if i != (1, 0, 0, 0, 2)) and not hole("wide.scatter"))
check("the first rule again: the same places as before", sorted(items("back.scatter")) == sorted(items("kept.scatter")) and sorted(trees("back.scene").values()) == sorted(trees("kept.scene").values()))

# A copy of a layer gets files of its own
log = run("copy", f"select 3\ncommand Duplicate\nwait 2\n" + ALL + dump("copied") + "quit\n", "--file", "scenes/a.scene")
files = re.findall(r"^field (?:file|placed) (\S+)", text("copied.scene"), re.M)
check("a copied layer gets files of its own", len(files) == 6 and len(set(files)) == 6, " ".join(files))

# The scene saved under another name: its layers stop sharing files with the first scene, handwork comes along
shutil.copy(f"{assets}/scenes/a.scene", f"{assets}/scenes/b.scene")
first = open(f"{assets}/{GRASS}").read()
run("other", f"asset {GRASS} a 1 0 0 0 2\n" + other + ALL + "command Save\nwait 5\n" + f"save {W}/other.scene\ndump t terrain/b_3.scatter {W}/other.scatter\nquit\n", "--file", "scenes/b.scene")
check("a scene saved as another: files of its own, the first scene's stay", "field file terrain/b_3.scatter" in text("other.scene") and (1, 0, 0, 0, 2) in items("other.scatter") and
      all(abs(i[2]) >= 12 for i in items("other.scatter")[1:] if i[4] != 2) and len([i for i in open(f"{assets}/{GRASS}").read().splitlines() if i.startswith("i ")]) == len(first.splitlines()) - 2 + 1)

# Two models in a layer of objects that lean with a hill
shutil.copy(f"{here}/mix_level/assets/terrain/hill.png", f"{assets}/terrain/hill.png")
open(f"{assets}/scenes/m.scene", "w").write(
    "# MealKit scene\n@format scene 6\n\nsun 0.4 0.8 0.3\n" + entity(1, "Ground", "terrain", ["heightmap terrain/hill.png"], "24 8 24").replace("position 0 0 0", "position 0 4 0") +
    entity(2, "Rocks", "scatter", ["model models/crate.glb", "models 1 models/rock.glb", "align 1", "file ", "density 0.08", "minScale 0.5", "maxScale 0.5", "randomYaw true", "rules as solid; terrain; seed 3"]))
def objects(name): # id -> model, rotation
    found = {}
    for block in text(name).split("\nentity\n")[1:]:
        if "folder Placed by rules/" in block:
            found[int(re.search(r"^id (\d+)", block, re.M)[1])] = (re.search(r"^model (.+)$", block, re.M)[1], tuple(map(float, re.search(r"^rotation (.+)$", block, re.M)[1].split())))
    return found
leans = lambda r: abs(r[0]) > 0.02 or abs(r[2]) > 0.02
save = lambda n: f"save {W}/{n}.scene\n"
run("mix", ALL + save("m1") + ALL + save("m2") + "command Save\nwait 5\nquit\n", "--file", "scenes/m.scene")
first = objects("m1.scene")
check("objects of both models", {m for m, _ in first.values()} == {"models/crate.glb", "models/rock.glb"}, f"{len(first)} objects")
check("they lean with the hill", sum(leans(r) for _, r in first.values()) > len(first) // 3)
check("running a mix again changes nothing", text("m1.scene") == text("m2.scene"))
turned = [i for i, (_, r) in first.items() if leans(r)][0]
rules = re.search(r"^field rules (.*)$", text("m1.scene"), re.M)[1]
run("upright", f"op set\t{turned}\trotation\t0 0 0 1\nop set\t2\tfield align\t0\n" + ALL + save("m3") + "quit\n", "--file", "scenes/m.scene")
after = objects("m3.scene")
check("without the lean they are placed again upright, the one turned by hand stays", turned in after and not any(leans(r) for _, r in after.values()) and not (set(first) - {turned}) & set(after), f"{len(after)} objects")

# A session: one runs the rules, the other sees the same
port = "47561"
a = start("host", f"host {port}\nwait-others 1\n" + other + ALL + "wait-synced\nsleep 1500\n" + dump("a") + f"dump t {TREES} {W}/a.record\nsleep 500\nquit\n", "--file", "scenes/a.scene")
time.sleep(3)
b = start("join", f"join 127.0.0.1:{port}\nwait-others 1\nsleep 5000\n" + dump("b") + f"dump t {TREES} {W}/b.record\nquit\n")
try:
    out = [p.communicate(timeout=60)[0] for p in (a, b)]
    check("a session: both have the same", all(text(f"a.{e}") == text(f"b.{e}") for e in ("scene", "scatter", "record")) and len(trees("a.scene")) < len(set1))
except (subprocess.TimeoutExpired, FileNotFoundError) as e:
    a.kill(), b.kill()
    check("a session: both have the same", False, str(e))
shutil.rmtree(work) if not failures else print("kept: " + work)
sys.exit(failures != 0)
