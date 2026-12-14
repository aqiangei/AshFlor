"""Draw the four Veil terrain sets and twelve embedded map landmarks.
Run with python scripts/veil_terrain.py. No tile IDs or collision edits.
"""
import json
from pathlib import Path
from random import Random

ROOT = Path(__file__).resolve().parents[1] / 'maps'
# Floor, debris, raised flecks, herb, rock joint, footing, crown, face, accent.
PALETTE = {
    'bio': '5baf88 50a27e 69b98c 82c987 264e4b 356455 497b5e 598955 94bb64',
    'jurassic': '9ab966 8eab58 aac46d 769951 503f35 745443 a37650 b68a5d d8ab71',
    'veil_arctic': 'a3d7e2 91c8db b6e2e9 7bb8d4 36597e 48779e 609cbd 74afcc 98cfdf',
    'veil_void': '493d67 40365d 564672 695587 201b39 30254c 453264 583c75 9764ac',
}


class Drawing:
    def __init__(self, w=256, h=256):
        self.lines = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">']

    def path(self, d, fill, stroke=None, width=3):
        f = '#' + fill if fill else 'none'
        s = f' stroke="#{stroke}" stroke-width="{width}" stroke-linecap="round" stroke-linejoin="round"' if stroke else ''
        self.lines.append(f'<path fill="{f}"{s} d="{d}"/>')

    def group(self, x, y, angle=0, scale=1):
        self.lines.append(f'<g transform="translate({x} {y}) rotate({angle}) scale({scale})">')

    def end(self):
        self.lines.append('</g>')

    def write(self, path):
        path.write_bytes(('\n'.join(self.lines) + '\n</svg>\n').encode())


def frond(im, a, b):
    im.path('M0 33Q-4 5 6-34', None, a, 5)
    im.path('M5-22Q-4-41 15-49Q20-32 5-22ZM2-8Q-13-8-18-29Q0-27 2-8Q6-24 28-23Q18-6 2-8ZM0 7Q-20 8-27-13Q-8-12 0 7Q12-11 32-7Q19 10 0 7ZM0 23Q-21 23-31 4Q-9 3 0 23Q11 6 28 8Q19 27 0 23Z', b, a)


def frost(im, a, b):
    for angle in (0,60,120):
        im.group(0,0,angle)
        im.path('M0-32V32M-10-26L0-17L10-26M-10 26L0 17L10 26', None, a, 5)
        im.end()
    im.path('M0-11L10-5V5L0 11L-10 5V-5Z', b, a)


def cell(im, a, b):
    im.path('M-34 2C-37-18-16-34 2-22C21-10 37-17 36 4C35 29 12 30-4 23Q-30 25-34 2Z', b, a, 5)
    im.path('M-18-1Q-10-15 0-2Q2 12-12 10Q-22 8-18-1ZM13 3Q21-3 22 6Q20 14 13 10Z', a)


def star(im, a, b):
    im.path('M0-40L10-10L31 0L10 10L0 40L-10 10L-31 0L-10-10Z', b, a, 4)
    im.path('M0-16L7 0L0 16L-7 0Z', a)


def floor(kind, i, r, colors):
    im = Drawing()
    g, lo, hi, tint = colors[:4]
    im.path('M0 0H256V256H0Z', g)
    for color in [lo, hi]:
        marks = []
        for _ in range(5):
            x,y = r.randint(14,239), r.randint(14,239)
            marks.append(f'M{x} {y}' + r.choice(['l8 -3l4 6l-9 3Z','l4 -4l6 2l-3 5Z','l-7 5l-4 -4l6 -4Z']))
        im.path(''.join(marks), color)
    if i % 3 != 2:
        im.group(r.randint(54,202),r.randint(54,202),r.randint(-60,60),r.choice([.45,.55,.72]))
        if i%4 in (0,3):
            {'bio':cell,'jurassic':frond,'veil_void':star,'veil_arctic':frost}[kind](im,lo,hi)
        elif kind == 'bio':
            im.path('M-28-14L-12-23L4-14V5L-12 14L-28 5ZM4-14L20-23L36-14V5L20 14L4 5ZM-12 14L4 5L20 14V33L4 42L-12 33Z',None,lo,5)
        elif kind == 'jurassic':
            im.path('M-10 6Q-18-7-30-17Q-25 6-17 14L-9 27L11 25L15 10Q24 4 29-19Q14-9 9 5Q9-23 0-36Q-9-16-10 6Z',lo)
        elif kind == 'veil_arctic':
            im.path('M-51-15L-7-6L-18 6L48 25L-4 3L8-10ZM-4 4L4 29L-10 4Z',lo)
        else:
            im.path('M-45 10L-17-8L9 7L39-24M9 7L-3 34',None,lo,5)
            im.path('M-23-8L-17-16L-11-8L-17 0ZM2 7L9-3L16 7L9 17Z',tint)
        im.end()
    return im


def wall(kind, i, r, colors):
    im = Drawing()
    joint, base, top, face, detail = colors[4:]
    im.path('M0 0H256V256H0Z',joint)
    # Rounded root knots, parallelogram basalt, narrow sheared ice, sandstone.
    shapes = {
        'bio':'M6 45Q7 8 48 6L84 5Q120 4 122 49L120 84Q118 117 85 121L38 120Q3 116 5 78Z',
        'jurassic':'M5 24L23 7L98 5L122 26L119 94L94 120L28 122L5 104Z',
        'veil_arctic':'M6 38L39 5L113 5L122 21L122 80L87 121L15 121L6 110Z',
        'veil_void':'M5 21L25 5L90 5L122 36L122 108L105 122L36 122L5 91Z',
    }
    # Offset seams and occasionally merge adjacent blocks. The outer edge
    # stays opaque even for individual collision tiles.
    for y in (0,128):
        split = r.choice([90,108,136,166,256])
        for x,w in ([(0,256)] if split==256 else [(0,split),(split,256-split)]):
            im.lines.append(f'<g transform="translate({x} {y}) scale({w/128} 1)">')
            im.group(64,64,r.choice([0,180]))
            im.group(-64,-64)
            im.path(shapes[kind],base)
            im.group(3,1,0,.935)
            im.path(shapes[kind],r.choice([top,top,face]))
            im.end()
            if r.randrange(3)==0:
                im.path('M15 68L30 74L49 56L39 77L16 83Z',base)
            im.end()
            im.end()
            im.end()
            im.group(x+w//2,y+64)
            if r.randrange(6)==0:
                im.group(0,0,r.randint(-48,48),.72)
                {'bio':frond,'jurassic':frond,'veil_arctic':frost,'veil_void':star}[kind](im,base,detail)
                im.end()
            im.end()
    return im

def landmark(name, colors):
    im = Drawing(384,208)
    g,lo,hi,tint,ink,base,top,face,accent = colors
    p = im.path
    p('M15 101Q38 49 112 52Q157 9 239 39Q304 29 348 78Q382 123 331 144Q300 187 219 171Q140 201 76 162Q8 152 15 101Z',lo)
    p('M60 106Q90 72 152 75Q224 41 305 85Q347 125 283 135Q244 167 167 142Q67 162 60 106Z',hi)
    if name=='bio':
        for x,y,angle,s in [(103,115,-56,1.2),(248,108,54,1.27),(196,104,-18,1.8),(296,132,92,.81)]:
            im.group(x,y,angle,s)
            frond(im,base,accent)
            im.end()
    elif name=='bio_micro':
        for x,y,angle,s in [(100,99,-30,1.4),(261,117,26,1.65),(184,71,23,1),(155,141,-42,.69),(302,65,-24,.65)]:
            im.group(x,y,angle,s)
            cell(im,base,accent)
            im.end()
    elif name=='bio_lab':
        p('M95 108L165 28H235L297 108L235 165H165Z',g,base,9)
        p('M95 108H297M165 28L146 108L165 165M235 28L257 108L235 165M200 28V165',None,base,7)
        for x,y,a in [(112,105,-43),(253,134,58)]:
            im.group(x,y,a,1.22)
            frond(im,base,accent)
            im.end()
    elif name=='jurassic':
        p('M123 156C42 101 134 2 228 36C316 67 278 167 190 168Q154 169 123 156Z','e0ba81',base,9)
        p('M251 146C292 55 153 24 142 102C134 158 225 159 223 108C221 78 174 81 177 108Q179 123 197 113M121 153L149 126M91 115L141 109M109 65L151 82M162 35L172 66M219 36L210 66M266 65L238 81M275 102L259 106',None,base,7)
    elif name=='jurassic_pangea':
        for x,y,a,s in [(103,109,-25,1.1),(196,83,10,1.55),(280,135,38,.85)]:
            im.group(x,y,a,s)
            p('M-12 2Q-29-20-39-18Q-34 4-19 17L-9 34L12 32L20 15Q37 0 38-19Q20-11 11 2Q11-23 0-38Q-13-21-12 2Z',top,base,5)
            im.end()
    elif name=='jurassic_tectonics':
        p('M28 118L118 89L117 57L231 84L290 48L281 88L356 109L255 111L265 78L231 112L144 82L149 118Z',base)
        p('M100 102L132 89L135 68L230 97L275 66L265 96L321 102L257 101L265 85L233 106L142 77L142 105Z','e79146')
        p('M172 125L193 116L211 143L184 147ZM75 87L68 71L91 69L99 80Z',face,base,5)
    elif name=='veil_arctic':
        p('M61 125L121 61L216 37L310 89L274 141L146 166Z',base,top,9)
        p('M79 123L133 76L212 56L286 93L257 130L144 150Z',top)
        im.group(187,101,16,1.24)
        frost(im,accent,hi)
        im.end()
    elif name=='veil_glacier':
        p('M39 130L123 53L192 43L133 112ZM140 144L221 41L274 55L223 128L182 159ZM245 145L282 76L338 73L302 128Z',top,base,6)
        p('M123 53L192 43L86 106ZM221 41L274 55L168 123ZM282 76L338 73L261 127Z',accent)
    elif name=='veil_polar':
        for x,y,a,s in [(51,102,-12,.80),(76,142,-12,1),(184,159,-12,.68)]:
            im.group(x,y,a,s)
            p('M0 0Q82-55 137-27Q196-5 251-19Q161 14 112-8Q66-19 0 0Z',tint)
            p('M21-14Q90-64 148-32Q188-11 229-24Q180-20 135-43Q92-69 21-14Z',hi)
            im.end()
    elif name=='veil_void':
        for x,y in [(45,126),(72,96),(94,66)]:
            im.group(x,y)
            p('M0 0L65-35L133-14L217-29L159 17L90 28Z',face,base,8)
            p('M0 0L65-35L133-14L217-29L111 4L67-11Z',tint)
            im.end()
    elif name=='veil_astral':
        p('M76 100C76 22 299 22 299 100C299 179 76 179 76 100ZM105 100C105 147 270 147 270 100C270 54 105 54 105 100Z',accent,base,6)
        for x,y,s in [(187,100,1.1),(273,143,.65),(94,66,.47)]:
            im.group(x,y,17,s)
            star(im,base,'ca96ab')
            im.end()
    elif name=='veil_null':
        p('M22 134L134 86L164 37L174 74L249 43L233 95L353 71L230 125L210 174L198 134L94 160L121 115Z',ink,tint,7)
        p('M84 139L193 86L226 70L207 102L286 92L177 137L195 104Z',face)
    else:
        raise ValueError(name)
    return im


def main():
    files = set()
    for j,(kind,palette) in enumerate(PALETTE.items()):
        colors = palette.split()
        ts = kind+'_tiles.tsj'
        tiles = json.loads((ROOT/ts).read_text())['tiles']
        for tile in tiles:
            i = tile['id']
            img = (wall if i>=16 else floor)(kind,i,Random(j*100+i),colors)
            img.write(ROOT/tile['image'])
            files.add(tile['image'])
        for name in {'bio':['bio','bio_micro','bio_lab'],
                     'jurassic':['jurassic','jurassic_pangea','jurassic_tectonics'],
                     'veil_arctic':['veil_arctic','veil_glacier','veil_polar'],
                     'veil_void':['veil_void','veil_null','veil_astral']}[kind]:
            data = json.loads((ROOT/(name+'.tmj')).read_text())
            main_set,marks = data['tilesets']
            assert main_set['source']==ts
            assert {i for l in data['layers'] for i in l.get('data',[]) if i} == set(range(1,33))
            assert any(o.get('gid')==marks['firstgid'] for l in data['layers'] for o in l.get('objects',[]))
            out = json.loads((ROOT/marks['source']).read_text())['tiles'][0]['image']
            landmark(name,colors).write(ROOT/out)
            files.add(out)
    assert len(files)==140
    print('12 maps, 140 tiles,',sum((ROOT/f).stat().st_size for f in files),'bytes')


if __name__ == '__main__':
    main()
