#!/usr/bin/env python3
"""Editing with the mouse and keys in a real window: vertex and surface snapping, the pivot, copy and paste, replacing, and prefab instances
(placing, overrides, a prefab file that changes, apply, revert, variants, undo). The rules behind them have their own tests (viewtools, prefab,
sceneedit); this checks that the window uses them.

usage: edit_e2e.py <MkRender binary>      (by hand, it needs a screen: xvfb-run; under a minute, the cases run at the same time)
"""
import json, os, shutil, struct, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

binary = os.path.abspath(sys.argv[1])
work = tempfile.mkdtemp(prefix="edit_e2e_")
failed = []

def entity(id, name, at, scale="1 1 1", kind="solid", extra="", rotation="0 0 0 1"):
    return f"\nentity\nid {id}\nname {name}\nkind {kind}\nposition {at}\nrotation {rotation}\nscale {scale}\ncolor FFFFFFFF\nflags 0\n{extra}end\n"

class Case:
    def __init__(self, name, entities, prefabs={}):
        self.name, self.dir = name, f"{work}/{name}"
        self.assets = f"{self.dir}/assets"
        os.makedirs(f"{self.assets}/scenes")
        os.makedirs(f"{self.assets}/prefabs")
        open(f"{self.dir}/mealkit.project", "w").write("name EditTest\nscene scenes/main.scene\n")
        open(f"{self.assets}/scenes/main.scene", "w").write("# MealKit scene\n@format scene 5\n\nsun 0.4 0.8 0.3\n" + entities)
        for file, text in prefabs.items():
            open(f"{self.assets}/prefabs/{file}", "w").write("# MealKit prefab\n@format prefab 1\n" + text)

    def run(self, script):
        path, out = f"{self.dir}/script.txt", f"{self.dir}/out.scene"
        open(path, "w").write(f"wait 4\n{script.strip()}\nwait 2\nsave {out}\nquit\n")
        self.log = subprocess.run([binary, "--project", self.dir, "--script", path, "--frames", "100000", "--no-present", "--check-edits", "--lang", "en"],
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=90).stdout.decode(errors="replace")
        self.objects = {}
        current = None
        for line in open(out).read().split("\n") if os.path.exists(out) else []:
            key, _, value = line.partition(" ")
            if line == "entity": current = {"override": []}
            elif line == "end": self.objects[int(current["id"])] = current; current = None
            elif current is not None and key == "override": current[key].append(value)
            elif current is not None and key == "field": current[value.split(" ")[0]] = value.partition(" ")[2]
            elif current is not None: current[key] = value
        self.check(self.objects and "mismatch" not in self.log.lower(), "the script ran to its end")

    def check(self, ok, what):
        print(("  ok    " if ok else "  FAIL  ") + f"{self.name}: {what}")
        if not ok: failed.append(f"{self.name}: {what}\n{getattr(self, 'log', '')}\n{getattr(self, 'objects', '')}")

    def numbers(self, id, key):
        return [float(v) for v in self.objects.get(id, {}).get(key, "nan").split()]

    def near(self, id, key, wanted, what, eps=0.02):
        got = self.numbers(id, key)
        same = len(got) == len(wanted) and all(abs(a - b) <= eps for a, b in zip(got, wanted))
        if key == "rotation" and not same: same = all(abs(a + b) <= eps for a, b in zip(got, wanted))
        self.check(same, f"{what} ({got})")

def drag(key, start, end):
    return f"key {key} down\nmouse {start}\nwait 2\nbutton down\nwait 2\nmouse {end}\nwait 3\nbutton up\nwait 2\nkey {key} up\nwait 2\n"

def vertex():
    c = Case("vertex", entity(1, "Moved", "0 0.5 0") + entity(2, "Other", "4 1 0", "2 2 2") + entity(3, "Follows", "0 0.5 5"))
    c.run("select 3,1\nview 14\n" + drag("V", "0.5 1 -0.5", "3 2 -1"))
    c.near(1, "position", [2.5, 1.5, -0.5], "its corner is on the other object's corner")
    c.near(3, "position", [2.5, 1.5, 4.5], "the rest of the selection follows")

def surface():
    # The slope: a slab turned 30 degrees about z
    c = Case("surface", entity(1, "Moved", "-4 0.5 0") + entity(2, "Slope", "3 1 0", "4 0.2 4", rotation="0 0 0.258819 0.9659258"))
    c.run("select 1\nview 14\n" + drag("N", "-4 1 0", "2.95 1.0866 0"))
    turned = c.numbers(1, "rotation")
    c.near(1, "rotation", [0, 0, 0.258819, 0.9659258], "it leans like the slope")
    c.near(1, "position", [3 - 0.5 * 0.6, 1 + 0.8660254 * 0.6, 0], "it stands on the slope", 0.12)
    flat = Case("surface_flat", entity(1, "Moved", "-4 0.5 0") + entity(2, "Table", "3 1 0", "4 2 4"))
    flat.run("select 1\nview 14\ncommand Align to surface normal\n" + drag("N", "-4 1 0", "3 2 0"))
    flat.near(1, "position", [3, 2.5, 0], "it stands on the table", 0.05)

def clipboard():
    c = Case("clipboard", entity(1, "Table", "1 0 0", extra="layer Furniture\n") + entity(2, "Cup", "0 1 0", extra="parent 1\nfolder F\n") + entity(3, "Else", "9 0 0"))
    c.run("select 1\ncommand Copy\ncommand Paste\nwait 2\ncommand Cut\nwait 2\ncommand Paste\nwait 2")
    c.check(sorted(c.objects) == [1, 2, 3, 4, 5] or len(c.objects) == 5, f"one copy more ({sorted(c.objects)})")
    copies = [o for id, o in c.objects.items() if id > 3]
    c.check(len(copies) == 2 and copies[0].get("layer") == "Furniture" and copies[1].get("parent") == copies[0]["id"], "layer and parent are kept")

def replacing():
    c = Case("replacing", entity(1, "Old", "2 0 1", rotation="0 0.7071068 0 0.7071068", extra="layer Props\n") + entity(2, "Child", "1 0 0", extra="parent 1\n") + entity(3, "Stays", "0 0 0"),
             {"lamp.prefab": entity(1, "Lamp", "0 0 0") + entity(2, "Bulb", "0 2 0", extra="parent 1\n")})
    c.run("select 1\nreplace prefabs/lamp.prefab")
    lamp = next((i for i, o in c.objects.items() if o["name"] == "Lamp"), 0)
    c.check(sorted(o["name"] for o in c.objects.values()) == ["Bulb", "Lamp", "Stays"], "the prefab took the object's place")
    c.near(lamp, "position", [2, 0, 1], "where it stood")
    c.near(lamp, "rotation", [0, 0.7071068, 0, 0.7071068], "turned like it")
    c.check(c.objects.get(lamp, {}).get("layer") == "Props" and c.objects.get(lamp, {}).get("prefab", "").endswith(" 1 prefabs/lamp.prefab"), "in its layer, linked to the prefab")

LAMP = {"lamp.prefab": entity(1, "Lamp", "0 0 0") + entity(2, "Bulb", "0 2 0", kind="point_light", extra="parent 1\nfield range 6\nfield intensity 3\n")}
def instances():
    c = Case("instances", entity(1, "Floor", "0 -1 0"), LAMP)
    changed = f"{c.dir}/changed.prefab"
    c.run("place prefabs/lamp.prefab 1 0 0\nplace prefabs/lamp.prefab 5 0 0\nwait 2\n"
          "op set\\t3\\tfield range\\t9\nwait 2\napply-prefab 3 field:range\nwait 2\n"
          "op set\\t5\\tfield intensity\\t8\nwait 2\nop set\\t5\\tfield range\\t2\nwait 1\nrevert-prefab 5 field:range")
    c.check(c.objects[3].get("range") == "9" and c.objects[5].get("range") == "9", "an applied value reaches the other instance, a reverted one is the prefab's")
    c.check(c.objects[3]["override"] == [] and c.objects[5]["override"] == ["field:intensity"], "only what differs is an override")
    c.check("field range 9" in open(f"{c.assets}/prefabs/lamp.prefab").read(), "the prefab file has the value")

def update():
    linked = lambda n, extra: entity(n, "Lamp", f"{n} 0 0", extra=f"prefab {n} 1 prefabs/lamp.prefab\n") + entity(n + 1, "Bulb", "0 2 0", kind="point_light", extra=f"prefab {n} 2 prefabs/lamp.prefab\nparent {n}\n" + extra)
    newer = {"lamp.prefab": LAMP["lamp.prefab"].replace("range 6", "range 12") + entity(3, "Shade", "0 2.2 0", extra="parent 1\n")}
    c = Case("update", linked(1, "field range 6\nfield intensity 3\n") + linked(3, "override field:range\nfield range 7\nfield intensity 3\n"), newer)
    c.run("sleep 1300\nwait 3")
    c.check(c.objects[2].get("range") == "12" and c.objects[4].get("range") == "7", "opening a scene brings instances up to date, overrides stay")
    c.check(sum(o["name"] == "Shade" for o in c.objects.values()) == 2, "each got the prefab's new object")
    c = Case("deleted", linked(1, "field range 12\nfield intensity 3\n"), LAMP)
    c.run("sleep 1300\nselect 2\ncommand Delete\nwait 3\nsleep 1300\nwait 3")
    c.check(list(c.objects) == [1] and c.objects[1]["override"] == ["removed:2"], "a deleted part stays deleted")

def variant():
    c = Case("variant", entity(1, "Floor", "0 -1 0"), LAMP)
    c.run("place prefabs/lamp.prefab 1 0 0\nwait 2\nop set\\t3\\tfield range\\t9\nwait 2\nselect 2\nsave-prefab big_lamp\nwait 2\nplace prefabs/big_lamp.prefab 5 0 0\nwait 2\nselect 2\nsave-prefab lamp\nwait 2")
    text = open(f"{c.assets}/prefabs/big_lamp.prefab").read()
    c.check("override field:range" in text and "prefabs/lamp.prefab" in text, "an instance saved as a prefab is a variant")
    c.check(c.objects[2].get("prefab") == "2 1 prefabs/big_lamp.prefab" and c.objects[3]["override"] == [], "the selection is linked to the new prefab")
    c.check("big_lamp" not in open(f"{c.assets}/prefabs/lamp.prefab").read(), "a prefab can't hold itself")

def scene_in_scene():
    c = Case("scene in scene", entity(1, "Floor", "0 -0.5 0", "8 1 8"))
    def scene(name, entities): open(f"{c.assets}/scenes/{name}.scene", "w").write("# MealKit scene\n@format scene 6\n\nsun 0.4 0.8 0.3\nfog 1 0 0 0.25\n" + entities)
    scene("room", entity(1, "Table", "1 0.5 0") + entity(2, "Chair", "0 0.5 2"))
    scene("town", entity(1, "House", "0 0 0", kind="group"))
    click = "mouse {0}\nwait 2\nbutton down\nwait 2\nbutton up\nwait 2\n"
    c.run("place scenes/room.scene 5 0 0\nwait 2\nselect 2\nop set\\t3\\tcolor\\tFF0000FF\nwait 1\ncommand Save\nwait 2\n"
          "place scenes/main.scene 0 0 0\nwait 2\n"  # not in itself
          "open scenes/town.scene\nwait 2\nplace scenes/main.scene 0 0 50\nwait 2\ncommand Save\nwait 2\n"
          "open scenes/room.scene\nwait 2\nplace scenes/town.scene 0 0 0\nwait 2\n"  # it holds this one
          "op set\\t1\\tposition\\t-2 0.5 0\nwait 1\ncommand Save\nwait 2\n"
          "open scenes/main.scene\nsleep 1300\nwait 4\n" + click.format("3 1 0") + "command Copy\ncommand Paste\nwait 2\n")
    table = c.objects.get(3, {})
    c.check(c.objects[2].get("kind") == "group" and c.objects[2].get("prefab") == "2 4294967295 scenes/room.scene" and table.get("parent") == "2", "its objects are under one group")
    c.near(3, "position", [-2, 0.5, 0], "what was changed in the smaller scene is here")
    c.check(table.get("color") == "FF0000FF" and table["override"] == ["color"], "what was changed here stays")
    c.check(len(c.objects) == 7 and len([o for o in c.objects.values() if o.get("prefab", "").endswith("scenes/room.scene")]) == 6, f"a click takes the whole placed scene ({len(c.objects)} objects after a copy)")
    town = open(f"{c.assets}/scenes/town.scene").read()
    c.check(town.count("position -2 0.5 0") == 1 and "room.scene" not in town, "a scene that holds a scene that holds it was written too")
    room = open(f"{c.assets}/scenes/room.scene").read()
    c.check("group" not in room and "fog 1 0 0 0.25" in room and "fog 1 0 0 0.25" not in open(f"{c.assets}/scenes/main.scene").read(), "the smaller file has no group, and its environment stays its own")

def undo():
    c = Case("undo", entity(1, "Floor", "0 -1 0"), LAMP)
    c.run("place prefabs/lamp.prefab 1 0 0\nwait 2\nop set\\t3\\tfield range\\t9\nwait 2\nundo\nwait 2")
    c.check(c.objects[3].get("range") == "6" and c.objects[3]["override"] == [], "undo takes the value and its override back together")
    c = Case("unpack", entity(1, "Floor", "0 -1 0"), LAMP)
    c.run("place prefabs/lamp.prefab 1 0 0\nwait 2\ncommand Unpack prefab\nwait 2")
    c.check(all("prefab" not in o for o in c.objects.values()) and len(c.objects) == 3, "unpacked objects have no link")

# A rod on two joints with one clip, and a stick of 1 m with its origin near one end
def attach():
    c = Case("attach", entity(1, "Figure", "0 0 0", kind="decoration", extra="model models/rod.gltf\n"))
    os.makedirs(f"{c.assets}/models")
    f32 = lambda *v: struct.pack(f"<{len(v)}f", *v)
    def gltf(name, parts, types, more):
        views, accessors, data = [], [], b""
        for part, (kind, component, count, extra) in zip(parts, types):
            views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(part)})
            accessors.append({"bufferView": len(accessors), "componentType": component, "count": count, "type": kind, **extra})
            data += part + b"\0" * (-len(part) % 4)
        open(f"{c.assets}/models/{name}.bin", "wb").write(data)
        json.dump({"asset": {"version": "2.0"}, "buffers": [{"uri": f"{name}.bin", "byteLength": len(data)}], "bufferViews": views, "accessors": accessors, **more}, open(f"{c.assets}/models/{name}.gltf", "w"))
    still = f32(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
    gltf("rod", [f32(0, 0, 0, 0.1, 2, 0, -0.1, 2, 0), struct.pack("<12B", 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0), f32(*[1, 0, 0, 0] * 3),
                 still + f32(0, 0, 0, 1) + still + f32(0, -1, 0, 1), f32(0, 1), f32(0, 0, 0, 1, 0, 0, 0.7071068, 0.7071068)],
         [("VEC3", 5126, 3, {"min": [-0.1, 0, 0], "max": [0.1, 2, 0]}), ("VEC4", 5121, 3, {}), ("VEC4", 5126, 3, {}), ("MAT4", 5126, 2, {}), ("SCALAR", 5126, 2, {"min": [0], "max": [1]}), ("VEC4", 5126, 2, {})],
         {"scene": 0, "scenes": [{"nodes": [0, 2]}], "nodes": [{"name": "root", "children": [1]}, {"name": "hand", "translation": [0, 1, 0]}, {"mesh": 0, "skin": 0}],
          "skins": [{"joints": [0, 1], "inverseBindMatrices": 3}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2}}]}],
          "animations": [{"name": "turn", "samplers": [{"input": 4, "output": 5}], "channels": [{"sampler": 0, "target": {"node": 1, "path": "rotation"}}]}]})
    gltf("stick", [f32(-0.05, -0.1, 0, 0.05, -0.1, 0, 0, 0.9, 0)], [("VEC3", 5126, 3, {"min": [-0.05, -0.1, 0], "max": [0.05, 0.9, 0]})],
         {"scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}], "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}]})
    c.run("select 1\nview 6\nhold hand models/stick.gltf\nwait 4\nweapon-trail\nwait 4\nhold-mouse 0 0\nwait 3\nbutton down\nwait 2\nhold-mouse 0 -40\nwait 3\nbutton up\nwait 3")
    text = open(f"{c.assets}/models/rod.gltf.import").read()
    points = {w[1]: [float(v) for v in w[2:5]] for w in (l.split() for l in text.splitlines()) if w and w[0] == "attach"}
    c.check(points.get("stick_base") == [0, 0, 0], f"the base is at the stick's origin ({text})")
    tip = points.get("stick_tip", [0, 0, 0])
    c.check(tip[1] > 1.0, f"the handle moved the tip up from 0.9 m, and the file has it ({tip})")
    c.check("trail stick_base stick_tip" in text, "a trail runs between them")
    c.run("select 1\nview 6\nhold hand models/stick.gltf\nwait 4\nhold-in-game\nwait 4\nhold-in-game\nwait 4\nhold-mouse 0 0\nwait 3\nbutton down\nwait 2\nhold-mouse 0 -40\nwait 3\nbutton up\nwait 3")
    lines = [l.split() for l in open(f"{c.assets}/models/rod.gltf.import").read().splitlines()]
    c.check([w for w in lines if w[0] == "hold"] == [["hold", "models/stick.gltf", "grip"]], f"the stick is held in the game, once ({lines})")
    grip = [w for w in lines if w[0] == "attach" and w[1] == "grip"]
    c.check(len(grip) == 1 and float(grip[0][3]) > 0.05, f"its point has the handle ({grip})")
    c.near(1, "position", [0, 0, 0], "the figure itself stayed")

def run(case):
    try: case()
    except Exception as e: failed.append(f"{case.__name__}: {e!r}"); print(f"  FAIL  {case.__name__}: {e!r}")

with ThreadPoolExecutor(3) as pool:
    list(pool.map(run, [vertex, surface, clipboard, replacing, instances, update, variant, scene_in_scene, undo, attach]))
shutil.rmtree(work)
print("\n".join(failed[-3:]))
print("FAIL" if failed else "PASS")
sys.exit(1 if failed else 0)
