"""Carve the mirror, crossing tides and spiral well on a 100-cell grid."""
from pathlib import Path
from math import sin,cos,pi,hypot
import json,random,collections

def carve(name):
    file=Path(__file__).resolve().parents[1]/'maps'/('veil_'+name+'.tmj')
    d=json.loads(file.read_bytes())
    ground,walls,habitats,*objects=d['layers']
    cells=set()
    def spot(x,y,r):
        for i in range(max(2,int(x-r)),min(98,int(x+r)+1)):
            for j in range(max(2,int(y-r)),min(98,int(y+r)+1)):
                if hypot(i-x,j-y)<=r:cells.add((i,j))
    def trail(points,r):
        for (x,y),(u,v) in zip(points,points[1:]):
            m=int(hypot(x-u,y-v))+1
            for t in range(m+1):spot(x+(u-x)*t/m,y+(v-y)*t/m,r)
    if name=='void':
        # Twin arcs meet at the corners of an eye. Four crooked spokes lead
        # to the separated moons beyond the eyelids.
        spot(50,50,14)
        for sign in [-1,1]:
            trail([(x,50+sign*25*sin(pi*(x-9)/82)) for x in range(9,92)],5)
            trail([(50,50),(48+sign*11,50+sign*10),(50+sign*9,50+sign*25)],4)
            for side in [-1,1]:
                x,y=50+side*34,50+sign*36
                trail([(50+side*24,50+sign*20),(x-side*6,y),(x,y)],4)
                spot(x,y,11)
                trail([(50,50),(50+side*39,50)],3)
                spot(50+side*39,50,8)
    elif name=='astral':
        # Three tide channels peel away from offset islands.
        for j in range(3):
            tide=[(x,20+j*30+10*sin(x/12+j*1.7)) for x in range(9,92)]
            trail(tide,7)
            for x in (12,45,84):spot(*tide[x-9],10)
        for x,y,u,v in [(13,24,27,55),(53,13,68,60),(30,50,15,80),(79,54,59,84),(89,24,85,48)]:
            trail([(x,y),(u,v)],4)
        spot(55,84,10)
    else:
        # Twin spiral arms, broken by two radial shortcuts.
        for phase in (0,pi):
            arm=[]
            for i in range(301):
                r=9+i*.12
                t=phase-1.25+i*.016
                arm.append((50+r*cos(t),50+r*sin(t)))
            trail(arm,7)
            spot(*arm[210],10)
        spot(50,50,11)
        trail([(16,84),(27,72),(43,65)],6)
        trail([(75,48),(88,37)],5)
    for layer in objects:
        for o in layer['objects']:
            x=(o['x']+o.get('width',0)/2)/256
            y=(o['y']+o.get('height',0)*(-.5 if 'gid' in o else .5))/256
            u,v=min(cells,key=lambda pt:(hypot(pt[0]-x,pt[1]-y),pt))
            trail([(u,v),(x,y)],4)
            spot(x,y,4)
            if o['name'] in ('Astral','Null'):o['name']={'Astral':'Starwake','Null':'Stillwell'}[o['name']]
    door=objects[0]['objects'][0]
    start=(int(door['x']/256),int(door['y']/256))
    dist={start:0}
    queue=collections.deque([start])
    while queue:
        x,y=queue.popleft()
        for pt in ((x+1,y),(x-1,y),(x,y+1),(x,y-1)):
            if pt in cells and pt not in dist:
                dist[pt]=dist[x,y]+1
                queue.append(pt)
    assert len(cells)==len(dist),(name,len(cells),len(dist))
    rng=random.Random(name)
    ground['data']=[rng.randrange(1,17) for _ in range(10000)]
    walls['data']=[0 if (i%100,i//100) in cells else rng.randrange(17,33) for i in range(10000)]
    ground['name'],walls['name']=d['properties'][1]['value']+' floor','Basalt'
    file.write_bytes(json.dumps(d,ensure_ascii=False,separators=(',',':')).encode()+b'\n')

if __name__=='__main__':
    for region in ('void','astral','null'):carve(region)
