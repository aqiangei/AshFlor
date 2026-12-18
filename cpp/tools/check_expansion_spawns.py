"""Check expansion spawn budgets, terrain coverage and entry buffers."""
import json
import math
from pathlib import Path

MAPS = Path(__file__).resolve().parents[2] / "maps"
BUDGETS = {
    "veil_arctic": 1764, "veil_glacier": 2102, "veil_polar": 2076,
    "veil_void": 912, "veil_astral": 1445, "veil_null": 1486,
    "bio": 3415, "bio_lab": 3445, "bio_micro": 3403,
}


def check(name, expected):
    doc = json.loads((MAPS / (name + ".tmj")).read_bytes())
    walls = doc["layers"][1]["data"]
    layers = {layer["name"]: layer for layer in doc["layers"]}
    covered = set()
    budget = 0
    for zone in layers["spawns"]["objects"]:
        assert "polygon" not in zone
        x, y, w, h = [zone[k] / 256 for k in ("x", "y", "width", "height")]
        assert all(n.is_integer() for n in (x, y, w, h))
        density = next(p["value"] for p in zone["properties"] if p["name"] == "density")
        budget += math.ceil(w * h * 256**2 * density * 9000 / 60000**2)
        for i in range(int(x), int(x+w)):
            for j in range(int(y), int(y+h)):
                assert 0 <= i < doc["width"] and 0 <= j < doc["height"]
                assert not walls[j * doc["width"] + i] and (i, j) not in covered, (name, i, j)
                covered.add((i, j))
    for key in ("player_spawns", "teleporters", "npcs"):
        for obj in layers.get(key, {}).get("objects", []):
            for i, j in covered:
                assert (abs((i+.5)*256 - obj["x"] - obj["width"]/2) > 512 + obj["width"]/2
                        or abs((j+.5)*256 - obj["y"] - obj["height"]/2) > 512 + obj["height"]/2)
    assert budget == expected and len(covered) >= .98 * walls.count(0), name
    print(name, budget, len(covered), walls.count(0))


if __name__ == "__main__":
    for map_name, target in BUDGETS.items():
        check(map_name, target)
