"""Paint three independent polar layouts using hand-plotted paths in Tiled cells."""
from collections import Counter, deque
from math import cos, sin, hypot, pi, ceil
from pathlib import Path
import json

ROOT = Path(__file__).resolve().parents[1] / 'maps'
SIZE = 256
def layout(name):
    cells = {}
    def route(level, r, *points):
        if name == 'glacier': r *= .73
        elif name == 'arctic': r *= .79
        for (x,y),(u,v) in zip(points,points[1:]):
            dx,dy = u-x,v-y
            for j in range(max(2,int(min(y,v)-r)),min(98,ceil(max(y,v)+r))):
                for i in range(max(2,int(min(x,u)-r)),min(98,ceil(max(x,u)+r))):
                    a,b = i+.5-x,j+.5-y
                    t = max(0,min(1,(a*dx+b*dy)/max(1,dx*dx+dy*dy)))
                    if hypot(a-t*dx,b-t*dy) <= r:
                        cells[i,j] = level

    if name == 'arctic':
        # A serrated spine with side cirques; three steep passes onto the shelf.
        route(12,5,(14,20),(28,11),(39,20),(50,12),(60,19),(73,9),(87,22))
        route(12,6,(39,20),(48,26),(61,19))
        route(33,4,(14,20),(10,35),(23,44),(31,33),(41,41),(50,32),(60,43),(72,31),(82,44),(92,32),(87,22))
        route(33,3,(28,11),(31,33))
        route(33,3,(73,9),(72,31))
        route(33,4,(48,26),(50,48))
        route(54,5,(23,44),(14,57),(27,64),(39,53),(50,58),(60,49),(74,62),(90,50),(82,44))
        route(54,6,(50,48),(50,58))
        route(54,3,(39,53),(41,41))
        route(54,3,(60,49),(60,43))
        route(75,4,(14,57),(8,79),(21,91),(33,73),(46,88),(58,71),(74,90),(89,78),(74,62))
        route(75,4,(27,64),(33,73))
        route(75,4,(50,58),(58,71))
        route(75,6,(72,74),(74,89))
        route(75,6,(18,85),(21,89))
        route(75,5,(43,82),(46,89))
    elif name == 'glacier':
        # Staggered suspended shelves spanning a long, broken north/south rift.
        route(12,5,(14,12),(36,9),(53,13),(68,10),(87,13))
        route(12,4,(36,9),(30,22),(54,18))
        route(33,5,(14,12),(9,34),(26,36),(39,30),(49,34))
        route(33,5,(87,13),(91,26),(65,24),(53,36),(48,49))
        route(33,3,(49,34),(53,36))
        route(33,4,(75,25),(70,39),(87,43))
        route(54,4,(9,34),(17,52),(42,46),(49,49),(63,52),(87,43),(92,54))
        route(54,5,(26,36),(32,46))
        route(54,5,(17,52),(9,66),(29,66),(45,59),(61,63),(92,54))
        route(54,3,(49,49),(45,59))
        route(75,5,(9,66),(9,89),(29,84),(46,90),(61,81),(82,91),(91,78),(76,69),(56,76),(39,72),(24,78))
        route(75,3,(29,66),(24,78),(29,84))
        route(75,4,(92,54),(84,65),(76,69))
        route(75,4,(61,63),(56,76),(61,81))
        route(75,5,(74,71),(74,78))
        route(75,5,(45,87),(39,72))
    else:
        # Six hollow nests, an inner crown, three outer arcs and a central roost.
        def ray(a,r):
            a *= pi/180
            return 50+r*cos(a),50+r*sin(a)
        for i,a in enumerate(range(-90,270,60)):
            level = [12,33,54,75,75,33][i]
            route(level,4,ray(a,18),ray(a-17,33),ray(a,45),ray(a+17,33),ray(a,18))
            route(level,3,ray(a,31),ray(a,44))
            if i in (1,2,3,4):
                route(75 if i in (2,3) else 54,3.5,ray(a+17,33),ray(a+30,41),ray(a+43,33))
            if i in (2,3,4):
                route(75,5,ray(a,30),ray(a,39))
            route(54 if i in (1,2,3,4) else 33,3.5,ray(a,18),ray(a+60,18))
        for a in (-90,30,150):
            route(54,3,ray(a,6),ray(a,18))
        route(54,8,(50,48),(50,52))
        route(12,5,(42,13),(51,18))
    return cells


def paint(name):
    path = ROOT / f'veil_{name}.tmj'
    m = json.loads(path.read_text('utf8'))
    ground, walls, bands, doors, portals, landmarks = m['layers']
    cells = layout(name)
    entry = doors['objects'][0]
    x,y = entry['x']//SIZE,entry['y']//SIZE
    for i in range(x-2,x+3):
        for j in range(y-2,y+3):
            cells[i,j] = 0
    for gate in doors['objects']+portals['objects']:
        i,j = int(gate['x']//SIZE),int(gate['y']//SIZE)
        for u in range(-3,4):
            for v in range(-3,4):
                cells.setdefault((i+u,j+v),12 if j<25 else 54)
    for obj in landmarks['objects']:
        for i in range(int(obj['x']//SIZE),ceil((obj['x']+obj['width'])/SIZE)):
            for j in range(int((obj['y']-obj['height'])//SIZE),ceil(obj['y']/SIZE)):
                if (i,j) not in cells:
                    cells[i,j] = cells[min(cells,key=lambda k:(i-k[0])**2+(j-k[1])**2)]
    seen = {(x,y)}
    queue = deque(seen)
    while queue:
        i,j = queue.popleft()
        for k in ((i+1,j),(i-1,j),(i,j+1),(i,j-1)):
            if k in cells and k not in seen:
                seen.add(k)
                queue.append(k)
    assert len(seen)==len(cells)
    walls['data'] = [0 if (i,j) in cells else 17+i%4+4*(j%4) for j in range(100) for i in range(100)]
    path.write_bytes(json.dumps(m,ensure_ascii=False,separators=(',',':')).encode())


if __name__ == '__main__':
    for realm in ('arctic','glacier','polar'):
        paint(realm)
