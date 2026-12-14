"""Rebuild the three Sporeheart collision fields.
Keep NPCs, gates, encounter pools, tier values and per-species weights intact.
"""
import json
from collections import deque
from math import hypot, floor, ceil
from pathlib import Path

MAPS = Path(__file__).resolve().parents[1] / 'maps'
SIZE = 100
TILE = 256


class Floor:
    def __init__(self):
        self.cells = set()

    def stamp(self, x, y, w, h=None, power=2, add=True):
        h = h or w
        for i in range(max(1, floor(x-w)), min(99, ceil(x+w))):
            for j in range(max(1, floor(y-h)), min(99, ceil(y+h))):
                if abs((i+.5-x)/w)**power + abs((j+.5-y)/h)**power <= 1:
                    (self.cells.add if add else self.cells.discard)((i,j))

    def path(self, r, *points):
        for (x,y),(u,v) in zip(points,points[1:]):
            steps = max(1,ceil(2*hypot(x-u,y-v)))
            for i in range(steps+1):
                self.stamp(x+(u-x)*i/steps,y+(v-y)*i/steps,r)


def sporeheart(f):
    # A ring around an isolated nucleus, eight swollen fruiting bodies and
    # two outer crescent routes. Only alternating lobes feed the inner ring.
    f.stamp(50,50,10)
    f.stamp(50,50,21)
    f.stamp(50,50,14,add=False)
    f.stamp(50,50,8)
    f.path(2.7,(50,33),(50,66))
    pods = [(13,13,12,11),(47,13,15,10),(83,16,13,13),(88,48,10,14),
            (82,82,16,15),(47,87,15,11),(15,83,12,14),(13,47,11,14)]
    for n,(x,y,w,h) in enumerate(pods):
        f.stamp(x,y,w,h)
        if n in (1,2,4,6,7):
            f.stamp(x+2,y-1,3.5,4.5,add=False)
    f.path(3.5,(5,8),(12,14),(24,19),(33,13),(45,13))
    f.path(3,(13,13),(10,26),(15,39),(13,47),(9,65),(16,80))
    f.path(3,(47,16),(43,25),(49,33))
    f.path(3.5,(51,12),(67,8),(83,16),(91,31),(87,49))
    f.path(3,(83,16),(72,26),(65,23),(60,35))
    f.path(3.5,(88,46),(77,54),(66,48))
    f.path(3,(87,54),(93,63),(82,82),(66,91),(48,86))
    f.path(3.6,(82,82),(65,66),(61,62))
    f.path(3,(47,87),(43,77),(50,67))
    f.path(3,(16,83),(26,90),(39,84),(47,87))
    f.path(3,(17,83),(26,73),(25,65),(37,60))
    f.path(3.5,(13,47),(24,42),(34,48))
    # The northern cyst and its necrotic spur use two existing elite pools.
    f.stamp(70,8,5)
    f.stamp(88,9,5)
    f.stamp(72,17,5)


def seedvault(f):
    # Alternating banks of cultivation beds. Each chamber wraps around a
    # raised seed tray; cross aisles meet the spine at different levels.
    f.path(3,(5,8),(15,8),(20,15),(31,15),(38,9),(51,9))
    f.path(3.5,(51,9),(51,34),(45,40),(45,54),(55,64),(55,89))
    for x,y,w,h in [(20,14,12,9),(79,12,17,9),(26,35,18,9),(74,37,13,11),
                    (15,61,12,13),(78,61,17,8),(28,86,18,10),(80,86,14,11)]:
        f.stamp(x,y,w,h,4)
        f.stamp(x,y,w*.51,h*.42,4,False)
    f.path(3,(47,10),(67,10))
    f.path(3,(20,20),(20,30),(12,30))
    f.path(3,(80,18),(80,30),(85,30))
    f.path(3,(33,36),(51,36),(66,36))
    f.path(3,(14,42),(14,51))
    f.path(3,(80,45),(87,52),(87,57))
    f.path(3,(24,60),(36,60),(36,52),(49,52),(59,52),(59,61),(66,61))
    f.path(3,(11,71),(11,80),(19,80))
    f.path(3,(80,68),(80,76),(91,76))
    f.path(3,(41,87),(69,87))
    f.stamp(53,47,5)
    f.stamp(73,70,4)
    f.path(3,(61,87),(61,95),(69,95))
    f.stamp(65,94,5)
    f.stamp(63,95,4)


def veinmaze(f):
    # Braided diagonal veins, forked anastomoses and terminal sacs. Keep a
    # second, thinner return route on the opposite side of each branch.
    f.path(4.2,(4,18),(20,23),(29,39),(45,42),(53,52),(68,53),(78,68),(94,78))
    f.path(3,(11,20),(17,8),(33,8),(38,17),(32,29),(41,42))
    f.path(2.5,(22,27),(9,35),(9,47),(21,54),(29,40))
    f.path(3.2,(9,44),(15,60),(7,74),(14,91),(28,88),(34,74),(21,54))
    f.path(2.6,(14,61),(22,75),(29,76),(42,65),(54,52))
    f.path(3.3,(32,76),(45,88),(57,91),(67,80),(60,67),(43,65))
    f.path(2.5,(66,80),(77,67),(88,49),(78,35),(66,37),(68,53))
    f.path(3.3,(78,67),(76,83),(85,92),(95,88),(93,77),(93,61),(88,49))
    f.path(3.3,(38,18),(49,11),(63,16),(68,36),(51,52))
    f.path(2.5,(46,43),(51,32),(46,23),(49,11))
    f.path(2.6,(64,19),(74,8),(89,8),(95,24),(89,32),(78,36),(74,20),(83,16))
    for x,y,r in [(9,20,8),(17,10,6),(33,11,7),(32,40,8),(12,46,7),
                  (18,58,6),(15,88,8),(33,76,7),(55,88,9),(46,65,7),(54,50,8),
                  (77,68,7),(90,84,9),(87,49,7),(61,16,8),(80,33,7),(87,11,7)]:
        f.stamp(x,y,r)


def flood(cells):
    start=min(cells)
    reached={start}
    queue=deque([start])
    while queue:
        x,y=queue.popleft()
        for point in [(x+1,y),(x-1,y),(x,y+1),(x,y-1)]:
            if point in cells and point not in reached:
                queue.append(point)
                reached.add(point)
    return reached


def build(key,plan):
    path=MAPS/(key+'.tmj')
    m=json.loads(path.read_bytes())
    floorplan=Floor()
    plan(floorplan)
    layers={l['name']:l for l in m['layers']}
    anchors=[]
    for group in ('player_spawns','teleporters','npcs','Terrain landmarks'):
        for o in layers[group]['objects']:
            x=(o['x']+.5*o['width'])/TILE
            y=(o['y']+(-.5 if 'gid' in o else .5)*o['height'])/TILE
            anchors.append((floor(x),floor(y)))
            floorplan.stamp(x,y,3.7 if 'gid' not in o else 2.5)
    cells=floorplan.cells
    assert flood(cells)==cells and all(a in cells for a in anchors)
    interior={(x,y) for x,y in cells if all((x+i,y+j) in cells
              for i in (-1,0,1) for j in (-1,0,1))}
    assert set(anchors)<=flood(interior)
    walls=next(l for l in m['layers'] if l['type']=='tilelayer' and 0 in l['data'])
    walls['data']=[0 if (x,y) in cells else 17+(y%4)*4+x%4 for y in range(100) for x in range(100)]
    counts={}
    for o in layers["spawns"]["objects"]:
        counts[o["id"]]=sum(o["x"]<(x+1)*TILE and o["x"]+o["width"]>x*TILE and
                             o["y"]<(y+1)*TILE and o["y"]+o["height"]>y*TILE
                             for x,y in cells)
    assert min(counts.values())>0,counts
    print(key,len(cells),counts)
    path.write_bytes(json.dumps(m,ensure_ascii=False,separators=(',',':')).encode())


if __name__=='__main__':
    for key,plan in [('bio',sporeheart),('bio_lab',seedvault),('bio_micro',veinmaze)]:
        build(key,plan)
