"""Rebuild Honeybough from hand-authored region contours, trails and encounter pools."""
import math, json, random
from pathlib import Path
from collections import deque,Counter
from canopy_maps import MAPS, group, obj, pad, props, write
N=152
rng=random.Random(801)
Z=['三叶原野','蜜蜡蜂场','风铃溪滩','腐木菌床','年轮集市','荆棘狩猎场','琥珀矿谷','雾丝林','蜜心古树']
LAND=[(74,128),(30,115),(118,114),(25,75),(73,79),(122,74),(30,32),(121,31),(76,22)]
BOSSES=[(1,18,110,'grove_queen',26),(3,16,71,'grove_colony',45),(5,135,71,'grove_huntsman',57),(7,129,29,'grove_weaver',77),(8,76,17,'canopy_1_4',88)]
GATES=[(68,143,0),(141,112,2),(85,10,6)]
SHORTCUTS=[(31,51,58,85,'年轮西站'),(115,54,88,83,'年轮东站'),(76,32,77,70,'年轮北站')]
grid={}
def disk(x,y,a,b=None):
    b=b or a
    for yy in range(max(0,int(y-b)),min(N,int(y+b)+1)):
        for xx in range(max(0,int(x-a)),min(N,int(x+a)+1)):
            if ((xx-x)/a)**2+((yy-y)/b)**2<=1.00001:yield xx,yy
def paint(z,points,v=0):
    for pt in points:grid[pt]=(z,v)
def island(z,*ellipses):
    for args in ellipses:paint(z,disk(*args))
def poly(z,points,v=0):
    for y in range(N):
        hits=sorted(x+(xx-x)*(y-a)/(b-a) for (x,a),(xx,b) in zip(points,points[1:]+points[:1]) if min(a,b)<=y<max(a,b))
        for lo,hi in zip(hits[::2],hits[1::2]):
            for x in range(math.ceil(lo),math.ceil(hi)):grid[x,y]=z,v
def path(z,r,pts,v=0,only=False):
    for (a,b),(c,d) in zip(pts,pts[1:]):
        steps=max(1,math.ceil(2*math.hypot(a-c,b-d)))
        for j in range(steps+1):
            x,y=round(a+(c-a)*j/steps),round(b+(d-b)*j/steps)
            for p in disk(x,y,r):
                if not only or (p in grid and grid[p][1]<8):grid[p]=(z,v)
def loop(z,cx,cy,a,b,r,fromdeg=0,todeg=360,v=0):
    path(z,r,[(cx+a*math.cos(i*math.pi/180),cy+b*math.sin(i*math.pi/180)) for i in range(fromdeg,todeg+1,3)],v)
def hexagon(z,x,y,r,v=0):
    poly(z,[(x+r*math.cos(i*math.pi/3),y+r*math.sin(i*math.pi/3)) for i in range(6)],v)
# The meadow follows a three-lobed leaf. Branches, islands, not box rooms.
island(0,(73,135,14,13),(57,125,16,12),(86,125,17,13),(70,113,12,15),(98,143,7,5))
path(0,3,[(78,137),(87,143),(98,143)])
for x,y,a,b in [(54,125,4,2),(85,124,3,5),(70,108,3,3),(60,135,2,2)]:
    paint(0,disk(x,y,a,b),8)
for x,y in [(51,120),(74,117),(95,128)]:paint(0,disk(x,y,4,2),4)
# The waxworks: a broken honeycomb. A sticky direct crossing vs dry perimeter.
for x,y,r in [(18,110,14),(38,100,13),(37,121,13),(21,136,11),(9,124,5)]:
    hexagon(1,x,y,r)
path(1,4,[(13,118),(13,132),(24,136),(36,128)])
path(1,4,[(16,107),(29,100),(38,101),(39,120),(46,124)])
path(1,3,[(39,120),(24,114),(18,110)],4)
for x,y,r in [(31,121,3),(21,102,3),(27,133,3),(39,99,5),(16,116,2)]:hexagon(1,x,y,r,8)
# River delta. Flooded banks, stepping islands, two bridges and a southern ford.
island(2,(114,118,17,24),(134,112,14,12),(127,132,14,14),(107,101,10,10))
path(2,5,[(114,92),(118,103),(127,111),(127,119),(115,128),(115,142)],4)
path(2,3,[(114,92),(118,103),(127,111),(127,119),(115,128),(115,143)],11)
path(2,1,[(105,102),(129,102)],5)
path(2,1,[(115,117),(137,117)],5)
path(2,3,[(107,136),(128,136)],4)
island(2,(122,118,2,3),(133,103,5,4),(104,114,4,3))
paint(2,disk(137,112,2,4),11)
# Rotwood: radial shelves around a fallen bole; narrow cuts let players kite.
island(3,(24,75,20,18),(40,82,13,10),(13,62,10,12),(35,58,12,9),(31,51,6,7))
path(3,3,[(9,56),(22,65),(29,75),(42,79)],8)
path(3,2,[(26,70),(32,64),(40,62)],8)
path(3,2,[(17,89),(24,83),(24,76)],8)
for x,y in [(13,76),(34,85),(16,58),(38,58)]:paint(3,disk(x,y,3,2),9)
path(3,2,[(14,86),(18,79),(22,74),(28,66),(28,59)])
path(3,1,[(34,90),(33,83),(36,76),(40,72)])
# The midland ring is a safe interchange enclosed by two timber ramparts.
loop(4,73,78,20,16,4)
loop(4,73,78,11,9,2)
for a,b in [((53,78),(93,78)),((73,62),(73,94)),((58,67),(87,89))]:
    path(4,2,[a,b])
island(4,(73,78,8,6),(57,85,5),(88,83,5),(77,70,4))
loop(4,73,78,11,9,1,0,360,3)
# Thorn preserve: long firing lanes and short, staggered escape cuts.
poly(5,[(99,76),(107,62),(122,63),(131,54),(144,60),(147,78),(136,91),(129,86),(123,97),(110,85),(111,76)])
for trail in [[(113,62),(109,71),(120,74)],[(142,78),(131,80),(125,86)],[(117,85),(124,79),(129,68),(126,61)],[(136,55),(134,63),(141,65)]]:
    path(5,1,trail,8)
path(5,3,[(104,76),(116,77),(121,79),(133,71),(137,68)])
island(5,(115,54,5),(124,66,6),(134,73,7))
# Amber quarry: ramp spirals inward. The short eastern bridge bypasses a bend.
loop(6,30,29,23,19,4,18,337)
loop(6,30,29,13,10,3,-40,241)
path(6,3,[(9,19),(18,19),(24,21)])
path(6,3,[(52,35),(43,31),(42,25)])
island(6,(31,30,6,5),(50,16,7),(28,45,7,5),(12,36,6))
path(6,2,[(32,39),(29,29)])
path(6,1,[(39,17),(39,10)],5)
# Silk forest: webs across an open basin, nests behind radial spurs.
island(7,(122,30,23,22),(103,23,11,13),(135,17,9,10),(133,43,13,8))
loop(7,120,30,16,14,1,0,360,4)
loop(7,120,30,9,8,1,0,360,4)
for a in range(0,360,60):
    u,v=math.cos(math.radians(a)),math.sin(math.radians(a))
    path(7,1,[(120+7*u,30+7*v),(120+19*u,30+17*v)],4)
for x,y,a,b in [(105,15,3,5),(111,29,3,2),(137,22,3,3),(116,42,4,2),(129,38,3,3),(134,14,3,3)]:
    paint(7,disk(x,y,a,b),9)
# The tree: three root circuits behind a split moat. At least two ways out.
island(8,(76,17,15,13),(64,22,8),(90,24,8),(75,32,7))
for trail in [[(66,21),(59,29),(60,37),(53,44)],[(85,22),(93,31),(90,40),(97,46)],[(71,23),(72,39),(65,48),(64,55)]]:
    path(8,3,trail)
loop(8,76,17,10,9,1,40,134,8)
loop(8,76,17,10,9,1,202,322,8)
# Hand-laid links: wide migration routes versus narrow secondary trails.
links=[
 (0,3,[(71,109),(66,101),(70,94)]),(0,2,[(87,119),(94,112),(104,111)]),
 (1,3,[(36,102),(33,94),(26,86)]),(1,2,[(41,102),(52,97),(57,88)]),
 (2,3,[(106,104),(99,97),(92,92),(88,86)]),(2,2,[(131,106),(137,94),(134,84)]),
 (3,3,[(42,85),(54,80)]),(3,2,[(31,54),(28,43)]),(3,2,[(11,56),(12,42)]),
 (5,3,[(91,78),(102,73),(110,74)]),(5,2,[(124,65),(114,54),(108,45)]),
 (5,2,[(140,68),(144,56),(137,44)]),
 (6,2,[(41,43),(50,43),(62,34)]),(6,3,[(49,15),(57,15),(66,19)]),
 (7,3,[(103,27),(97,26),(89,22)]),(7,2,[(106,42),(99,46),(88,39)]),
 (4,2,[(69,64),(63,59),(63,52)]),(4,2,[(85,67),(93,60),(91,51),(96,44)])]
for z,r,pts in links:
    path(z,r,pts)
    path(z,.2,pts,3)

name="canopy_grove"
zones,start,pads=group(2,"spawns"),group(3,"player_spawns"),group(4,"teleporters")
start["objects"].append(obj(1,"player_spawn",74,135,1,name,spawnId=name,label="蜜芽林",order=201,biome=name,pickable=True))
idx=2
protected=[(74,135,1),(73,78,5)]
for x,y,t in GATES:
    paint({0:0,2:2,6:8}[t],disk(x,y,2),6)
    protected.append((x,y,1))
    pads["objects"].append(pad(idx,x+.5,y+.5,t))
    idx+=1
for x,y,u,v,label in SHORTCUTS:
    paint(grid[x,y][0],disk(x,y,2),6)
    paint(4,disk(u,v,2),5)
    protected.extend([(u,v,2),(x,y,1)])
    dest="ring_"+str(idx)
    pads["objects"].append(obj(idx,"teleporter",x+.5,y+.5,0,dest,targetMap=name,targetSpawn=dest,label=label,radius=110,color="#ffecd278"))
    start["objects"].append(obj(idx+1,"player_spawn",u,v,1,dest,spawnId=dest,label=label,biome=name,pickable=False))
    idx+=2
for z,x,y,m,d in BOSSES:
    paint(z,disk(x,y,4),7)
    protected.append((x,y,1))
def near(p):
    x,y=p
    return [(x-1,y),(x+1,y),(x,y-1),(x,y+1)]
def flood(allowed):
    q=[(74,135)]
    seen=set()
    while q:
        p=q.pop()
        if p in allowed and p not in seen:
            seen.add(p)
            q.extend(near(p))
    return seen
walk={p for p,(_,v) in grid.items() if v<8}
seen=flood(walk)
assert all((x,y) in seen for x,y,r in protected),[(x,y) for x,y,r in protected if (x,y) not in seen]
for p in walk-seen:del grid[p]
walk=seen
core=flood({(x,y) for x,y in walk if all((x+i,y+j) in walk for i in range(-1,2) for j in range(-1,2))})
assert all((x,y) in core for x,y,r in protected),[(x,y) for x,y,r in protected if (x,y) not in core]
q=deque(grid)
while q:
    p=q.popleft()
    for a,b in near(p):
        if 0<=a<N and 0<=b<N and (a,b) not in grid:
            grid[a,b]=grid[p][0],rng.choices([8,9,10],[8,3,2])[0]
            q.append((a,b))
floor=[]; solids=[]; detail=[]
for y in range(N):
    for x in range(N):
        z,v=grid[x,y]
        if v==0:v=rng.choices([0,1,2],[11,3,2])[0]
        solid=v>=8
        gid=z*16+v+1
        floor.append(0 if solid else gid)
        solids.append(gid if solid else 0)
        edge=any(p in walk for p in near((x,y)))
        detail.append(16*z+rng.randint(13,16) if 8<=v<=10 and edge and rng.random()<.19 else 0)
roster=json.loads((Path(__file__).parent/'grove_roster.json').read_text(encoding='utf-8-sig'))
pools=[[m for m,s in roster.items() if z+1 in s['areas'] and m not in {b[3] for b in BOSSES}] for z in range(9)]
blocked={(a,b) for x,y,r in protected for a in range(x-r,x+r+1) for b in range(y-r,y+r+1)}
# Trace contiguous habitat patches like the polygons in Garden. Split only
# for islands and holes. The engine expects absolute pixel vertices.
def patches(cells):
    cells=set(cells)
    while cells:
        seed=min(cells)
        part={seed}
        cells.remove(seed)
        stack=[seed]
        while stack:
            for p in near(stack.pop()):
                if p in cells:
                    cells.remove(p)
                    part.add(p)
                    stack.append(p)
        edges={}
        count=0
        for x,y in sorted(part):
            for adj,a,b in [((x,y-1),(x,y),(x+1,y)),((x+1,y),(x+1,y),(x+1,y+1)),
                            ((x,y+1),(x+1,y+1),(x,y+1)),((x-1,y),(x,y+1),(x,y))]:
                if adj not in part:
                    edges[a]=b
                    count+=1
        ring=[]
        p=min(edges)
        while p in edges:
            ring.append(p)
            p=edges.pop(p)
        if len(ring)!=count or p!=ring[0]:
            spans=[max(p[j] for p in part)-min(p[j] for p in part) for j in range(2)]
            j=0 if spans[0]>=spans[1] else 1
            mid=min(p[j] for p in part)+spans[j]//2
            for side in [True,False]:
                yield from patches({p for p in part if (p[j]<=mid)==side})
        else:
            corners=[p for i,p in enumerate(ring) if all(ring[i-1][j]!=ring[(i+1)%len(ring)][j] for j in range(2))]
            assert abs(sum(x*b-y*a for (x,y),(a,b) in zip(corners,corners[1:]+corners[:1])))==2*len(part)
            yield part,corners

bins={}
for x,y in sorted(walk-blocked):
    z=grid[x,y][0]
    bins.setdefault((x//10,y//10,z),set()).add((x,y))
for (col,row,z),cells in bins.items():
    for part,corners in patches(cells):
        x,y=[sum(p[j] for p in part)//len(part) for j in range(2)]
        lv=[5,17,20,33,27,43,55,64,77][z]+max(0,(LAND[z][1]+12-y)//4)
        focus=(col+2*row)%len(pools[z])
        mobs=" ".join(f"{m}:{7 if i==focus else 2}" for i,m in enumerate(pools[z]))
        ratio=[4.1,3.8,3.8,4.2,2.4,3.8,4.3,3.3,2.9][z]
        if z==0 and abs(x-74)<13 and y>=123:ratio=6.2
        if z in (1,3) and x<26:ratio=5.2
        b=obj(idx,"spawn",0,0,0,difficulty=lv,mobs=mobs,density=ratio)
        b.pop("point")
        b['polygon']=[dict(x=a*256,y=b*256) for a,b in corners]
        zones["objects"].append(b)
        idx+=1
for z,x,y,m,d in BOSSES:
    zones["objects"].append(obj(idx,"spawn",x-1,y-1,3,mobs=m,singular=True,difficulty=d))
    idx+=1
layer=dict(name="ground",id=1,type="tilelayer",width=N,height=N,x=0,y=0,visible=True,opacity=1,data=floor)
walls=dict(layer,id=5,name="cliffs",data=solids,properties=props(has_collision=True))
landmarks=dict(layer,id=6,name="landmarks",data=detail)
write(name+".tmj",dict(type="map",orientation="orthogonal",renderorder="right-down",tilewidth=256,tileheight=256,width=N,height=N,infinite=False,nextlayerid=7,nextobjectid=idx,tilesets=[dict(firstgid=1,source="grove_tiles.tsj")],layers=[layer,walls,landmarks,zones,start,pads],properties=props(biome=name,displayName="蜜芽林",backgroundColor="#235E48",world_scale=1.45)))
print(len(walk),len(core),len(zones['objects']),Counter(grid[p][0] for p in walk))
