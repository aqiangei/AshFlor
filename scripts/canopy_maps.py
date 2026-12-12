"""Generate the six authored canopy maps, append manifest and garden gateway idempotently."""
import json
from pathlib import Path

MAPS = Path(__file__).resolve().parents[1] / "maps"
TILE = 256
REGIONS = [('grove', '蜜芽林', '#61be76'), ('fen', '镜沼', '#55c7b4'), ('ridge', '丹枫岭', '#e98d48'), ('reef', '珊瑚湾', '#58badc'), ('hollow', '夜晶窟', '#ad8edf'), ('crown', '天冠庭', '#e8c254')]
IDS = ["garden"] + ["canopy_" + r[0] for r in REGIONS]
COLORS = ["#1ea660"] + [r[2] for r in REGIONS]
LINKS = [dict(E=1), dict(W=0, E=2, X=6), dict(W=1, E=3, X=5),
         dict(W=2, E=4, X=6), dict(W=3, E=5), dict(W=4, E=6, X=2), dict(W=5, E=1, X=3)]


def props(**kw):
    types = {bool: "bool", float: "float", int: "float", str: "string"}
    return [dict(name=k, type="color" if k == "color" else types[type(v)], value=v)
            for k, v in kw.items()]


def write(name, obj, indent=None):
    text = json.dumps(obj, ensure_ascii=False, indent=indent,
                      separators=None if indent else (",", ":")) + "\n"
    if name == "maps.json":
        text = text.replace("\n", "\r\n")
    (MAPS / name).write_bytes(text.encode())


def group(index, name):
    return dict(id=index, name=name, type="objectgroup", objects=[], visible=True, opacity=1, x=0, y=0)


def obj(index, kind, x, y, size, name="", **kw):
    return dict(id=index, type=kind, name=name, x=x*TILE, y=y*TILE,
                width=size*TILE, height=size*TILE, point=not size, visible=True, rotation=0,
                properties=props(**kw))


def pad(index, x, y, target):
    return obj(index, "teleporter", x, y, 0, "to_" + IDS[target],
               targetMap=IDS[target], targetSpawn=IDS[target] if target else "spawn",
               radius=110, color="#ff" + COLORS[target][1:])


def integrate():
    manifest = json.loads((MAPS/"maps.json").read_bytes())
    for name in IDS[1:]:
        if not any(m["file"] == name+".tmj" for m in manifest["maps"]):
            manifest["maps"].append(dict(file=name+".tmj", appendAfterPrestige=True))
    write("maps.json", manifest, 2)
    path = MAPS/"garden.tmj"
    raw = path.read_bytes()
    garden = json.loads(raw)
    layers = {l["name"]:l for l in garden["layers"]}
    gates = layers["teleporters"]["objects"]
    if any(o["name"]=="to_canopy_grove" for o in gates):
        return
    assert all(not layers["source_collision"]["data"][y*garden["width"]+x]
               for x in range(42,45) for y in range(44,47))
    gate = pad(garden["nextobjectid"],43.5,45.5,1)
    # Preserve source numbers verbatim in the imported single-line garden file.
    key = b'"nextobjectid":' + str(gate["id"]).encode()
    anchor = raw.index(b'"objects":[', raw.index(b'"name":"teleporters"')) + len(b'"objects":[')
    raw = raw[:anchor] + json.dumps(gate,separators=(",",":")).encode() + b"," + raw[anchor:]
    raw = raw.replace(key,b'"nextobjectid":'+str(gate["id"]+1).encode(),1)
    gates.insert(0,gate)
    garden["nextobjectid"] += 1
    assert json.loads(raw) == garden
    path.write_bytes(raw)


if __name__ == "__main__":
    import subprocess, sys
    for tool in ['grove_map']+[f'realm{i}' for i in range(2,7)]:
        subprocess.run([sys.executable, '-B', '-X', 'utf8', str(Path(__file__).with_name(tool+'.py'))], check=True)
    integrate()
