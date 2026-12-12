"""Regenerate the Canopy bestiary and exact loot tables without rewriting unrelated records."""
import json
from pathlib import Path
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[1]
INK = '414046'


def ink(colour):
    return ''.join('%02x' % (int(colour[i:i+2], 16)*4//5) for i in (0, 2, 4))


def shape(tag, attrs, colour, width=5, outline=None):
    fill = '#' + colour if colour else 'none'
    return (f'<{tag} {attrs} fill="{fill}" stroke="#{outline or ink(colour)}" '
            f'stroke-width="{width}" stroke-linecap="round" stroke-linejoin="round"/>')


def oval(c, rx, ry=None, x=50, y=50, w=5):
    return shape('ellipse', f'cx="{x}" cy="{y}" rx="{rx}" ry="{ry or rx}"', c, w)


def path(c, d):
    return shape('path', f'd="{d}"', c)


def line(d, c=INK, w=5):
    return shape('path', f'd="{d}"', '', w, c)


def art(i, c):
    feel = line('M73 44 Q86 29 95 32 M73 56 Q86 71 95 68')
    legs = line('M32 37 L20 15 M32 63 L20 85 M52 37 L52 10 M52 63 L52 90 M65 37 L81 16 M65 63 L81 84', INK, 7)
    wing = 'fff2ca'
    bark = '96613e'
    if i == 11:
        return (feel + path(INK, 'M23 43 L5 50 L23 57 Z') + oval(c, 33, 31, 48)
                + line('M40 23 V77 M58 23 V77', '735334', 9)
                + oval(wing, 13, 10, 34, 22) + oval(wing, 13, 10, 34, 78))
    if i == 12:
        return (feel + oval(INK, 11, 11, 79) +
                path(c,'M8 50 Q42 -6 80 50 Q42 106 8 50 Z') + line('M9 50 Q36 44 78 50', ink(c)))
    if i == 13:
        return (oval(wing,20,15,39,25)+oval(wing,20,15,39,75)+feel+oval(c,32,21)
                + oval('f8cf5e',12,12,31,50,3))
    if i == 14:
        return (path(c,'M8 42 Q2 17 29 21 Q50 -8 66 20 Q98 15 88 45 Q109 67 79 73 Q65 104 40 84 Q8 95 14 64 Q0 57 8 42 Z')
                +oval(bark,25)+oval('e2af62',15)+oval(bark,5))
    if i == 21:
        return (feel + oval('a47449',43,21)+oval(c,34,34,43)
                +line('M44 50 C38 58 27 42 42 39 C62 34 67 63 47 69 C29 75 15 62 15 48',ink(c)))
    if i == 22:
        return (oval(c,14,23,25,27)+oval(c,14,23,25,73)+oval(c,34,28)
                +oval(c,19,26,73)+oval('b4d779',12,8,42))
    if i == 23:
        return (path('c9eeee','M50 46 Q13 7 44 9 L60 40 Q69 -2 82 10 Q95 26 64 50 Q95 74 82 90 Q69 102 60 60 L44 91 Q13 93 50 54 Z')
                +line('M10 50 H69',ink(c),13)+oval(c,20,14,62)+oval(c,11,11,84))
    if i == 24:
        return (legs+path(c,'M6 50 L31 34 L15 16 Q54 16 77 50 Q54 84 15 84 L31 66 Z')
                +oval('ab7d4e',26,13,68))
    if i == 31:
        return (feel + path(c,'M6 50 L29 39 L22 16 L48 27 L60 9 L78 50 L60 91 L48 73 L22 84 L29 61 Z')
                +line('M20 50 H78',ink(c)))
    if i == 32:
        return (line('M25 49 L13 28 L26 14 M25 51 L13 72 L26 86 M47 49 L39 20 M47 51 L39 80 M68 49 L75 28 L91 26 M68 51 L75 72 L91 74',ink(c),6)
                +feel+oval(c,35,9,41)+oval(c,10,10,79))
    if i == 33:
        return (path('774833','M61 46 Q73 10 95 30 Q78 30 77 50 Q78 70 95 70 Q73 90 61 54 Z')
                +oval('784633',17,22,60)+oval(c,26,29,32)+line('M7 50 H57',ink(c)))
    if i == 34:
        return (legs+oval('783f2c',19,27,73)+oval(c,31,36,39)
                +path('ffba4a','M17 50 L35 41 L43 25 L55 50 L43 75 L35 59 Z'))
    if i == 41:
        return (path(c,'M95 50 L63 63 L63 93 L42 70 L11 78 L27 50 L11 22 L42 30 L63 7 L63 37 Z')
                +oval('ffe0a0',11))
    if i == 42:
        return (path(c,'M88 50 L48 91 Q29 98 28 76 Q4 77 15 53 Q2 37 23 29 Q23 6 43 13 Z')
                +line('M76 50 L28 34 M76 50 L24 56 M76 50 L39 78',ink(c),4)+oval('fff2df',14,14,73))
    if i == 43:
        return (feel+path(c,'M8 30 L30 45 L8 68 L39 59 Q58 88 85 59 Q95 19 36 40 Z')
                +line('M42 40 L36 57 M58 36 L51 65',ink(c),4))
    if i == 44:
        return (legs+oval(c,30,28,42)+path(c,'M53 36 Q54 8 89 14 L75 23 L94 32 Q81 48 53 36 Z M53 64 Q54 92 89 86 L75 77 L94 68 Q81 52 53 64 Z'))
    if i == 51:
        return (feel+path(c,'M50 50 Q-7 35 22 22 Q29 14 43 26 Q79 -14 80 20 L68 50 L80 80 Q79 114 43 74 Q29 86 22 78 Q-7 65 50 50 Z')
                +oval('fceabe',7,7,61,24,3)+oval('fceabe',7,7,61,76,3)+oval('55547a',26,9,56))
    if i == 52:
        return (path(c,'M55 50 Q82 23 73 6 Q41 6 17 25 Q33 25 32 37 Q48 33 49 50 Q48 67 32 63 Q33 75 17 75 Q41 94 73 94 Q82 77 55 50 Z')
                +oval('534567',24,15,56)+path('dbcfe9','M71 37 L89 40 L74 45 Z M71 63 L89 60 L74 55 Z'))
    if i == 53:
        return (legs+line('M34 41 L9 30 M34 59 L9 70',INK,7)+oval(INK,17,17,69)
                +oval(c,28,28,41)+path('e1cdf8','M27 50 L41 34 L55 50 L41 66 Z'))
    if i == 54:
        return (path(c,'M7 50 L29 33 L26 9 L56 24 L73 12 L71 32 L94 50 L71 68 L73 88 L56 76 L26 91 L29 67 Z')
                +path('b4a4ef','M23 50 L50 27 L79 50 L50 73 Z')+oval('eadeff',10))
    if i == 61:
        return (feel+path('76b358','M11 50 Q3 10 48 27 L48 73 Q3 90 11 50 Z')
                +path(c,'M27 50 Q39 -1 67 28 Q98 50 67 72 Q39 101 27 50 Z')
                +line('M29 50 H67',ink(c)))
    if i == 62:
        return (legs+oval(c,35)+path('93bd52','M21 29 Q13 4 51 7 Q50 33 21 29 Z')
                +oval('76466e',10,10,66))
    if i == 63:
        return (line('M12 54 Q27 20 48 47 T86 45',ink(c),24)
                +path(c,'M14 49 L10 17 L38 33 L58 16 L61 46 L86 32 L89 67 L69 60 L54 85 L42 53 L20 72 Z'))
    if i == 64:
        return (path(c,'M7 50 L35 34 L17 11 L46 19 L54 5 L84 35 L94 50 L84 65 L54 95 L46 81 L17 89 L35 66 Z')
                +oval('f8d46c',26,27,56)+path('944d81','M38 50 L55 29 L72 50 L55 71 Z'))
    raise ValueError(i)

# English, Chinese, body pigment, hp, damage, size, drift, pursuit, sense radius, behaviour
SPEC = [
    ('Nectar Bee','蜜针蜂','ffd461',36,11,.88,.10,.65,130,'buzz'),
    ('Twin Weevil','双芽象甲','99bf55',57,9,1,.19,.73,220,'hop'),
    ('Pollen Fly','金粉蝇','e4a74c',40,13,.83,.24,.85,320,'buzz'),
    ('Amberheart','蜜心树王','77b65a',270,18,1.78,.16,.50,470,'pull'),
    ('Mirror Snail','镜沼蜗牛','efca89',86,8,1.04,.10,.40,125,'hop'),
    ('Bog Hopper','青舌蛙','69b17a',61,14,1.06,.32,.84,250,'hop'),
    ('Glass Skimmer','镜翅蜓','409eac',42,15,.86,.27,.94,350,'buzz'),
    ('Reed Lord','苇穗领主','a5be67',305,21,1.75,.31,.83,410,'sidestep'),
    ('Maple Mite','赤枫螨','ed8d3c',50,12,.85,.13,.76,150,'glide'),
    ('Forkwalker','交枝竹节虫','ae7543',62,15,1,.24,.82,270,'sidestep'),
    ('Copper Stag','铜锹甲','d37331',98,21,1.22,.30,.77,325,'hop'),
    ('Sap Regent','枫糖甲王','ce4e37',340,24,1.83,.26,.67,455,'blink'),
    ('Tide Star','潮星','f48b72',66,14,1.05,.13,.5,120,'glide'),
    ('Pearl Fan','珠甲扇贝','b6a4e2',102,15,1.12,.14,.65,240,'hop'),
    ('Eddy Shrimp','涡刺虾','f68c56',48,22,.92,.32,1.02,340,'sidestep'),
    ('Reef Breaker','赤螯蟹王','df513e',360,27,1.86,.35,1.04,460,'sidestep'),
    ('Dusk Moth','月翅蛾','838acf',54,17,1,.13,.78,150,'buzz'),
    ('Grotto Bat','夜牙蝠','8367ab',62,19,.95,.28,1,270,'buzz'),
    ('Silk Prism','晶丝蛛','9965ca',75,20,1.11,.29,.89,340,'web'),
    ('Star Geode','星簇晶王','825ac6',380,25,1.78,.20,.68,440,'push'),
    ('Dawn Bud','初绽花虫','ed9cab',69,18,.94,.18,.72,145,'glide'),
    ('Dusk Plum','暮果甲','a45b97',95,21,1.09,.26,.81,260,'sidestep'),
    ('Briar Coil','棘藤虫','75a556',84,24,1.12,.28,.88,350,'venom'),
    ('Diadem','天冠花皇','d9799d',425,30,1.85,.28,.79,490,'blink'),
]
TRAITS = {
    'buzz': dict(bee_ai='always'),
    'glide': dict(bee_ai='idle'),
    'hop': dict(gardn_ai=True),
    'pull': dict(gardn_ai=True, gravityForce=145, gravityRadius=310),
    'push': dict(gardn_ai=True, gravityForce=-125, gravityRadius=290),
    'sidestep': dict(crab_ai=True),
    'blink': dict(gardn_ai=True, blinkMillis=4800),
    'venom': dict(gardn_ai=True, poison=.005, poisonDuration=1600),
    'web': dict(gardn_ai=True, web=dict(intervalMs=15000, lifetimeMs=3200,
                                        radiusScale=1.25, slowFactor=.75, minRarity='rare')),
}


def append(file, entries):
    # The staged hash includes line endings. Preserve all original rows byte for byte.
    raw = file.read_bytes()
    eol = b'\r\n' if b'\r\n' in raw else b'\n'
    # The handcrafted Grove owns both its new species and the four
    # original inhabitants once grove_ecology.py has run.
    if b'"grove_dewbug"' in raw:
        existing = json.loads(raw)
        keys = list(existing)
        entries.update({k:existing[k] for k in keys[keys.index('canopy_1_1'):]})
    head = raw.partition(b','+eol+b'  "canopy_1_1":')[0]
    if head == raw:
        head = raw.rstrip()[:-1].rstrip()
    result = head + b',' + json.dumps(entries, ensure_ascii=False, indent=2)[1:].encode().replace(b'\n',eol)+eol
    old = json.loads(raw)
    assert json.loads(result) == {**old, **entries}
    file.write_bytes(result)


def generate():
    mobfile = ROOT/'data/mobs.json'
    dropfile = ROOT/'data/mob_drops.json'
    xp = json.loads(mobfile.read_bytes())['ladybug']['xp']
    rates = json.loads(dropfile.read_bytes())['ladybug']['drops'][0]['rarityChances']
    mobs, drops, names = {}, {}, {}
    assert len(SPEC) == 24
    for n, (name, zh, colour, hp, dmg, size, speed, chase, radius, behaviour) in enumerate(SPEC):
        realm, slot = n//4+1, n%4+1
        key = f'canopy_{realm}_{slot}'
        svg = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100">'
               + art(10*realm+slot, colour) + '</svg>')
        ElementTree.fromstring(svg)
        names[key] = zh
        # Higher tiers already scale collision and painted radii together.
        # Limit screen coverage in late habitats without shrinking early mobs.
        size = round(size * (1, 1, .92, .72, .52, .36)[realm-1], 3)
        mobs[key] = dict(name=name, zh=zh, health=hp, damage=dmg, size=size, speed=speed,
                         chase_speed=chase, range=radius, cooldown=2000, color='#'+colour,
                         xp={k:max(1, int(v*(.55,.7,.8,2.5)[slot-1])) for k,v in xp.items()},
                         ai_type=('passive','neutral','hostile','hostile')[slot-1],
                         noEggDrop=True, image=svg, **TRAITS[behaviour])
        rows = []
        targets = [(slot,(48,55,65,100)[slot-1])]
        if slot == 4:
            targets.extend((i,18) for i in (1,2,3))
        for target, pct in targets:
            tiers = [[[tier,round(weight*pct/100,8)] for tier,weight in row] for row in rates]
            rows.append(dict(type='petal', itemType=f'bud_{realm}_{target}', rarity='common',
                             probability=1, minQuantity=1, maxQuantity=1, rollGroup=0, rarityChances=tiers))
        drops[key] = dict(referenceMob=name, autoEggDrops=False, drops=rows)
    append(mobfile,mobs)
    append(dropfile,drops)
    (ROOT/'scripts/canopy_mob_names.json').write_bytes((json.dumps(names, ensure_ascii=False, indent=2)+'\n').encode())


if __name__ == '__main__':
    generate()
