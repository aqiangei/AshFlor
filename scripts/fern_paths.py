"""Rebuild the Fern Age terrain. Input maps retain their original encounter IDs."""
import json
from pathlib import Path
from math import cos, sin, pi

MAPS = Path(__file__).resolve().parents[1] / "maps"
SIDE = 100
FERN,AMBER,FAULT=range(3)


def draw(layout):
    floor = set()
    def oval(x,y,a,b,angle=0,cut=False):
        if not cut:
            a*=.86
            b*=.86
        c,s = cos(angle*pi/180),sin(angle*pi/180)
        for i in range(2,98):
            for j in range(2,98):
                u,v=i+.5-x,j+.5-y
                if ((c*u+s*v)/a)**2+((c*v-s*u)/b)**2<=1:
                    (floor.discard if cut else floor.add)((i,j))

    def road(r,*nodes):
        r*=.74
        for (x,y),(u,v) in zip(nodes,nodes[1:]):
            for i in range(2,98):
                for j in range(2,98):
                    t=min(1,max(0,((i+.5-x)*(u-x)+(j+.5-y)*(v-y))/((u-x)**2+(v-y)**2)))
                    if (i+.5-x-t*(u-x))**2+(j+.5-y-t*(v-y))**2<=r*r:
                        floor.add((i,j))

    if layout is FERN:
        # A fiddlehead: paired leaflets on a curved trunk and a coiled tip.
        road(4,(13,17),(24,31),(42,39),(54,54),(53,67),(67,80),(79,81))
        for x,y,a,b,turn in [(14,16,13,9,24),(35,15,19,7,-18),(17,49,20,8,-56),
                             (43,28,18,7,-69),(24,71,23,9,-46),(64,33,22,9,-43),
                             (75,47,21,8,-15),(45,78,18,7,-57),(50,48,10,9,0)]:
            oval(x,y,a,b,turn)
        road(3,(20,25),(30,17),(43,13),(55,22),(63,32))
        road(3,(13,51),(10,71),(17,81),(33,90),(48,84),(54,81),(65,82))
        road(3,(28,69),(39,43),(52,49),(65,32),(80,18),(92,25),(85,47),(75,56))
        road(3,(75,56),(66,42))
        for x,y in [(81,18),(14,82),(84,47),(54,82)]:
            oval(x,y,10,9)
        curl=[(79+(5+i*.72)*cos(i*.45),78+(5+i*.72)*sin(i*.45)) for i in range(21)]
        road(3.5,*curl)
        road(3,(77,58),(87,66))
        oval(80,79,8,8)
    elif layout is AMBER:
        # Honeycomb basins, with faceted rims and broken amber inclusions.
        for x,y,a,b in [(14,14,11,10),(38,16,12,12),(76,15,13,11),(14,48,11,14),
                        (50,50,16,15),(84,41,11,15),(23,82,14,12),(50,83,10,11),
                        (81,80,14,14),(68,61,9,9),(88,58,8,8)]:
            for i in range(2,98):
                for j in range(2,98):
                    u,v=abs(i+.5-x)/a,abs(j+.5-y)/b
                    if max(u,v,u*.55+v*.75)<.81:
                        floor.add((i,j))
        for nodes in [
            [(14,14),(38,14),(57,26),(75,14),(88,29),(84,41),(89,58),(80,81)],
            [(15,14),(15,48),(24,64),(23,83),(51,83),(64,62),(76,68),(81,81)],
            [(14,47),(31,37),(39,25)],[(31,37),(50,51),(73,45),(85,41)],
            [(57,26),(50,51),(24,64)],[(50,51),(64,62)],
            [(51,83),(66,90),(81,81)],[(73,45),(75,14)]]:
            road(2.7,*nodes)
        for x,y in [(51,40),(41,54),(59,54),(77,79),(16,51),(25,84),(85,38),(39,15)]:
            oval(x,y,4,3,28,True)
    else:
        # Descending fault terraces crossed by a reverse diagonal shear.
        for nodes in [
            [(7,7),(30,12),(40,23),(51,18),(67,7),(89,13)],
            [(7,31),(25,21),(42,35),(64,33),(81,19),(94,24)],
            [(6,63),(25,44),(49,49),(67,36),(82,47),(93,35)],
            [(9,83),(35,59),(51,64),(66,50),(87,65)],
            [(10,94),(39,74),(55,77),(70,63),(83,80),(95,73)],
            [(41,94),(55,86),(69,91),(82,80)]]:
            road(3.7,*nodes)
        road(3,(14,13),(10,31),(16,51),(23,58),(21,83))
        road(3,(30,12),(28,21),(30,32),(43,34),(50,49),(51,64),(55,77),(55,86))
        road(3,(84,13),(81,19),(93,35),(82,47),(87,65),(81,80))
        for x,y,a,b,ang in [(14,13,12,11,0),(24,18,12,6,8),(55,16,15,6,-27),
                           (82,19,11,8,32),(24,57,13,6,-36),(49,48,13,8,-14),
                           (21,83,14,7,-26),(54,78,11,6,-15),(82,47,13,8,-50)]:
            oval(x,y,a,b,ang)
        oval(81,80,16,15)
        oval(81,80,7,6,0,True)
    return floor


def build(stem,layout):
    path = MAPS / (stem+'.tmj')
    d=json.loads(path.read_text(encoding='utf8'))
    floor=draw(layout)
    ground,walls,spawns,*others=d['layers']
    for layer in others:
        for o in layer['objects']:
            x,y=o['x']/256,o['y']/256
            if 'gid' in o:
                x+=o['width']/512
                y-=o['height']/512
            for u in range(int(x)-2,int(x)+3):
                for v in range(int(y)-2,int(y)+3):
                    floor.add((u,v))
    # Report all detached pockets, including one-cell fragments.
    seen=set()
    todo=[next(iter(floor))]
    while todo:
        x,y=todo.pop()
        if (x,y) in seen or (x,y) not in floor:
            continue
        seen.add((x,y))
        todo.extend(((x-1,y),(x+1,y),(x,y-1),(x,y+1)))
    assert seen==floor, (stem,len(floor-seen),sorted(floor-seen)[:6])
    mask=2166136261
    for i,g in enumerate(ground['data']):
        block=(i%SIDE,i//SIDE) not in floor
        walls['data'][i]=g+16 if block else 0
        mask=((mask^block)*16777619)&0xffffffff
    print(stem,10000-len(floor),mask)
    path.write_text(json.dumps(d,ensure_ascii=False,separators=(',',':')),encoding='utf8')


if __name__=='__main__':
    build('jurassic',FERN)
    build('jurassic_pangea',AMBER)
    build('jurassic_tectonics',FAULT)
