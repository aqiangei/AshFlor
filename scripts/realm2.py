"""Mirror Fen. Also supplies shared authoring helpers for the reef."""
from collections import Counter,deque
from pathlib import Path
from random import Random
from math import ceil,hypot,sin,cos,pi
from xml.etree.ElementTree import fromstring
import json
from canopy_maps import MAPS,IDS,LINKS,REGIONS,group,obj,pad,props,write
from grove_ecology import oval as o,path as p,line as l,pair as twin,dark,INK,PEARL,LEGS,FEEL

HERE=Path(__file__).resolve().parent
def load(path):
    return json.loads(path.read_bytes())
def svg(d,n=100):
    doc=f'<svg xmlns="http://www.w3.org/2000/svg" width="{n}" height="{n}" viewBox="0 0 {n} {n}">'+d+'</svg>'
    fromstring(doc)
    return doc
def star(shape,n=5):
    return ''.join(f'<g transform="rotate({360*i/n:g} 50 50)">{shape}</g>' for i in range(n))
def web(ms,scale,slow):
    return dict(web=dict(intervalMs=ms,lifetimeMs=4200,radiusScale=scale,slowFactor=slow,minRarity='common'))
def mod(**kw):
    return dict(playerModifiers=kw)
def neighbors(x,y):
    return ((x-1,y),(x+1,y),(x,y-1),(x,y+1))
def disk(x,y,a,b=None):
    b=b or a
    for j in range(int(y-b),int(y+b)+1):
        for i in range(int(x-a),int(x+a)+1):
            if ((i-x)/a)**2+((j-y)/b)**2<=1.000001:
                yield i,j
def flood(source,walk):
    seen=set()
    q=[source]
    while q:
        pt=q.pop()
        if pt in walk and pt not in seen:
            seen.add(pt)
            q.extend(neighbors(*pt))
    return seen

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
            for p in neighbors(*stack.pop()):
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

class Realm:
    def __init__(self,n,w,h,start,zones,levels,hazards):
        self.n,self.w,self.h,self.start=n,w,h,start
        self.prefix=f'realm{n}_'
        self.name=IDS[n]
        self.rng=Random(3183+n)
        self.grid={}
        self.zones=zones
        self.levels=levels
        self.hazards=hazards
        self.roster={}
        self.mobs={}
        self.petals={}
        self.drops={}
        self.names={k:v for k,v in load(HERE/'canopy_petal_names.json').items() if k.startswith(f'bud_{n}_')}
        base=load(MAPS.parent/'data/mobs.json')
        self.old={k:v for k,v in base.items() if k.startswith(f'canopy_{n}_')}
        self.xp=base['ladybug']['xp']
        self.rates=load(MAPS.parent/'data/mob_drops.json')['ladybug']['drops'][0]['rarityChances']
        self.bosses=[]
    def mid(self,k):
        return f'canopy_{self.n}_{k}' if k.isdigit() else self.prefix+k
    def pid(self,k):
        return f'bud_{self.n}_{k}' if k.isdigit() else self.prefix+k
    def petal(self,k,zh,en,text,desc,c,d,mark,a,h,ms,**attrs):
        key=self.pid(k)
        assert key not in self.names
        for label,s,_ in self.hazards:
            if k==s:
                text+=f'穿越{label}不减速。'
                desc+=' Negates the matching terrain slowdown.'
        art=svg(p(c,d,3)+(l(mark,dark(c),2.8) if mark else ''),40)
        self.names[key]=[zh,text]
        self.petals[key]=dict(name=en,zh=zh,description=desc,zhDescription=text,
            price=attrs.pop('price',24),size=attrs.pop('size',1),count=attrs.pop('count',1),
            damage=a,health=h,cooldown=ms,color='#'+c,image=art,**attrs)
    def mob(self,k,zh,c,h,d,s,v,r,a,ai,attrs,z,hint,loot,art):
        key=self.mid(k)
        factor=2.6 if key in self.elites else min(1.5,.36+h/150)
        assert key not in self.mobs
        self.mobs[key]=dict(name=k.replace('_',' ').title(),zh=zh,health=h,damage=d,
            size=round(s*(1 if self.n==2 else .72),3),speed=v,chase_speed=r,range=a,
            cooldown=2000,color='#'+c,xp={t:max(1,int(x*factor)) for t,x in self.xp.items()},
            ai_type=ai,noEggDrop=True,image=svg(art),**attrs)
        self.pool(k,z,hint,loot)
    def pool(self,k,z,hint,loot):
        key=self.mid(k)
        mob=self.old[key] if k.isdigit() else self.mobs[key]
        chances={}
        rows=[]
        for item in loot.split():
            token,pct=item.split(':')
            pct=int(pct)
            petal=self.pid(token)
            assert petal in self.names and petal not in chances and 0<pct<=100
            chances[petal]=pct
            tiers=[[[tier,round(w*pct/100,8)] for tier,w in row] for row in self.rates]
            assert all(abs(sum(w for _,w in row)-pct)<.00001 for row in tiers)
            rows.append(dict(type='petal',itemType=petal,rarity='common',probability=1,
                             minQuantity=1,maxQuantity=1,rollGroup=0,rarityChances=tiers))
        assert 3<=len(rows)<=5
        self.drops[key]=dict(referenceMob=mob['name'],autoEggDrops=False,drops=rows)
        role='boss' if k=='4' else 'elite' if key in self.elites else 'normal'
        self.roster[key]=dict(zh=mob['zh'],role=role,areas=z,drops=chances,hint=hint)
    def arenas(self,*bosses):
        self.bosses=bosses
        self.elites={self.mid(k) for _,_,_,k,_ in bosses}
    def paint(self,z,pts,t=0):
        for x,y in pts:
            if 2<=x<self.w-2 and 2<=y<self.h-2:
                self.grid[x,y]=z,t
    def islands(self,z,*areas,t=0):
        for args in areas:self.paint(z,disk(*args),t)
    def trail(self,z,r,pts,t=0):
        for (x,y),(a,b) in zip(pts,pts[1:]):
            steps=max(1,ceil(2*hypot(a-x,b-y)))
            for i in range(steps+1):
                self.paint(z,disk(round(x+(a-x)*i/steps),round(y+(b-y)*i/steps),r),t)
    def arc(self,z,x,y,a,b,r,t=0,start=0,end=360):
        self.trail(z,r,[(x+a*cos(i*pi/180),y+b*sin(i*pi/180)) for i in range(start,end+1,3)],t)
    def sheet(self,palettes,embellish,hazardArt):
        tiles=[]
        for z,(base,rock,accent) in enumerate(palettes):
            for t in range(16):
                rng=Random(300*self.n+z*16+t)
                bg=[base]*4+[c for c,_ in hazardArt]+[base]+[rock]*4
                image='' if t>=12 else f'<rect width="256" height="256" fill="#{bg[t]}"/>'
                if t<4:
                    image+=''.join(o(dark(base),rng.randrange(25,230),rng.randrange(25,231),rng.randrange(4,12),4,0) for _ in range(4))
                    if t in (1,2):
                        image+=embellish(z,t,base,rock,accent)
                    if t==3:
                        image+=l('M35 88Q89 44 137 76M118 172Q174 205 213 175',accent,12)
                elif t<=6:
                    image+=hazardArt[t-4][1]
                elif t==7:
                    image+=embellish(z,t,base,rock,accent)
                elif t<12:
                    shifts=[(0,0),(21,-12),(-24,14),(0,19)]
                    x,y=shifts[t-8]
                    image+=f'<g transform="translate({x} {y})">'+p(dark(rock),'M46 49L156 26L213 76L198 173L128 214L45 181L29 112Z',11)
                    image+=embellish(z,t,base,rock,accent)+'</g>'
                else:image+=embellish(z,t,base,rock,accent)
                fn=f'{self.prefix}{z}_{t}.svg'
                (MAPS/'tiles'/fn).write_bytes(svg(image,256).encode('ascii'))
                tile=dict(id=z*16+t,image='tiles/'+fn,imagewidth=256,imageheight=256,properties=props(covers_everything=t<12))
                if 8<=t<=11:
                    tile['objectgroup']=group(1,'collision')
                    tile['objectgroup']['objects'].append(obj(1,'',0,0,1))
                tiles.append(tile)
        write(self.name+'.tsj',dict(type='tileset',name=self.name,tilewidth=256,tileheight=256,
              tilecount=len(tiles),columns=0,tiles=tiles))
    def finish(self,gates,shortcuts,background):
        w,h,start,name,grid=self.w,self.h,self.start,self.name,self.grid
        assert sorted(t for x,y,t in gates)==sorted(LINKS[self.n].values())
        assert len(shortcuts)==3 and len(self.elites)==5 and self.bosses[-1][3]=='4'
        bands,players,pads=group(2,'spawns'),group(3,'player_spawns'),group(4,'teleporters')
        players['objects'].append(obj(1,'player_spawn',*start,1,name,spawnId=name,label=REGIONS[self.n-1][1],order=200+self.n,biome=name,pickable=True))
        idx=2
        protected=[(*start,1)]
        def landing(x,y,r):
            self.paint(grid[x,y][0],disk(x,y,r),7)
            protected.append((x,y,1))
        for x,y,target in gates:
            landing(x,y,2)
            pads['objects'].append(pad(idx,x+.5,y+.5,target))
            idx+=1
        for x,y,a,b,label in shortcuts:
            landing(x,y,2)
            landing(a,b,2)
            sid=self.prefix+'return_'+str(idx)
            pads['objects'].append(obj(idx,'teleporter',x+.5,y+.5,0,sid,targetMap=name,targetSpawn=sid,label=label,radius=110,color='#ff99edda'))
            players['objects'].append(obj(idx+1,'player_spawn',a,b,1,sid,spawnId=sid,label=label,biome=name,pickable=False))
            idx+=2
        for z,x,y,k,d in self.bosses:
            self.paint(z,disk(x,y,4),7)
            protected.append((x,y,1))
        walk={pt for pt,(_,v) in grid.items() if v<8}
        seen=flood(start,walk)
        for pt in walk-seen:del grid[pt]
        walk=seen
        core=flood(start,{(x,y) for x,y in walk if all((x+i,y+j) in walk for i in range(-1,2) for j in range(-1,2))})
        missing=[(x,y) for x,y,_ in protected if (x,y) not in core]
        assert not missing,missing
        for z,(_,x,y,_,_,m,_) in enumerate(self.zones):
            assert (x,y) in walk and grid[x,y][0]==z,(x,y,grid.get((x,y)))
            assert z+1 in self.roster[self.mid(m)]['areas']
        queue=deque(grid)
        while queue:
            pt=queue.popleft()
            for x,y in neighbors(*pt):
                if 0<=x<w and 0<=y<h and (x,y) not in grid:
                    grid[x,y]=(grid[pt][0],self.rng.choice((8,8,8,9,10,11)))
                    queue.append((x,y))
        ground,walls,detail=[],[],[]
        for y in range(h):
            for x in range(w):
                z,t=grid[x,y]
                if not t:t=self.rng.choice((0,0,0,0,1,2))
                gid=z*16+t+1
                ground.append(gid if t<8 else 0)
                walls.append(gid if t>=8 else 0)
                edge=any(q in walk for q in neighbors(x,y))
                detail.append(z*16+self.rng.randint(13,16) if t>=8 and edge and self.rng.random()<.24 else 0)
        pools=[[m for m,a in self.roster.items() if z+1 in a['areas'] and m not in self.elites] for z in range(len(self.zones))]
        blocked={(x+i,y+j) for x,y,r in protected for i in range(-r,r+1) for j in range(-r,r+1)}
        bins={}
        for x,y in sorted(walk-blocked):
            bins.setdefault((x//12,y//12,grid[x,y][0]),set()).add((x,y))
        for (col,row,z),cells in bins.items():
            for part,corners in patches(cells):
                x,y=[sum(p[j] for p in part)//len(part) for j in range(2)]
                focus=(col+row*2)%len(pools[z])
                choices=' '.join(f'{m}:{7 if i==focus else 3}' for i,m in enumerate(pools[z]))
                density=6.2 if hypot(x-start[0],y-start[1])<15 else (3.4 if z==7 else 3.9)
                rec=obj(idx,'spawn',0,0,0,difficulty=self.levels[z]+self.rng.randrange(4),mobs=choices,density=density)
                rec.pop('point')
                rec['polygon']=[dict(x=i*256,y=j*256) for i,j in corners]
                bands['objects'].append(rec)
                idx+=1
        for z,x,y,k,d in self.bosses:
            bands['objects'].append(obj(idx,'spawn',x-1,y-1,3,mobs=self.mid(k),singular=True,difficulty=d))
            idx+=1
        layer=dict(name='ground',id=1,type='tilelayer',width=w,height=h,x=0,y=0,opacity=1,visible=True,data=ground)
        walls=dict(layer,id=5,name='walls',data=walls,properties=props(has_collision=True))
        detail=dict(layer,id=6,name='landmarks',data=detail)
        write(name+'.tmj',dict(type='map',orientation='orthogonal',renderorder='right-down',tilewidth=256,tileheight=256,width=w,height=h,infinite=False,nextlayerid=7,nextobjectid=idx,tilesets=[dict(firstgid=1,source=name+'.tsj')],layers=[layer,walls,detail,bands,players,pads],properties=props(biome=name,displayName=REGIONS[self.n-1][1],backgroundColor='#'+background,world_scale=1.45)))
        assert len(self.mobs)>=18 and len(self.petals)>=17 and not set(self.mobs)&set(self.petals)
        assert set(self.names)==set().union(*(a['drops'] for a in self.roster.values()))
        for items in [self.mobs,self.petals]:assert len(set(a['image'] for a in items.values()))==len(items)
        zones=[[zh,x,y,label,hint,self.mid(m),landmark] for zh,x,y,label,hint,m,landmark in self.zones]
        data=dict(mobs=self.mobs,petals=self.petals,drops=self.drops,roster=self.roster,names=self.names,zones=zones,hazards=[[zh,self.pid(s),speed] for zh,s,speed in self.hazards])
        (HERE/f'realm{self.n}.json').write_bytes((json.dumps(data,ensure_ascii=False,separators=(',',':'))+'\n').encode())
        print(name,len(walk),len(core),len(bands['objects']),Counter(t for z,t in grid.values() if t in (4,5,6)))


def fen():
    f=Realm(2,144,128,(16,70),[
        ('浮萍埠',17,69,'双汊入口','向北采浮萍过泥塘，往南取蛙蹼涉水。','duckling','绿萍双湾'),
        ('泥鳅塘',35,31,'泥池抄近路','北堤绕过泥塘，免疫黑泥后可走中间的短道。','mud_lord','三弯泥堤'),
        ('蛙鸣泽',37,102,'蛙群跳岛','利用东西两座木桥绕开浅滩，远离水泡爆炸。','2','莲池木桥'),
        ('渡灯洲',70,66,'水陆交汇','从四个码头转向外环，三条远途捷径回到这里。','lampfly','十字渡口'),
        ('茜根水巷',79,23,'缠根迷廊','从根墙缺口切入，先杀结网的水蛛再进内塘。','root_spider','平行红根'),
        ('青铜栈桥',85,102,'快慢双层路','沿南堤接近铜背龟，用穿甲花瓣突破厚壳。','bronze_turtle','青铜八角堤'),
        ('月蚀潭',116,38,'环潭追逐','外圈引开蜻蜓，借两道桥接近会闪现的月蛾。','luna','月牙双堤'),
        ('苇冠三角洲',124,79,'收束决战','分开牵引敌群，等领主横移到苇墙缺口再出手。','4','三叉芦汊')],
        [17,24,26,33,43,49,60,71],[('黑泥','float',53),('没膝水','fin',72),('缠根','shear',44)])
    f.arenas((1,35,31,'mud_lord',35),(4,79,23,'root_spider',57),(5,85,102,'bronze_turtle',63),(6,116,38,'luna',76),(7,124,79,'4',89))
    I,T,A=f.islands,f.trail,f.arc
    I(0,(17,67,13,23),(29,61,12,13),(27,77,11,10))
    I(0,(24,67,4,6),(10,54,3,3),t=9)
    T(0,4,[(18,56),(22,46),(16,38),(24,30)],3)
    T(0,3,[(31,57),(40,46),(52,45)])
    T(0,4,[(12,80),(11,94),(25,102)])
    T(0,3,[(33,78),(38,93),(45,95)],3)
    # Eroded backwaters and a meandering central shortcut.
    I(1,(33,28,23,17),(20,26,11,17),(48,38,11,11))
    T(1,4,[(14,32),(26,23),(34,35),(47,39),(55,26)],4)
    T(1,2,[(22,33),(28,38),(41,43)],8)
    T(1,2,[(34,11),(33,18),(45,26)],9)
    T(1,3,[(48,17),(57,12),(68,18)],3)
    T(1,4,[(50,42),(56,54),(63,56)],7)
    # Narrow marsh crossings separated by barrier islands.
    I(2,(35,103,26,17),(48,94,14,10),(19,111,12,12))
    T(2,5,[(16,96),(30,110),(42,100),(56,109)],5)
    T(2,2,[(21,103),(31,113),(44,105)],11)
    T(2,1,[(23,111),(29,94)],7)
    T(2,1,[(41,112),(46,93)],7)
    T(2,4,[(53,102),(65,110),(76,101)],3)
    T(2,3,[(48,88),(58,80),(66,78)],5)
    # Lantern harbour. Hollow centre around a little mooring.
    I(3,(69,65,18,18),(54,70,10,9),(82,68,12,12))
    T(3,3,[(35,57),(46,61),(55,57)],7)
    T(3,4,[(33,74),(44,76),(57,67)],5)
    A(3,70,66,10,10,2,3)
    I(3,(66,63,3),(75,70,2),t=8)
    T(3,4,[(66,51),(73,41),(65,31)],3)
    T(3,3,[(84,54),(88,41),(96,38)],6)
    T(3,4,[(77,79),(80,92)],7)
    T(3,3,[(88,75),(93,83),(98,94)])
    # Red-root lanes: alternating gaps, transversal vine crossings.
    I(4,(75,23,17,18),(91,29,12,18),(66,21,8,13))
    for y,x in [(14,68),(21,90),(29,67),(36,90)]:
        T(4,2,[(x-7,y),(x+7,y)],9)
    T(4,2,[(71,10),(74,24),(78,39)],6)
    T(4,3,[(85,14),(100,10),(109,17)],3)
    T(4,3,[(97,36),(109,41)],7)
    # Octagonal dyke surrounding a plated turtle's island.
    octagon=[(63,98),(73,86),(94,86),(105,97),(105,109),(95,119),(74,119),(63,109),(63,98)]
    T(5,4,octagon)
    T(5,1,octagon,3)
    I(5,(85,102,11,10))
    T(5,2,[(65,106),(85,102),(105,100)],7)
    T(5,3,[(83,88),(84,116)],4)
    T(5,4,[(103,111),(116,106),(124,95)],3)
    # Annular moon lake, two fast radial bridges and a boggy outside bank.
    A(6,118,32,18,20,6)
    A(6,118,32,18,20,2,4,12,153)
    I(6,(116,37,9,10))
    T(6,2,[(102,27),(115,37),(133,24)],7)
    T(6,3,[(116,43),(118,54),(110,65)],6)
    T(6,4,[(131,44),(135,58),(127,69)],3)
    # Three approaches converge on the fan of reeds.
    I(7,(122,81,17,19),(109,74,10,13),(130,94,10,12))
    T(7,4,[(89,67),(102,63),(116,74)],5)
    T(7,3,[(91,77),(102,84),(109,95),(118,92)],6)
    T(7,2,[(114,69),(116,80),(111,87)],9)
    T(7,2,[(124,87),(131,97)],8)
    T(7,2,[(132,64),(127,71)],11)
    fen_art(f)
    fen_petals(f)
    fen_mobs(f)
    f.finish([(8,70,1),(135,82,3),(80,10,5)],[(50,28,64,60,'西堤渡灯'),(96,113,65,73,'南桥渡灯'),(132,40,78,63,'月湾渡灯')],'245653')

def fen_art(f):
    palettes=[('65b78a','38785e','b7d970'),('a99768','66554b','dbb669'),('52b7a5','306e68','a1e3ae'),('70aabd','435976','f3be67'),('b27670','653f48','ffac79'),('7eac98','425c59','d4ad65'),('777fbd','38446e','afaef3'),('8cb96b','455c45','e3d66d')]
    hazards=[('805f4f',l('M26 63Q65 32 135 62M94 179Q155 215 224 170','604433',15)+o('b08860',155,114,27,14,6)+o('93705c',60,142,15,11,5)),
             ('429bb7',l('M14 65Q53 95 94 59Q138 93 176 62M77 162Q119 194 156 158Q194 192 236 160','85d1d3',13)),
             ('704355',l('M-4 62Q98 156 114 83T260 192M21 261Q169 102 232 -4','c16c53',26)+l('M73 168L44 116M169 86L216 99','e8a26d',14))]
    def motif(z,t,base,rock,accent):
        if t==7:
            return l('M24 26V230M232 26V230',dark(base),22)+''.join(p('bf9861',f'M10 {y}H246V{y+43}H10Z',6) for y in (23,78,133,188))
        if 8<=t<=11 and t!=9:
            return l(['M68 151L83 84L107 60M144 97L177 111','', 'M55 123L122 89L160 129L135 170','M88 66L99 114L164 142M99 114L70 147'][t-8],rock,13)
        icons=[
            p(accent,'M137 117L185 75C104 9 15 126 78 183C138 237 239 145 198 108Z',9)+l('M130 124L93 151',dark(accent),8),
            o(accent,116,122,42,24,8)+o('ae845b',169,75,20,14,6)+o('c79c65',174,174,27,18,6),
            p(accent,'M128 182Q52 180 39 108Q95 104 128 146Q164 103 211 104Q199 180 128 182Z',8)+p('ffadab','M128 152Q75 112 128 49Q182 112 128 152Z',7),
            l('M128 31V213',rock,16)+p(accent,'M84 82L128 61L172 82V147L128 172L84 147Z',9)+l('M95 112H161',dark(accent),8),
            l('M46 182Q90 143 120 53M93 136L171 75M86 147L193 169',accent,19),
            p(accent,'M58 95L95 55H160L200 95V155L160 195H95L58 155Z',10)+o(rock,128,125,37,37,9),
            p(accent,'M162 47C39 37 30 216 168 202Q240 177 211 119Q170 178 117 135Q83 78 162 47Z',9),
            l('M125 204L108 74M143 196L173 94M107 193L62 119',accent,13)+o('d5a86a',104,75,17,40,7)+o('e6bb74',176,91,16,31,7)]
        x,y,s={1:(39,18,.47),2:(75,81,.58),9:(50,50,.59),12:(-13,-15,.84),13:(48,40,.8),14:(40,10,.7),15:(20,51,.9)}[t]
        return f'<g transform="translate({x} {y}) scale({s})">'+icons[z]+'</g>'
    f.sheet(palettes,motif,hazards)


def fen_petals(f):
    q=f.petal
    q('float','绒萍','Duckweed','开阔地略加速，破碎后快速重生。','Quick reload and a little movement speed.','a3cf72','M25 5C3 0 0 32 17 35Q38 38 36 13L20 21Z','M17 24L11 29',5,9,1350,**mod(speed=1.025))
    q('puff','水绒','Silk Puff','三粒小绒分列，缓慢修补未碎花瓣。','Three independent tufts mend damaged petals.','cbdc9b','M13 32Q0 27 8 16Q6 5 17 7Q23 0 29 11Q42 16 32 26Q30 38 13 32Z','M14 19L21 26L26 15',3,4,2200,count=3,independentHealth=True,size=.66,passivePetalHeal=.68)
    q('muck','泥丸','Mudball','命中拖慢目标并将其推远。','Pushes enemies away and slows them.','ac8764','M5 20L13 7L29 6L36 19L31 32L15 35Z','M11 24L22 27L29 19',7,13,2340,slowFactor=.6,slowDuration=950,knockback=16)
    q('silt','壤甲','Clay Plate','牺牲转速换取花心生命上限与硬甲。','Trades rotation for more HP and petal armor.','c29162','M8 4L33 10L36 27L17 36L4 24Z','M9 15L21 21L30 16M21 21L18 32',9,23,2950,petalArmor=1.7,**mod(maxHealth=1.088,rotationSpeed=.97))
    q('fin','荷蹼','Lily Foot','双蹼独立装填，让花环转得更快。','Two separately reloading feet accelerate your ring.','73cfb4','M20 34L4 14L13 17L21 4L27 17L36 12Z','M21 11L20 28',4,6,2200,count=2,independentHealth=True,size=.82,**mod(rotationSpeed=1.057))
    q('frogspawn','蛙卵','Frogspawn','四颗卵挤成一团，命中时短暂禁疗。','Four clustered eggs briefly prevent healing.','8fb280','M20 6Q35 4 35 20Q37 34 20 35Q4 36 5 20Q5 5 20 6Z','M15 17Q21 9 26 19Q25 30 15 24Z',3.15,4,2180,count=4,clumped=True,size=.57,noHealDuration=1150)
    q('lotus','睡莲','Waterlily','花心受伤时蓄力回收，恢复生命和少量法力。','Recalls for healing and passively restores mana.','eb92ac','M20 35Q3 31 4 13L13 18L20 4L27 18L36 12Q35 30 20 35Z','M13 18L20 29L27 18',6,9,3040,burstHeal=7.4,burstHealChargeMs=1230,passiveMana=.55)
    q('wick','灯芯','Lamp Wick','灼伤敌人，增加拾取距离。','Ignites enemies and expands pickup range.','f8b655','M18 35Q3 30 9 15L15 21L22 4Q41 30 18 35Z','M17 31L20 22L24 30',6,7,2510,burnPerSecond=5,burnMillis=1900,**mod(magnetism=55))
    q('ferry','渡牌','Ferry Token','拉近目标，持续修补受损花瓣。','Pulls enemies close while mending the ring.','e1ba78','M7 13L20 4L33 13V33H7Z','M15 16H25M14 23H26M20 16V28',8,11,2770,knockback=-19,passivePetalHeal=1.03)
    q('shear','剪根叶','Root Shear','两枚叶尖聚拢穿甲。','Twin points pierce armor in a tight pair.','e89977','M6 35L8 14L15 20L28 4L35 12L21 25L26 30Z','M9 31L18 23',5.3,6,2710,count=2,clumped=True,armorPiercing=True,size=.85)
    q('bind','笼须','Snare Root','缠住敌人并压制治疗两秒。','Slows enemies and blocks healing for two seconds.','bd6976','M5 28L19 15L8 9L14 4L25 12L34 9L28 21L34 32L27 35L21 24L10 36Z','M14 25L24 18',8,10,2410,slowFactor=.66,slowDuration=1450,noHealDuration=2000)
    q('venom','红沼腺','Bog Gland','施毒三秒，并从命中伤害中吸血。','Poisons for three seconds and leeches on contact.','ca4e66','M29 4Q18 10 29 17Q40 31 20 36Q1 33 7 18Q14 5 29 4Z','M12 24Q15 16 21 21Q26 29 16 29',8,9,2610,poison=.005,poisonDuration=3000,lifesteal=.13)
    q('rivet','铜铆','Bronze Rivet','击碎目标护甲，花瓣自身免疫中毒。','Strips armor and resists petal poison.','c69056','M4 14L14 5H26L36 14V25L25 35H15L4 25Z','M12 14L24 11L29 23L16 28Z',9,17,2820,armorReduction=2.4,petalPoisonImmune=True)
    q('hull','龟艎','Turtle Hull','生命厚重，缺盾时蓄力回收补盾。','A sturdy shell recalls to replenish shield.','7c9b82','M4 20L12 7L29 6L36 21L25 35H14Z','M12 7L16 18L11 29M16 18L28 17L29 6M28 17L30 27',8,25,3400,petalArmor=1.4,burstShield=14,burstHealChargeMs=1660,size=1.18)
    q('phase','缺月','Wan Moon','花瓣有三成概率闪避，攻击时将目标拉近。','Thirty percent petal evasion and inward pull.','aaa3e6','M26 4C-4 0 0 41 27 35L35 28Q17 30 15 18Q15 11 26 4Z','',8,10,2020,petalEvasion=.3,knockback=-28)
    q('halo','月晕','Lunar Halo','加大花环攻击半径，命中高生命目标追加伤害。','Longer reach with an opening strike.','95bded','M20 4L35 12V28L20 36L5 28V12Z','M20 12L28 20L20 28L12 20Z',8,9,2390,clawCritDamage=11,**mod(attackRange=27))
    q('rush','箭苇','Rush Arrow','三片箭苇独立破碎，各自击退目标。','Three independent reed tips repel foes.','c4c764','M5 32L12 8L19 14L34 4L28 23L33 30L12 27Z','M9 30L25 14',4.15,6,2440,count=3,independentHealth=True,size=.78,knockback=14)
    q('regalia','泽冠','Fen Diadem','增加花心生命上限，命中吸血，防御时持续回血。','More max HP, life steal and regeneration while guarding.','e4ce71','M5 9L14 18L20 4L27 18L36 8L31 32L12 35Z','M11 26L30 24',10,16,3260,lifesteal=.17,passiveHeal=1.05,passiveHealDefendOnly=True,price=55,**mod(maxHealth=1.062))


def fen_mobs(f):
    m=f.mob
    f.pool('1',[1,2],'缓行螺壳适合练习保持间距。','1:38 float:22 muck:11')
    f.pool('2',[3,4],'遇袭会跳近，提早拉开距离。','2:34 fin:26 frogspawn:12')
    f.pool('3',[4,7],'沿弯线飞行，退到宽阔水面。','3:37 halo:11 wick:13')
    f.pool('4',[8],'横移追逐，沿三角洲的芦墙反向绕行。','4:100 regalia:64 rush:57 halo:35 hull:21')
    m('duckling','浮萍鸭','d2c36c',45,8,.95,.14,.48,120,'passive',dict(bee_ai='idle'),[1],'沿浅岸漂游，掉落绒萍。','float:35 puff:24 fin:9',
      twin(p('e99e52','M25 36L8 23L32 23L42 38Z'))+o('d2c36c',43,50,31,26)+o('e9a34d',83,50,12,9)+o('f6da76',67,50,20)+twin(o(INK,75,41,3,3,1)))
    m('fluff_bee','绒翅蜂','b4c476',35,9,.82,.26,.7,175,'passive',dict(bee_ai='always',evasion=.13),[1,4],'飘忽闪避，多段攻击更稳。','puff:34 wick:13 3:7',
      FEEL+twin(o('e3debd',44,28,22,18))+o('677552',66,50,17)+o('b4c476',41,50,31,19)+l('M29 34V66M46 33V67','75895e',6))
    m('mud_loach','斑泥鳅','be9066',56,12,.93,.23,.79,235,'neutral',dict(crab_ai=True),[2],'横游甩尾，提前封住出口。','muck:36 silt:14 float:10',
      p('be9066','M6 26L28 43Q34 20 79 36Q99 48 81 63Q51 81 29 57L6 74L13 49Z')+l('M41 37L53 57M58 35L65 55', '895b45',5)+o(INK,80,46,4,w=2))
    m('pit_flea','陷泥蚤','a96550',43,13,.8,.19,.89,290,'hostile',web(9700,1.0,.64),[2,5],'会布减速网，别在泥地久留。','muck:29 bind:19 2:8',
      twin(l('M51 40L21 16L13 35M62 40L72 19L84 33',INK,7))+o('844439',68,50,15)+o('a96550',40,50,26,23)+o('e19b63',33,50,11))
    m('mud_lord','泥釜蟾','9d754f',390,21,1.69,.12,.55,425,'hostile',dict(gravityForce=162,gravityRadius=305,armor=3.1),[2],'牵引并用硬皮挡伤，保留击退。','silt:74 muck:51 1:28 frogspawn:21 rivet:10',
      twin(p('977252','M19 47L6 15L27 8L46 33Z')+o('ac9762',75,22,13,10))+o('9d754f',51,50,37,34)+twin(o('ffc771',75,30,9)+o(INK,78,31,4,w=2))+o('bf9264',38,50,17))
    m('bubble','泡囊蝌蚪','499b91',34,8,.81,.19,.57,160,'passive',dict(deathBlastRadius=117,deathBlastDamage=13),[3],'死亡炸开，伸展花瓣再补刀。','frogspawn:37 fin:20 lotus:9',
      p('357775','M6 36Q32 52 49 39L52 60Q10 68 6 36Z')+o('499b91',62,50,27)+twin(o(INK,74,36,5,w=2))+o('93d8ac',55,50,12))
    m('lotus_crane','荷羽鹭','c7dfc7',74,18,1.12,.18,.95,340,'hostile',dict(stinger=True,bee_ai='idle'),[3],'远射先手，横切入场。','lotus:33 3:18 rush:8',
      twin(p('c7dfc7','M28 46L8 13L39 23L64 48Z')+l('M30 36L19 23','799a97',4))+p('e29252','M68 43L96 50L68 57Z')+o('e4ece1',48,50,31,11)+o('bd6d72',67,50,8))
    m('lampfly','引渡萤','e3b55c',42,11,.88,.23,.61,170,'passive',dict(bee_ai='always',emissive=True,light_radius=175),[4,6],'沿着栈道盘旋，不必追进狭道。','wick:36 ferry:21 puff:14',
      FEEL+twin(p('95cfc4','M54 43Q15 48 17 10Q57 9 64 42Z'))+o('474d62',64,50,20)+o('e3b55c',32,50,23,17)+l('M42 35V65','c08247',6))
    m('boatman','舟形蝽','566779',88,17,1.04,.21,.76,310,'neutral',dict(massMultiplier=1.8,crab_ai=True,armor=2),[4],'沿码头横移，攻击后注意两侧。','ferry:31 fin:17 rivet:8',
      twin(l('M46 49L22 11L10 21M66 40L74 23',INK,6))+p('566779','M7 50L45 24Q82 21 88 50Q82 79 45 76Z')+l('M21 50H69M48 29L63 50L48 71','acbb9f',5))
    m('root_larva','剪根幼虫','ec9c76',83,19,1.1,.11,.72,260,'neutral',dict(gardn_ai=True,armor=2.3),[5],'沿根墙跳动，先削甲再近身。','shear:34 bind:16 silt:12',
      LEGS+twin(p('c37c5e','M65 45L73 23L91 19L82 39Z'))+o('ca7052',24,50,17)+o('db885d',43,50,21)+o('ec9c76',66,50,19))
    m('blood_leech','丹线蛭','ac4056',59,21,.85,.28,1.1,360,'hostile',dict(poison=.006,poisonDuration=1900),[5,8],'近身附毒，先用泥丸减速。','venom:35 shear:13 lotus:12',
      p('ac4056','M7 35Q36 64 51 38Q79 14 90 49Q67 43 54 64Q16 91 7 35Z')+o('d77372',77,44,13,16)+o('6b3449',79,44,6,9,w=3)+l('M24 48L29 67M41 49L47 64','6b3449',5))
    m('root_spider','百须水蛛','af5861',430,22,1.63,.18,.87,485,'hostile',dict(**web(6200,1.43,.54),poison=.004,poisonDuration=3200),[5],'网封巷口，绕到根墙另一边再交手。','bind:71 venom:48 shear:36 2:24 phase:9',
      twin(l('M35 48L18 21L5 25M43 34L34 9L16 10M55 35L65 9L82 12M65 40L83 24L94 36',INK,6))+o('763d51',68,50,20)+o('af5861',37,50,26,31)+twin(l('M17 42L39 28L51 40','ef9a71',6)))
    m('coin_carp','铜钱鲤','d29856',94,17,1.13,.18,.66,270,'neutral',dict(armor=3.4,evasion=.12),[6],'厚鳞兼有闪避，带双剪根叶。','rivet:37 ferry:17 hull:9',
      p('b37146','M6 24L36 44V56L6 76L12 50Z')+o('d29856',56,50,33,24)+p('e8c874','M31 50L47 34L63 50L47 66Z')+o('644437',77,46,4,w=2))
    m('dyke_beetle','堤钉甲','995a4b',112,20,1.17,.12,.62,330,'hostile',dict(gardn_ai=True,armor=2.7,deathBlastRadius=115,deathBlastDamage=16),[6],'堤道狭窄，当心碎甲迸裂。','rivet:32 1:14 shear:9',
      LEGS+o('554b46',72,50,17)+p('995a4b','M8 50L20 22L57 18L75 50L57 82L20 78Z')+l('M13 50H68','693e3a',5)+twin(o('e6a552',44,34,8,w=3)))
    m('bronze_turtle','沉桥铜龟','658873',510,24,1.8,.07,.4,402,'hostile',dict(armor=4.6,massMultiplier=3.4,gravityRadius=295,gravityForce=-135),[6],'推离接近者，伸长花环削甲。','hull:70 rivet:53 1:28 silt:25 regalia:7',
      twin(o('8fa070',23,24,14,11)+o('8fa070',66,20,13,12))+o('859460',81,50,14)+o('658873',43,50,35,34)+p('daa65f','M17 50L33 27H54L69 50L54 73H33Z')+o('a67546',43,50,12))
    m('moon_minnow','星斑鱼','849cd4',62,18,.88,.29,.99,350,'hostile',dict(bee_ai='always',evasion=.18),[7],'高速游弋，别单独追进外环。','halo:29 phase:22 float:8',
      p('849cd4','M5 25L31 41Q67 12 92 50Q67 88 31 59L5 75L15 50Z')+twin(o('c6d9ee',51,41,5,w=2))+o('454663',75,49,5,w=2))
    m('shade_skater','影足黾','645681',69,21,.95,.23,1.06,385,'hostile',dict(blinkMillis=4900),[7],'闪现前离开落点，沿桥反向走。','phase:31 3:16 bind:11',
      twin(l('M35 45L12 12M49 41L58 5M62 43L88 23','514665',6))+o('645681',49,50,32,12)+o('a591ce',72,50,10)+l('M25 50H46','dfc3e7',4))
    m('luna','月蚀蛾','a08acb',452,26,1.74,.21,.91,505,'hostile',dict(blinkMillis=5200,evasion=.17,bee_ai='always'),[7],'闪现后偏转，等它重新对准再攻击。','halo:72 phase:54 3:26 rush:20 regalia:11',
      twin(p('a08acb','M38 48Q5 25 29 12L54 23L81 5L75 31L58 51Z')+o('64548c',42,30,11)+o('e4cb97',44,28,7,w=3))+o('514469',48,50,29,10)+FEEL)
    m('reed_guard','长戟苇螳','a9ba57',117,23,1.2,.2,1.04,415,'hostile',dict(crab_ai=True,stinger=True),[8],'从芦墙后横移射击，先避开正面。','rush:35 shear:20 4:7',
      twin(p('c9c967','M38 39L57 8L92 29L67 25L70 35L57 32L53 43Z'))+o('a9ba57',38,50,33,13)+p('7f943e','M61 31L84 50L61 69Z'))
    m('seed_pod','爆裂穗荚','b38c52',123,11,1.14,0,0,0,'passive',dict(deathBlastRadius=161,deathBlastDamage=22,massMultiplier=4),[8],'原地不动，临死前拉开。','rush:31 wick:17 4:8 regalia:4',
      twin(p('8fa955','M17 47Q12 11 38 9L62 40Z'))+p('b38c52','M9 50L42 25L76 33L94 50L76 67L42 75Z')+l('M35 43L44 57L56 43L65 57','e5be64',6))

if __name__=='__main__':
    fen()
