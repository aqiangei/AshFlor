"""Generate Grove terrain, with tile ID 16 * habitat + variant (Tiled GID = ID + 1)."""
import json
import math
import random
from pathlib import Path
from xml.etree import ElementTree

MAPS = Path(__file__).resolve().parents[1] / "maps"
# floor, blocking substrate, landmark, secondary pigment, trail
COLORS = [
    "59af71 235e48 92ce51 f5d87a 9db972",  # clover
    "c59c4f 714831 f0ad39 ffe28a d4b071",  # apiary
    "5ebaad 235966 96d6ee 6dbb8f 95c3a5",  # stream
    "907360 4a3941 cf6555 f5d7a0 a2866e",  # decay
    "b6885d 67422f c9644b f2d690 cca376",  # market
    "73914e 3a5036 b94f55 a7be58 96a264",  # thorns
    "b26e4f 653f40 e99838 f6ce75 c5895d",  # mines
    "7478a2 393957 a69ada e2d7f9 9093b8",  # silk
    "528965 29483a e4af4f 91c05c 89a259",  # heartwood
]


def mix(a, b, t):
    return ''.join('%02x' % round(x*(1-t)+y*t) for x,y in zip(bytes.fromhex(a),bytes.fromhex(b)))


def ring(n, r, angle=0, ratio=1):
    return [(round(r*math.cos(i*math.tau/n+angle)),
             round(r*math.sin(i*math.tau/n+angle)*ratio)) for i in range(n)]


def polygon(points):
    return 'M'+'L'.join(f'{x} {y}' for x,y in points)+'Z'


def art(z, t):
    floor, wall, accent, second, road = COLORS[z].split()
    out = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256" width="256" height="256">']
    rng = random.Random(5698 + z*91 + t)
    ink = mix(wall,'181528',.25)

    def path(d, c, stroke='', w=4):
        pen = f' stroke="#{stroke}" stroke-width="{w}" stroke-linecap="round" stroke-linejoin="round"' if stroke else ''
        out.append(f'<path fill="{"#"+c if c else "none"}" d="{d}"{pen}/>')

    def line(d, c, w=4):
        path(d, '', c, w)

    def dot(x,y,r,c):
        out.append(f'<circle cx="{x}" cy="{y}" r="{r}" fill="#{c}"/>')

    def start(x,y,a=0,s=1):
        out.append(f'<g transform="translate({x} {y}) rotate({a}) scale({s})">')

    def end():
        out.append('</g>')

    def spread(d,c,n,r=0):
        for i in range(n):
            start(0,0,round(360*i/n))
            path(d,c)
            end()

    def leaf(c, edge):
        path('M-15 2Q-9 -17 18 -9Q14 11 -5 10Q-11 9 -15 2Z',c,edge,2)
        line('M-16 4L7 -4',edge,2)

    def web(c):
        for r in (21,42,64):
            pts=ring(8,r,math.pi/8)
            pathdata='M%d %d'%pts[0]
            for (x,y),(u,v) in zip(pts,pts[1:]+pts[:1]):
                pathdata+='Q%d %d %d %d'%((x+u)*.37,(y+v)*.37,u,v)
            line(pathdata,c,3)
        for x,y in ring(8,77,math.pi/8)[:4]:
            line(f'M{x} {y}L{-x} {-y}',c,3)

    # Signs are readable from overhead; each region has a different silhouette.
    def crest():
        if z==0:
            line('M0 4Q0 44 31 56','436f36',10)
            for a in (-14,106,226):
                start(0,0,a)
                path('M0 4Q-55 -28 -34 -54Q-19 -70 0 -52Q23 -70 35 -50Q48 -24 0 4Z',accent,'417a40',6)
                line('M0 -4L0 -31','6ca840',5)
                end()
            dot(0,0,10,second)
        elif z==1:
            for i,(x,y) in enumerate([(0,0)]+ring(6,46)):
                start(x,y)
                path(polygon(ring(6,27,math.pi/6)),second,'985732',4)
                path(polygon(ring(6,18,math.pi/6)),['9d5126',accent,'ce7429'][i%3])
                end()
            path('M26 39C27 54 12 62 18 73C25 87 42 75 37 61Z',accent,'995025',4)
        elif z==2:
            line('M-46 49Q-3 -89 46 -49Q68 -39 46 -4','35756a',8)
            for x,y,a in [(-37,31,-52),(-18,-6,194),(8,-36,-55)]:
                start(x,y,a,1.9)
                leaf(second,'387c6e')
                end()
            for x,y,a,s in [(46,-8,-22,.86),(12,1,9,1.1),(-16,32,18,.7)]:
                start(x,y,a,s)
                dot(0,23,10,'f1ce72')
                path('M-31 16C-15 6 -25 -24 1 -24C24 -24 15 6 33 16Q15 28 0 16Q-16 28 -31 16Z',accent,'437b98',5)
                end()
        elif z==3:
            path('M-17 2Q-18 41 -41 51Q-26 70 10 65Q27 63 38 43L15 2Z',second,'734941',6)
            path('M-69 15Q-68 -31 -19 -52Q26 -80 60 -21Q86 18 46 26Q-24 43 -69 15Z',accent,'843f40',7)
            for x,y,r in [(-41,0,9),(-14,-31,12),(23,-26,7),(31,5,10),(-5,10,6)]:
                dot(x,y,r,second)
        elif z==4:
            for r,c in [(70,ink),(64,'ae7547'),(52,second),(44,'cb8f5b'),(38,second),(27,'cb8f5b'),(21,second),(9,'ad7045')]:
                dot(0,0,r,c)
            path('M-69 7L-30 14L-53 16L-66 23ZM41 -54L15 -8L50 -46Z',ink)
            for i in range(6):
                start(-63+i*21,0)
                path('M0 -39L4 -58H22L21 -39Q10 -23 0 -39Z',accent if i%2 else 'ffe6ae',ink,3)
                end()
        elif z==5:
            spread('M-16 0L-25 -39L-12 -34L0 -75L14 -39L28 -42L17 0Z',second,6)
            spread('M0 0Q-41 -19 -24 -38Q-8 -55 12 -46Q40 -40 0 0Z',accent,5)
            path('M34 -9Q17 -42 -12 -24Q-42 -11 -21 18Q0 41 21 19Q34 -5 6 -8Q-5 -8 -5 6', '', '803844',7)
        elif z==6:
            for x,y,a,s in [(-32,15,-30,.78),(32,10,34,.86),(0,-4,-8,1.12)]:
                start(x,y,a,s)
                path('M0 -65L26 -30L18 38L-4 50L-26 31L-21 -38Z',accent,'8c492d',6)
                path('M0 -60L6 -30L-1 42L-21 29L-19 -32Z',second)
                path('M-21 29L-1 13L18 34L-4 47Z','c57131')
                end()
        elif z==7:
            web(second)
            for a in (0,90,180,270):
                start(0,0,a)
                path('M-4 6Q-27 -11 0 -46Q28 -11 4 6Z',accent,'5d518b',4)
                end()
            dot(0,0,12,'f0c071')
        else:
            spread('M-6 12Q-16 -9 -60 -49L-27 -36L-12 -67L0 -37L29 -72L13 -24L31 -31L13 7Z','805638',4)
            for x,y in ring(7,45):
                start(x,y,round(math.degrees(math.atan2(y,x)))+22,1.83)
                leaf(second,'416c42')
                end()
            path('M0 34C-68 -15 -23 -51 0 -23C21 -53 67 -13 0 34Z',accent,'9d602c',6)

    if t<12:
        base = ([floor]*3+[mix(floor,road,.6),mix(floor,accent,.21),'805e44',
                 mix(floor,second,.18),mix(floor,wall,.20)]+[wall]*3+['24536a'])[t]
        if t==4: base={1:'d8892e',2:'439caa',7:'655e8c'}.get(z,base)
        path('M0 0H256V256H0Z',base)
        dim=mix(base,ink,.15)
        pale=mix(base,second,.24)
        # Bare earth should remain continuous under high-contrast actors.
        # The common variant is deliberately sparse. Paths, landing pads and
        # boss floors use small, habitat-specific fragments instead of stamps.
        if t in (0,1,2,3,6,7):
            dim=mix(base,ink,.105)
            pale=mix(base,second,.125)
        for c in [dim,pale]:
            marks=[]
            for _ in range(5 if t in (0,7) else 7):
                x,y=rng.randrange(6,244),rng.randrange(9,246)
                marks.append(rng.choice([f'M{x} {y}l7 -3l4 4l-6 5Z',
                                         f'M{x} {y}l5 -6l3 4l-2 4Z',
                                         f'M{x} {y}l4 -1l3 3l-7 2Z']))
            path(''.join(marks),c)
        if t in (0,1,2,3,6,7):
            for i in range({0:1,1:3,2:2,3:5,6:3,7:2}[t]):
                start(rng.randint(27,229),rng.randint(27,229),
                      rng.randint(-165,165),round(rng.uniform(.48,.95),2))
                if t==3:
                    path('M-17 5L-9 -4L12 -9L19 4L2 12Z',pale if i%2 else dim)
                elif z==1:
                    path('M-14 0L-7 -12H7L14 0L7 12H-7Z',pale)
                    if i: path('M-9 0L-5 -8H5L9 0L5 8H-5Z',base)
                elif z==2: line('M-17 0Q-9 8 0 0Q9 -8 17 0',pale,4)
                elif z==4: path('M-17 7L-9 -7L12 -11L19 4L2 12Z',dim)
                elif z==6: path('M-12 6L-3 -14L14 -7L10 8L0 15Z',pale)
                elif z==7: line('M-16 7Q0 4 13 -11M-6 -8L3 6',pale,3)
                elif z==3:
                    dot(-6,2,7,pale)
                    dot(6,-6,4,dim)
                elif z==5: path('M-16 1L-5 -12L-1 -6L12 -15L7 4Z',dim)
                else: leaf(pale, dim)
                end()
        elif t==4:
            if z==1:
                path('M6 48C62 9 69 87 152 41C242 3 253 64 224 93C198 134 145 81 135 109C123 144 43 125 6 48ZM62 182Q127 131 214 180Q247 219 174 216Q26 233 62 182Z','bd6f2e')
                for x,y,r in [(53,66,23),(171,88,15),(89,164,21)]:
                    start(x,y)
                    path(polygon(ring(6,r)),'da8c32','efb446',4)
                    end()
            elif z==2:
                for y in (48,137,211):
                    line(f'M21 {y}q25 15 48 0t48 0m24 0q21 -13 40 0t51 1','70c3bd',7)
            elif z==7:
                start(128,128,12,1.65)
                web('a39acc')
                end()
            else:
                for x,y in [(35,39),(164,63),(200,191),(66,159)]:
                    start(x,y,22,.46)
                    spread('M-4 2Q-20 -31 0 -35Q21 -30 4 1Z',pale,5)
                    dot(0,0,9,accent)
                    end()
        elif t==5:
            for i in range(5):
                start(0,51*i)
                path('M2 6L12 1H238L254 7V42L247 49H10L2 44Z','b88958' if i%2 else 'c59567')
                line('M43 19Q90 11 128 20T217 20','a27249',4)
                dot(20,28,6,wall)
                dot(235,28,6,wall)
                end()
        elif t==11:
            for x,y in [(47,46),(121,148),(67,210),(185,86)]:
                line(f'M{x} {y}q17 -12 37 0t24 0','367080',6)
        else:
            # Irregular masses grouped at different centres avoid a box per cell.
            for i,(x,y) in enumerate([[(77,75),(193,108),(103,190)],
                                      [(161,67),(81,132),(181,192)],
                                      [(76,65),(190,84),(151,175),(49,201)]][t-8]):
                r=min(x,y,256-x,256-y)-5
                start(x,y,rng.randrange(360),round(r/65,2))
                cap=mix(base,accent,.15+i*.025)
                if z==1:
                    path(polygon(ring(6,60)),cap,dim,6)
                    path(polygon(ring(6,43)),wall)
                elif z==4:
                    for radius,c in [(64,ink),(57,cap),(43,wall),(37,cap),(23,wall),(17,cap)]:
                        dot(0,0,radius,c)
                elif z in (2,6):
                    path('M-55 -19L-21 -57L36 -40L57 3L31 49L-11 57L-49 27Z',cap,ink,6)
                    path('M-49 -13L-17 -52L-4 -15L39 -28L-23 3L-43 24Z',wall)
                else:
                    path('M-52 -20Q-45 -59 -14 -48Q19 -77 36 -31Q68 -19 54 13Q50 57 13 47Q-13 74 -36 34Q-68 22 -52 -20Z',cap,ink,5)
                    if z==5: path('M-50 11L-26 5L-31 -21L-5 -13L12 -42L24 -15L42 -8L9 -2L-10 17L-6 44Z',wall)
                    else:
                        start(-4,-8,25,1.45)
                        leaf(mix(cap,second,.15),wall)
                        end()
                end()
    else:
        # These are transparent overlays for wall crests, not walkable loot.
        for x,y,a,s in [[(128,128,-8,1.42)],[(91,101,-22,1.08),(178,175,19,.80)],
                        [(123,131,26,1.35)],[(63,151,-33,.7),(164,93,12,1.12),(175,202,19,.5)]][t-12]:
            start(x,y,a,s)
            crest()
            end()
    out.append('</svg>')
    text='\n'.join(out)+'\n'
    ElementTree.fromstring(text)
    return text


def generate():
    tiles=[]
    for z in range(9):
        for t in range(16):
            name=f'grove_{z}_{t}.svg'
            (MAPS/'tiles'/name).write_bytes(art(z,t).encode('ascii'))
            flags={'covers_everything':t<12}
            tile=dict(id=16*z+t, image='tiles/'+name, imagewidth=256, imageheight=256,
                      properties=[dict(name=k,type='bool',value=v) for k,v in flags.items()])
            if 8<=t<=11:
                tile['objectgroup']=dict(id=1,name='collision',type='objectgroup',
                    objects=[dict(id=1,x=0,y=0,width=256,height=256,visible=True,rotation=0)],
                    visible=True,opacity=1,x=0,y=0)
            tiles.append(tile)
    sheet=dict(type='tileset',name='grove_tiles',tilewidth=256,tileheight=256,
               tilecount=len(tiles),columns=0,tiles=tiles)
    (MAPS/'grove_tiles.tsj').write_bytes((json.dumps(sheet,separators=(',',':'))+'\n').encode())


if __name__=='__main__':
    generate()
