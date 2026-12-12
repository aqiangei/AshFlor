"""Danfeng Ridge. Shared map and content writer also used by realm5.py."""
import json
import math
import random
from collections import Counter, deque
from pathlib import Path
from xml.etree import ElementTree
from canopy_maps import MAPS, IDS, LINKS, REGIONS, group, obj, pad, props, write
from grove_tiles import mix
from grove_ecology import pair, line, oval, path, dark, LEGS, FEEL, EIGHT, INK

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent


def svg(body, side=100):
    s = f'<svg xmlns="http://www.w3.org/2000/svg" width="{side}" height="{side}" viewBox="0 0 {side} {side}">{body}</svg>'
    ElementTree.fromstring(s)
    return s


def transform(body, x, y, scale, angle=0):
    return f'<g transform="translate({x} {y}) rotate({angle}) scale({scale}) translate(-50 -50)">{body}</g>'


def web(ms, radius, slow):
    return dict(web=dict(intervalMs=ms, lifetimeMs=3500, radiusScale=radius, slowFactor=slow, minRarity='rare'))


class Region:
    def __init__(self, n, width, height, zones, colors, levels, hazards):
        self.n = n
        self.id = IDS[n]
        self.prefix = f'realm{n}_'
        self.w = width
        self.h = height
        self.zones = zones
        self.colors = [c.split() for c in colors]
        self.levels = levels
        self.rng = random.Random(917+n)
        self.grid = {}
        self.bosses = []
        self.icons = {}
        self.petals = {}
        self.mobs = {}
        self.roster = {}
        self.drops = {}
        self.hazards = [(zh, self.prefix+item, value) for zh,item,value in hazards]
        self.legacy = json.loads((ROOT/'data/mobs.json').read_bytes())
        raw = json.loads((HERE/'canopy_petal_names.json').read_bytes())
        self.names = {k:v for k,v in raw.items() if k.startswith(f'bud_{n}_')}
        self.ladder = json.loads((ROOT/'data/mob_drops.json').read_bytes())['ladybug']['drops'][0]['rarityChances']

    def petal(self, key, zh, text, en, c, outline, mark, dmg, hp, ms, **effects):
        item = self.prefix+key
        assert item not in self.names
        icon = path(c, outline, 7) + (line(mark, dark(c), 6) if mark else '')
        self.icons[key] = icon
        self.names[item] = [zh, text]
        self.petals[item] = dict(name=key.replace('_',' ').title(), zh=zh, description=en,
            zhDescription=text, image=svg(icon), color='#'+c, damage=dmg, health=hp,
            cooldown=ms, price=effects.pop('price',24), size=effects.pop('size',1),
            count=effects.pop('count',1), **effects)

    def inhabit(self, key, areas, hint, loot, elite=False):
        source = self.mobs.get(key) or self.legacy[key]
        role = 'boss' if key == f'canopy_{self.n}_4' else ('elite' if elite else 'normal')
        chances = {}
        drops = []
        for entry in loot.split():
            name,pct = entry.split(':')
            item = f'bud_{self.n}_{name}' if name.isnumeric() else self.prefix+name
            chance = int(pct)
            assert item in self.names and item not in chances and 0 < chance <= 100, item
            chances[item] = chance
            tiers = [[[r,round(w*chance/100,8)] for r,w in row] for row in self.ladder]
            assert all(abs(sum(w for _,w in row)-chance) < .00001 for row in tiers)
            drops.append(dict(type='petal', itemType=item, rarity='common', probability=1,
                minQuantity=1, maxQuantity=1, rollGroup=0, rarityChances=tiers))
        assert 3 <= len(drops) <= 5
        self.drops[key] = dict(referenceMob=source['name'],autoEggDrops=False,drops=drops)
        self.roster[key] = dict(zh=source['zh'], role=role, areas=areas, hint=hint, drops=chances)

    def mob(self, slug, zh, areas, color, body, hp, dmg, size, wander, speed, reach, ai, hint, loot, elite=False, **features):
        key = self.prefix+slug
        assert key not in self.mobs and key not in self.names
        reward = 2.8 if elite else min(1.5,.35+hp/155)
        xp = {t:max(1,int(n*reward)) for t,n in self.legacy['ladybug']['xp'].items()}
        self.mobs[key] = dict(name=slug.replace('_',' ').title(), zh=zh, image=svg(body),
            health=hp, damage=dmg, size=size, speed=wander, chase_speed=speed,
            range=reach, cooldown=2000, ai_type=ai, color='#'+color, xp=xp, noEggDrop=True, **features)
        self.inhabit(key,areas,hint,loot,elite)

    def disk(self, z, x, y, a, b=None, t=0):
        b = b or a
        for j in range(max(0,int(y-b)),min(self.h,int(y+b)+1)):
            for i in range(max(0,int(x-a)),min(self.w,int(x+a)+1)):
                if ((i-x)/a)**2+((j-y)/b)**2 <= 1.00001:
                    self.grid[i,j] = z,t

    def trail(self, z, radius, points, t=0):
        for (x,y),(u,v) in zip(points,points[1:]):
            steps = max(1,math.ceil(math.hypot(x-u,y-v)*1.4))
            for step in range(steps+1):
                self.disk(z,round(x+(u-x)*step/steps),round(y+(v-y)*step/steps),radius,t=t)

    def arc(self,z,x,y,a,b,r,start=0,end=360,t=0):
        self.trail(z,r,[(x+a*math.cos(math.radians(i)),y+b*math.sin(math.radians(i))) for i in range(start,end+1,3)],t)

    def road(self,z,r,*pts):
        self.trail(z,r,pts)
        self.trail(z,.3,pts,3)

    def tiles(self, crests, marks):
        tiles = []
        for z,palette in enumerate(self.colors):
            floor,stone,bright,trim,road = palette
            for t in range(16):
                file = self.prefix+f'{z}_{t}.svg'
                rng = random.Random(791*self.n+z*16+t)
                def fill(c):
                    return f'<path fill="#{c}" d="M0 0H256V256H0Z"/>'
                def dot(x,y,r,c):
                    return f'<circle cx="{x}" cy="{y}" r="{r}" fill="#{c}"/>'
                body = ''
                if t <= 7:
                    bg = (floor if t<3 or t==7 else road if t==3 else marks[t-4][0])
                    body = fill(bg)
                    for i in range(13):
                        body += dot(rng.randrange(7,249),rng.randrange(7,249),rng.randrange(2,6),mix(bg,stone if i%2 else trim,.17))
                    if t<=3:
                        for i in range([1,3,2,3][t]):
                            x,y = rng.randrange(28,228),rng.randrange(28,228)
                            d = ('M11 70Q29 7 90 29Q74 73 11 70Z' if self.n==3 else 'M9 51L35 15L82 24L71 78L33 84Z')
                            body += transform(path(mix(bg,bright,.20),d,3),x,y,rng.choice([.22,.33,.46]),rng.randrange(360))
                    elif t==7:
                        body += transform(self.icons[crests[z]],128,128,1.18)
                    else:
                        for dx,dy,a in [(52,73,11),(154,107,-20),(91,195,28),(210,212,0)]:
                            body += transform(marks[t-4][1],dx,dy,.87,a)
                elif t<=11:
                    body = fill(stone)
                    for x,y,s in [(33,36,1.4),(178,72,1.86),(84,177,1.92),(219,205,1.4)]:
                        c = mix(stone,floor,rng.uniform(.17,.34))
                        d = ('M7 37Q10 17 31 24Q52 4 69 22Q94 24 84 53Q91 77 63 78Q42 97 28 79Q4 78 7 37Z'
                             if self.n==3 and z not in (2,5,6) else 'M9 52L26 17L63 9L90 40L73 81L32 91Z')
                        body += transform(path(c,d,3)+line('M22 52L37 34L58 29',mix(c,stone,.55),4),x+rng.randint(-10,10),y,s,rng.randrange(360))
                    for i in range(7):
                        body += dot(rng.randrange(8,248),rng.randrange(8,248),rng.randrange(3,8),mix(stone,bright,.25))
                else:
                    icon = self.icons[crests[z]]
                    if t==12: body = transform(icon,126,126,2.22,-16)
                    elif t==13: body = transform(icon,87,146,1.7,9)+transform(icon,176,86,1.33,27)
                    elif t==14: body = transform(icon,135,125,2.42,12)
                    else: body = transform(icon,65,74,1.1,-25)+transform(icon,168,115,1.56,14)+transform(icon,90,194,.99,-20)
                (MAPS/'tiles'/file).write_bytes(svg(body,256).encode('ascii'))
                tile = dict(id=z*16+t,image='tiles/'+file,imagewidth=256,imageheight=256,properties=props(covers_everything=t<12))
                if 8<=t<=11:
                    tile['objectgroup'] = group(1,'collision')
                    tile['objectgroup']['objects'].append(obj(1,'',0,0,1))
                tiles.append(tile)
        write(self.id+'.tsj',dict(type='tileset',name=self.id,tilewidth=256,tileheight=256,tilecount=len(tiles),columns=0,tiles=tiles))

    def finish(self, spawn, gates, shortcuts, bosses):
        grid = self.grid
        assert set(t for x,y,t in gates)==set(LINKS[self.n].values())
        assert len(shortcuts)==3 and len(bosses)==5
        assert len(self.names)>=21 and len(self.roster)>=22
        assert set(self.names)==set().union(*(set(v['drops']) for v in self.roster.values()))
        for z,(_,x,y,_,_,mob,_) in enumerate(self.zones):
            assert z+1 in self.roster[mob]['areas']
        title = REGIONS[self.n-1][1]
        zones,starts,pads = group(4,'spawns'),group(5,'player_spawns'),group(6,'teleporters')
        sx,sy = spawn
        starts['objects'].append(obj(1,'player_spawn',sx,sy,1,self.id,spawnId=self.id,order=200+self.n,label=title,biome=self.id,pickable=True))
        idx = 2
        safe = [(sx,sy,1)]
        for x,y,t in gates:
            self.disk(grid[x,y][0],x,y,2)
            grid[x,y] = grid[x,y][0],7
            pads['objects'].append(pad(idx,x+.5,y+.5,t))
            safe.append((x,y,1))
            idx+=1
        for x,y,u,v,title2 in shortcuts:
            station = self.prefix+'station_'+str(idx)
            pads['objects'].append(obj(idx,'teleporter',x+.5,y+.5,0,station,targetMap=self.id,targetSpawn=station,label=title2,radius=110,color='#fffcce78'))
            starts['objects'].append(obj(idx+1,'player_spawn',u,v,1,station,spawnId=station,label=title2,biome=self.id,pickable=False))
            for a,b in [(x,y),(u,v)]:
                self.disk(grid[a,b][0],a,b,2)
                grid[a,b] = grid[a,b][0],7
                safe.append((a,b,1))
            idx+=2
        for z,x,y,key,level in bosses:
            assert self.roster[key]['role'] in ('elite','boss')
            self.disk(z,x,y,5)
            grid[x,y] = z,7
            safe.append((x,y,1))
        def near(x,y):
            return ((x-1,y),(x+1,y),(x,y-1),(x,y+1))
        def flood(pts):
            queue = [spawn]
            visited = set()
            while queue:
                pt = queue.pop()
                if pt in visited or pt not in pts:continue
                visited.add(pt)
                queue.extend(near(*pt))
            return visited
        ground = {p for p,(z,t) in grid.items() if t<8}
        walk = flood(ground)
        for p in ground-walk:del grid[p]
        core = flood({(x,y) for x,y in walk if all((x+i,y+j) in walk for i in (-1,0,1) for j in (-1,0,1))})
        targets = [(x,y) for x,y,r in safe]+[(x,y) for _,x,y,*_ in self.zones]
        assert all(p in core for p in targets),[p for p in targets if p not in core]
        assert all(grid[x,y][0]==z for z,(_,x,y,*_) in enumerate(self.zones))
        assert all(0<x<self.w-1 and 0<y<self.h-1 for x,y in walk)
        queue = deque(grid)
        while queue:
            p = queue.popleft()
            for a,b in near(*p):
                if 0<=a<self.w and 0<=b<self.h and (a,b) not in grid:
                    grid[a,b] = grid[p][0],self.rng.choice([8,8,8,9,10,11])
                    queue.append((a,b))
        base,cliffs,signs = [],[],[]
        for y in range(self.h):
            for x in range(self.w):
                z,t = grid[x,y]
                if t==0:t = self.rng.choice([0,0,0,0,1,2])
                base.append(16*z+t+1 if t<8 else 0)
                cliffs.append(16*z+t+1 if t>=8 else 0)
                marker = t>=8 and any(p in walk for p in near(x,y)) and self.rng.random()<.16
                signs.append(16*z+self.rng.randint(13,16) if marker else 0)
        protected = {(x+i,y+j) for x,y,r in safe for i in range(-r,r+1) for j in range(-r,r+1)}
        pools = [[k for k,v in self.roster.items() if v['role']=='normal' and z+1 in v['areas']] for z in range(len(self.zones))]
        assert all(len(p)>=2 for p in pools)
        def contours(points):
            # Cancel shared tile edges. Split rooms with holes or pinched
            # corners so every returned band has a single simple outline.
            pending = set(points)
            while pending:
                seed = min(pending)
                pending.remove(seed)
                part = {seed}
                stack = [seed]
                while stack:
                    for p in near(*stack.pop()):
                        if p in pending:
                            pending.remove(p)
                            part.add(p)
                            stack.append(p)
                edges = set()
                for x,y in part:
                    ring = [(x,y),(x+1,y),(x+1,y+1),(x,y+1),(x,y)]
                    for a,b in zip(ring,ring[1:]):
                        if (b,a) in edges:edges.remove((b,a))
                        else:edges.add((a,b))
                links = dict(edges)
                outline = []
                vertex = min(links)
                while vertex in links:
                    outline.append(vertex)
                    vertex = links.pop(vertex)
                if len(outline)!=len(edges) or vertex!=outline[0]:
                    sizes = [max(p[k] for p in part)-min(p[k] for p in part) for k in (0,1)]
                    axis = int(sizes[1]>sizes[0])
                    mid = min(p[axis] for p in part)+sizes[axis]//2
                    left = {p for p in part if p[axis]<=mid}
                    yield from contours(left)
                    yield from contours(part-left)
                    continue
                corners = [p for i,p in enumerate(outline) if all(outline[i-1][j]!=outline[(i+1)%len(outline)][j] for j in (0,1))]
                assert sum(x*v-y*u for (x,y),(u,v) in zip(corners,corners[1:]+corners[:1]))==2*len(part)
                yield part,corners

        bins = {}
        for x,y in sorted(walk-protected):
            z = grid[x,y][0]
            bins.setdefault((x//14,y//14,z),set()).add((x,y))
        for (col,row,z),points in bins.items():
            roster = pools[z]
            focus = (col+row*2)%len(roster)
            weights = ' '.join(f'{k}:{6 if i==focus else 3}' for i,k in enumerate(roster))
            for part,corners in contours(points):
                density = 5.8 if min(math.hypot(x-sx,y-sy) for x,y in part)<10 else 3.8
                b = obj(idx,'spawn',0,0,0,difficulty=self.levels[z]+self.rng.randint(0,4),mobs=weights,density=density)
                del b['point']
                b['polygon'] = [dict(x=x*256,y=y*256) for x,y in corners]
                zones['objects'].append(b)
                idx+=1
        for z,x,y,key,level in bosses:
            zones['objects'].append(obj(idx,'spawn',x-1,y-1,3,mobs=key,singular=True,difficulty=level))
            idx+=1
        ground = dict(name='ground',id=1,type='tilelayer',width=self.w,height=self.h,x=0,y=0,visible=True,opacity=1,data=base)
        walls = dict(ground,id=2,name='cliffs',properties=props(has_collision=True),data=cliffs)
        marks = dict(ground,id=3,name='landmarks',data=signs)
        write(self.id+'.tmj',dict(type='map',orientation='orthogonal',renderorder='right-down',tilewidth=256,tileheight=256,width=self.w,height=self.h,infinite=False,nextlayerid=7,nextobjectid=idx,tilesets=[dict(firstgid=1,source=self.id+'.tsj')],layers=[ground,walls,marks,zones,starts,pads],properties=props(biome=self.id,displayName=title,backgroundColor='#'+self.colors[0][1],world_scale=1.45)))
        output = dict(mobs=self.mobs,petals=self.petals,drops=self.drops,roster=self.roster,names=self.names,zones=self.zones,hazards=self.hazards)
        (HERE/f'realm{self.n}.json').write_bytes((json.dumps(output,ensure_ascii=False,separators=(',',':'))+'\n').encode())
        print(self.id,len(walk),'walkable',len(core),'wide',len(zones['objects']),'bands',len(self.roster),'species',len(self.names),'petals',Counter(t for z,t in grid.values() if 4<=t<=6))



def bug(c, icon, variant, size=.42):
    """Layer the shell and habitat mark over an arthropod silhouette."""
    wing = pair(path(c,'M59 49Q21 51 11 23Q17 1 43 12Q68 12 67 44Z'))
    fang = pair(path('e7b873','M65 41L77 13L96 16L84 24L92 33L78 47Z'))
    fin = pair(path(c,'M41 43L21 14L58 25L70 42Z'))
    shape = {
        'mite': EIGHT+oval(INK,73,50,14)+oval(c,41,50,30),
        'moth': FEEL+wing+oval(dark(c),53,50,32,11),
        'weevil': LEGS+line('M57 50H94',INK,8)+oval(INK,65,50,18)+oval(c,36,50,29,32),
        'wasp': FEEL+path(c,'M5 50L26 29H67L88 50L67 71H26Z')+pair(path('f1deb5','M61 46Q64 7 15 7Q15 36 61 46Z')),
        'snail': FEEL+oval('778f6a',49,50,43,19)+oval(c,42,50,34),
        'beetle': LEGS+fang+oval(INK,65,50,18)+oval(c,37,50,30,32)+line('M9 50H67',dark(c),5),
        'beast': fin+fang+path(c,'M4 50L17 43L9 22L36 26L52 9L60 26L76 25L86 50L76 75L60 74L52 91L36 74L9 78L17 57Z'),
        'hawk': pair(path(c,'M17 50L8 29L34 37L14 9L48 18L73 43L92 50Z'))+oval('694852',53,50,30,11),
        'tick': EIGHT+fang+oval(INK,70,50,15)+path(c,'M10 50L21 20L54 14L70 50L54 86L21 80Z'),
        'jelly': pair(line('M58 42Q34 10 12 27M55 48Q27 33 9 45',dark(c),6))+path(c,'M48 17Q94 12 91 50Q94 88 48 83Q31 50 48 17Z'),
        'clam': pair(path(c,'M18 50Q0 32 31 22Q42 4 59 20Q85 20 83 50Z'))+oval(dark(c),66,50,11),
        'ant': LEGS+FEEL+oval(c,25,50,19,24)+oval(dark(c),50,50,13)+oval(c,72,50,16,19),
        'fish': fin+path(c,'M9 25L28 39Q67 16 93 50Q67 84 28 61L9 75L15 50Z')+oval(INK,75,46,4,w=2),
        'fly': FEEL+pair(oval('b2dad1',38,28,22,17))+oval(c,52,50,33,16)+oval(INK,79,50,11),
        'crab': LEGS+fang+path(c,'M10 50L23 19H57L75 50L57 81H23Z'),
        'slug': FEEL+path(c,'M8 50Q22 40 31 40Q69 8 86 50Q69 92 31 60Q22 60 8 50Z'),
        'spike': path(c,'M5 50L22 36L18 14L41 21L50 5L59 21L82 14L78 36L95 50L78 64L82 86L59 79L50 95L41 79L18 86L22 64Z'),
        'idol': path(c,'M8 44L28 14L54 9L82 24L92 65L68 89L19 78Z')+line('M28 16L35 36L17 71M81 26L68 44L89 62',dark(c),5),
        'grub': FEEL+pair(path(c,'M9 50Q11 28 36 35Q55 10 76 34L86 50Z'))+line('M25 36Q14 48 26 64M39 30Q29 51 39 70',dark(c),4),
    }[variant]
    return shape + transform(icon, 65 if variant=='jelly' else 43, 50, size,90)


def ridge():
    zones = [
        ['红叶驿',21,112,'双坡起点','沿碎石上西坡，或跟着枫叶向东进果林。','canopy_3_1','枫叶路标'],
        ['栗壳梯田',59,108,'梯田缺口','绕过长堤两端，上层的采栗虫会从缺口冲下。','realm3_nut_weevil','刺壳栗子'],
        ['糖瀑谷',109,113,'糖浆捷径','踏过糖瀑直取蜂后，也能沿外侧干路绕行。','realm3_syrup_wasp','橙色糖壶'],
        ['朱砂汤泉',133,79,'回环温泉','泉眼之间有干燥踏石，先清除会爆裂的泡虫。','realm3_bubble_bug','白纹泉石'],
        ['铜鼓隘',91,66,'内外双隘','外门换边绕甲兵，内门留给有破甲能力的花朵。','canopy_3_3','铜面战鼓'],
        ['鸣风栈道',22,62,'横风岔道','背风石后可以躲开追击，穿过风口能直抵北坡。','realm3_kite_moth','燕尾风筝'],
        ['炭窑遗址',68,16,'炉门缺口','沿窑壁找开口，贴墙避开中央的炭灰。','realm3_cinder_beetle','黑炭火盆'],
        ['枫王绝顶',121,23,'三道山脊','沿两翼清空守卫，给甲王的闪烁留出退路。','canopy_3_4','金色枫冠']]
    r = Region(3,154,136,zones,[
        'c57b4d 784334 d95032 f6c373 d59963','a9994c 5b5330 b66c34 f2d58c c4aa66',
        'd19a42 864622 ffbd42 f8df95 e7b263','87aa99 385c5d ead6b6 cde9d1 a7bfa6',
        '94715a 4d4140 e49255 f4c77c b19070','7c9d83 3d5252 ef7b4c f1db9e a2b195',
        '99615b 4e3439 ed7854 f4af72 b1745c','b44f42 5d3038 f2aa36 f8d581 cf7652'],
        [34,41,48,54,60,64,71,79],[('焦糖滩','pitcher',52),('横风带','kite',72),('热炭灰','brazier',61)])
    p = r.petal
    p('samara','枫旋翼','双翼各自装填，加快花环转速。','Twin spinning seeds reload separately.','e77244','M10 76Q4 23 87 13Q82 58 60 56Q46 95 10 76Z','M13 73L63 35M31 60L37 35',6,7,1350,count=2,independentHealth=True,playerModifiers={'rotationSpeed':1.055})
    p('leaf','丹叶','命中点燃敌人并短暂减速。','Scorches and briefly slows on contact.','e15236','M45 89L48 72L9 60L21 52L8 26L36 37L50 7L64 37L93 26L80 52L91 60L54 72L53 91Z','M50 69V31M50 60L30 48M50 60L71 48',9,9,1800,burnPerSecond=6,burnMillis=1850,slowFactor=.85,slowDuration=470)
    p('chestnut','山栗','厚壳吸收伤害，碰撞时弹开目标。','Armoured nut pushes foes away.','b66c3c','M50 8L58 21Q90 34 89 64Q84 93 50 90Q17 94 11 63Q10 34 43 21Z','M14 65Q50 51 86 65M42 24L35 45',12,27,3650,petalArmor=1.6,knockback=17)
    p('burr','栗刺','三根刺聚成一束，刺穿护甲。','Three clustered armour piercing needles.','b8c556','M8 75L10 41L28 47L29 13L49 35L72 9L70 43L92 32L80 74Q45 99 8 75Z','M29 64L46 71L62 60',4.5,5,2210,count=3,clumped=True,clumpSpacing=1.13,armorPiercing=True,size=.66)
    p('pitcher','糖壶','免疫焦糖滩减速。蓄力后回身补血。','Ignores caramel and returns to heal.','f4a737','M30 12H69V29Q90 43 83 77L70 89H28L15 71Q8 47 31 29Z','M32 32H67M17 54Q30 48 48 56T83 54M40 69H60',6,10,2240,burstHeal=7,burstHealChargeMs=850)
    p('toffee','糖片','命中使敌人减速，同时吸取生命。','Sticky candy slows and steals life.','eca650','M8 22L32 35Q49 18 68 35L92 22V78L68 65Q52 82 32 65L8 78Z','M30 39V62M70 39V62M56 35L44 65',11,9,1770,lifesteal=.13,slowFactor=.65,slowDuration=740)
    p('spring','泉石','持续修复花瓣并补充法力。','Repairs petals and restores mana.','9bd0bb','M10 72Q16 40 36 48L44 41L72 46L90 72L73 86H25Z M32 32Q20 25 34 11L34 20Q43 27 32 32Z M61 32Q49 26 61 10L64 20Q72 28 61 32Z','M28 64Q53 53 72 67',7,18,2900,passivePetalHeal=1.3,passiveMana=1.1)
    p('bubble','沸珠','两枚沸珠分开装填，受伤时蓄力补盾。','Two bubbles charge a shield.','99d8d5','M12 58A30 30 0 1 0 72 58A30 30 0 1 0 12 58Z M58 25A15 15 0 1 0 88 25A15 15 0 1 0 58 25Z','M22 61Q34 52 45 62T63 62',4,6,2240,count=2,size=.74,independentHealth=True,burstShield=7,burstHealChargeMs=1300)
    p('drum','铜鼓','扩大攻击范围，以沉重鼓面击退敌人。','Extends reach and repels enemies.','d98b50','M10 34Q52 4 90 34V69Q54 97 10 69Z','M11 35Q49 61 89 35M14 65L29 50L50 76L70 50L86 65',16,24,3400,knockback=28,playerModifiers={'attackRange':17})
    p('rivet','铆钉','三枚铆钉轮流削甲，独立装填。','Three rivets strip armour separately.','e6ac74','M10 29L32 10H67L90 30V49H62V87L38 80V49H10Z','M15 46H84M39 63L58 56',5,7,2320,armorReduction=1.1,count=3,independentHealth=True,size=.71)
    p('kite','燕鸢','免疫横风带减速。提升移速，扩大拾取距离。','Ignores crosswinds and increases pickup radius and speed.','e58452','M9 32L50 7L91 32L54 72L64 91L47 83L35 92L43 72Z','M50 11V68M14 33H86',6,8,1950,playerModifiers={'speed':1.038,'magnetism':60})
    p('gale','风剪','双刃将敌人牵近，略微增加攻击距离。','Twin blades draw enemies within reach.','b7d8cb','M11 21Q30 46 74 25L53 46L92 45Q59 93 14 73Q46 64 11 21Z','M28 64L52 56',8,9,2130,count=2,clumped=True,knockback=-17,playerModifiers={'attackRange':13})
    p('brazier','炭盆','免疫热炭灰减速。碰撞持续灼烧目标。','Ignores hot ash and sets foes alight.','ed774c','M12 51H24Q14 32 36 20L38 37Q59 24 52 7Q83 22 75 51H89L72 87H29Z','M22 54H76M29 70H71',10,15,2400,burnPerSecond=11,burnMillis=2700)
    p('slag','炉渣','击碎护甲并阻止敌人治疗。','Strips armour and prevents healing.','97717a','M12 41L35 12L75 23L89 62L55 90L15 74Z','M38 15L45 43L73 26M45 43L37 67L54 89M37 67L14 72',15,17,2270,armorReduction=2.2,noHealDuration=2400)
    p('coal','火绒','两簇火星快速重生，附带灼烧。','Twin sparks burn and reload quickly.','fb9041','M18 63Q29 44 27 26L43 42Q58 28 51 9Q83 26 82 62Q71 91 50 90Q26 93 18 63Z','M38 78Q29 62 52 51Q75 71 57 83',5,4,960,count=2,size=.72,independentHealth=True,burnMillis=1000,burnPerSecond=6)
    p('crest','金枫冠','提高生命上限并持续修复花瓣。','Increases maximum health and repairs petals.','efae41','M9 24L33 43L50 11L68 43L91 24L79 82H21Z','M21 65H79M49 38V53',12,24,3750,passivePetalHeal=1.5,playerModifiers={'maxHealth':1.12})
    p('antler','双角','双角聚击，穿透护甲并吸血。','Twin antlers pierce armour and drain life.','f1ce8c','M42 90L40 61L15 48L9 13L26 31L39 19L31 42L51 52L71 42L63 19L77 31L91 13L85 48L60 61L58 90Z','',11,13,2630,count=2,clumped=True,armorPiercing=True,lifesteal=.11)
    p('pendant','山神佩','增加法力上限，蓄满后回身补充法力。','Raises mana capacity and returns with mana.','d9b258','M50 8L82 40L62 65L72 88H28L38 65L17 40Z','M50 28L62 40L50 54L37 40ZM40 65H60',9,16,2100,baseMaxMana=27,burstMana=19,burstManaChargeMs=1080)
    r.inhabit('canopy_3_1',[1,2],'赤枫螨性情温顺，沿落叶找它。','1:34 samara:18 leaf:11')
    r.inhabit('canopy_3_2',[1,5,6],'攻击后会侧向移位，留出回旋余地。','2:33 gale:10 kite:13')
    r.inhabit('canopy_3_3',[4,5,7],'贴近后会紧追，穿过隘口拉开距离。','3:33 rivet:14 drum:9 slag:6')
    r.inhabit('canopy_3_4',[8],'甲王会闪烁，预留退路，先清理小型守卫。','4:100 crest:64 antler:61 pendant:45 3:27')
    def m(key,zh,z,c,shape,mark,h,d,s,w,v,a,ai,hint,loot,**kw):
        r.mob(key,zh,z,c,bug(c,r.icons[mark],shape),h,d,s,w,v,a,ai,hint,loot,**kw)
    m('leaf_hopper','枫芽飞虱',[1,2],'c84932','fly','samara',49,12,.8,.26,.73,224,'neutral','惹怒后快速逼近，保持花环展开。','samara:32 leaf:19 1:9',bee_ai='always')
    m('twig_larva','折叶尺蠖',[1,6],'a0b656','grub','leaf',70,10,.94,.14,.4,165,'passive','不主动靠近，沿驿道搜寻。','leaf:31 2:15 samara:12',armor=1)
    m('nut_weevil','采栗象甲',[2],'926038','weevil','chestnut',92,16,1,.19,.83,295,'hostile','栗壳较厚，带上破甲花瓣。','chestnut:33 burr:19 rivet:7',armor=3,gardn_ai=True)
    m('nut_pod','炸栗球',[2,3],'97a646','spike','chestnut',56,18,.9,.12,.6,238,'neutral','击破后栗刺炸开，拉远距离。','burr:35 chestnut:14 pitcher:9',deathBlastRadius=115,deathBlastDamage=14)
    m('terrace_crab','梯田横行将',[2],'bd6336','crab','burr',385,24,1.62,.13,.75,440,'hostile','厚壳横移，尝试沿田埂追击侧面。','chestnut:61 burr:58 pitcher:33 2:21',elite=True,armor=4,crab_ai=True,massMultiplier=2)
    m('syrup_wasp','糖水蜂',[3,4],'ce8232','wasp','pitcher',76,17,.97,.22,.91,340,'hostile','飞行速度快，避免在焦糖滩上交战。','pitcher:31 toffee:21 leaf:10',bee_ai='always')
    m('caramel_slug','糖衣蛞蝓',[3],'d68d45','slug','toffee',105,14,1.11,.09,.28,170,'neutral','身后会留下黏液，别沿直线追。','toffee:36 pitcher:17 bubble:7',**web(10800,1.13,.67))
    m('royal_wasp','糖瀑蜂后',[3],'ee9a3d','moth','crest',425,25,1.72,.19,.91,520,'hostile','带毒飞行，遇到糖滩请横向脱离。','toffee:63 pitcher:60 pendant:19 bubble:24 1:27',elite=True,bee_ai='always',poison=.005,poisonDuration=2350)
    m('bubble_bug','汤泉泡虫',[4],'72beb9','clam','bubble',61,17,.92,.18,.68,210,'neutral','泡壳破裂会伤害附近目标，伸长攻击范围。','bubble:31 spring:17 toffee:9',deathBlastDamage=17,deathBlastRadius=126)
    m('spa_snail','泉纹蜗牛',[4,5],'6f9986','snail','spring',142,15,1.12,.08,.29,150,'passive','缓慢游走在石滩，护甲较厚。','spring:32 bubble:15 rivet:9',armor=5,massMultiplier=3)
    m('rivet_ant','铆背蚁',[5,7],'b96443','ant','rivet',91,19,.91,.24,.95,320,'hostile','高速追击，利用隘口分散蚁群。','rivet:34 drum:12 3:11',gardn_ai=True)
    m('drummer','铜鼓卫',[5],'bc805d','beetle','drum',155,22,1.28,.1,.61,315,'neutral','推开近处目标，留足攻击距离。','drum:33 rivet:17 slag:10',gravityForce=-100,gravityRadius=225,armor=2)
    m('kite_moth','剪尾风蛾',[6],'b0c9ad','moth','kite',74,18,.93,.21,.77,270,'neutral','会闪避攻击，多段花瓣更可靠。','kite:33 gale:17 samara:11',evasion=.18,bee_ai='idle')
    m('gale_tick','风镰螨',[6,8],'608b75','tick','gale',85,20,1,.22,.94,360,'hostile','闪烁后贴身，绕到岩柱后。','gale:35 kite:14 coal:6',blinkMillis=5200,gardn_ai=True)
    m('gust_roc','逆风隼',[6],'8ca48c','hawk','gale',455,27,1.73,.28,1.03,480,'hostile','会将附近目标推向横风带，在栈道内侧迎战。','gale:65 kite:51 brazier:26 2:24 pendant:13',elite=True,gravityForce=-158,gravityRadius=272,bee_ai='always')
    m('cinder_beetle','烬甲虫',[7,8],'a84b32','beetle','coal',129,21,1.1,.17,.81,310,'hostile','护甲耐打，击破后会爆炸。','coal:30 brazier:19 slag:14',armor=2,deathBlastRadius=131,deathBlastDamage=20)
    m('soot_louse','烟煤虱',[7],'74606a','mite','brazier',76,17,.82,.21,.92,340,'hostile','煤烟带毒，迅速击杀。','brazier:31 coal:22 slag:9',poison=.004,poisonDuration=3400)
    m('kiln_idol','窑火石像',[7],'674754','idol','brazier',575,30,1.82,.05,.39,475,'hostile','缓慢牵引目标，绕着窑壁边退边打。','slag:64 brazier:57 coal:44 antler:18 drum:24',elite=True,armor=5,gravityForce=152,gravityRadius=290,massMultiplier=5)
    m('maple_hart','枫角兜虫',[8],'a63d36','beast','antler',168,24,1.23,.16,.8,363,'hostile','沉重且不易推开，用穿甲花瓣对付。','antler:24 crest:11 3:20',gardn_ai=True,massMultiplier=3,armor=4)
    m('amulet_moth','护山灯蛾',[8,5],'d89145','fly','pendant',92,19,1,.23,.72,216,'passive','在铜鼓和峰顶附近巡游，追赶时注意周围。','pendant:26 crest:7 gale:11',emissive=True,light_radius=145,bee_ai='idle')
    # Warm-up loop around the station and two switchbacks to the high country.
    d,t,a,road = r.disk,r.trail,r.arc,r.road
    d(0,22,112,19,17)
    d(0,39,113,10,9)
    t(0,2,[(10,112),(18,105),(22,105)],8)
    d(0,29,119,4,2,9)
    road(0,3,(9,121),(20,119),(29,109),(43,115))
    # Long parallel terraces with deliberately offset breaks.
    d(1,61,108,22,21)
    for yy in [94,105,117]:
        d(1,57,yy,20,6)
    for yy,left,right in [(101,43,61),(113,56,80),(123,46,58)]:
        t(1,1,[(left,yy),(right,yy-2)],8)
    road(1,2,(44,117),(51,111),(57,108),(69,98),(77,97))
    # Two opposed falls, crossed by a dry central island.
    d(2,107,111,27,20)
    d(2,129,110,16,14)
    d(2,101,97,11,9)
    t(2,4,[(94,98),(98,108),(91,117),(103,124)],4)
    t(2,3,[(113,127),(119,116),(117,104),(129,103)],4)
    for x,y in [(95,106),(97,121),(116,113),(125,106),(132,117)]:d(2,x,y,3,2,8)
    road(2,3,(75,119),(87,123),(100,127),(110,123),(116,120),(130,121))
    # Three hot spring basins. Their centres are impassable.
    d(3,132,78,17,22)
    d(3,122,69,15,12)
    for x,y,rx,ry in [(123,68,6,4),(140,75,4,6),(127,89,6,4)]:
        d(3,x,y,rx,ry,11)
        a(3,x,y,rx+2,ry+2,1,t=3)
    road(3,3,(106,105),(110,93),(118,84),(133,79))
    road(3,2,(136,100),(142,92),(142,85))
    # The copper pass is split into an inner gate and a longer outside road.
    d(4,89,66,23,19)
    a(4,90,66,15,12,1,18,156,8)
    a(4,90,66,15,12,1,196,342,9)
    t(4,1,[(84,61),(82,68),(86,73)],10)
    road(4,3,(64,92),(72,81),(77,73),(76,64),(92,66),(114,67))
    road(4,2,(95,94),(92,84),(98,79),(102,68))
    # Western ridge, winding sheltered road vs transverse direct route.
    a(5,23,63,15,24,5)
    d(5,23,64,10,18)
    t(5,3,[(8,64),(22,60),(36,63),(46,61),(55,66)],5)
    t(5,2,[(22,80),(21,70),(33,65)],5)
    road(5,3,(14,101),(14,90),(20,83))
    road(5,3,(44,99),(42,83),(34,78))
    road(5,3,(37,75),(48,69),(58,70),(71,68))
    road(5,3,(35,50),(45,48),(56,54),(71,55))
    t(5,3,[(55,66),(62,60),(68,55)],5)
    # Kilns are broken rings with dry side entrances.
    d(6,60,28,27,22)
    d(6,37,25,12,11)
    for x,y,start in [(51,22,50),(71,33,205)]:
        d(6,x,y,8,8,6)
        a(6,x,y,10,10,1,start,start+130,8)
        a(6,x,y,10,10,1,start+176,start+305,10)
        d(6,x,y,3,3,11)
    road(6,3,(16,43),(18,31),(32,26),(41,26))
    road(6,3,(75,56),(76,46),(81,39),(81,28))
    road(6,2,(40,51),(42,42),(54,32))
    # Three climbing routes converge on the summit.
    d(7,122,24,26,19)
    d(7,102,22,11,12)
    road(7,3,(81,21),(90,17),(106,18),(113,23),(133,22))
    road(7,3,(96,52),(99,42),(113,36),(118,25))
    road(7,3,(131,61),(135,48),(130,40),(139,34),(135,22))
    t(7,2,[(134,54),(125,50),(112,50),(103,41)],5)
    for x,y in [(105,23),(118,32),(136,17),(128,30)]:d(7,x,y,3,3,8)
    d(7,107,15,3,4,6)
    r.finish((21,115),[(9,121,2),(147,81,4),(141,25,6)],
        [(100,98,45,116,'栗田南口'),(30,42,15,94,'枫驿北坡'),(103,16,75,65,'铜鼓西门')],
        [(1,69,96,'realm3_terrace_crab',49),(2,129,111,'realm3_royal_wasp',57),
         (5,19,51,'realm3_gust_roc',74),(6,48,34,'realm3_kiln_idol',83),(7,123,19,'canopy_3_4',91)])
    r.tiles(['leaf','chestnut','pitcher','spring','drum','kite','brazier','crest'],[
        ('c27032',path('ec9e41','M14 36Q31 9 46 29T83 46Q91 71 68 74L20 65Z')+line('M22 43L56 55','cc7033')),
        ('527d78',line('M7 32H53Q83 32 70 17M16 50H90M8 69H54Q81 64 72 85','aed6c7',7)),
        ('733f3b',path('ec7744','M6 55L24 35L51 50L83 18L71 61L45 72L18 71Z')+line('M18 78L55 80','b95d46'))])


if __name__=='__main__':
    ridge()
