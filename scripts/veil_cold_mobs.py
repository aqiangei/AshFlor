"""Original top-down creatures for the Jurassic and Arctic families."""


def edge(color):
    return ''.join(f'{round(int(color[i:i+2], 16)*.77):02x}' for i in (0, 2, 4))


def ink(color, w=4):
    return f'fill="#{color}" stroke="#{edge(color)}" stroke-width="{w}"'


def p(color, d, w=4):
    return f'<path d="{d}" {ink(color,w)}/>'


def e(color, x, y, r, h=None, w=4):
    return f'<ellipse cx="{x}" cy="{y}" rx="{r}" ry="{h or r}" {ink(color,w)}/>'


def l(color, d, w=5):
    return f'<path d="{d}" fill="none" stroke="#{color}" stroke-width="{w}"/>'


def pair(art):
    return art + '<g transform="translate(0 100) scale(1 -1)">' + art + '</g>'


def radial(n, art):
    return ''.join(f'<g transform="rotate({360*i//n} 50 50)">{art}</g>' for i in range(n))


def swing(art, degrees, duration, x=50, y=50):
    values = ';'.join(f'{d} {x} {y}' for d in degrees)
    return f'<g><animateTransform attributeName="transform" type="rotate" values="{values}" dur="{duration}s" repeatCount="indefinite"/>{art}</g>'


def draw():
    out = {}
    coal, bone, gold = '403c43', 'f1e0b1', 'eea949'
    snow, ice, sea, dusk = 'daeff1', '94d4e1', '5099b6', '485887'

    def add(name, art):
        walk = 'data-motion="walk" ' if '<animate' in art and name != 'snowstorm' else ''
        out[region + name] = (f'<svg {walk}xmlns="http://www.w3.org/2000/svg" width="100" height="100" '
                              'viewBox="0 0 100 100" stroke-linecap="round" stroke-linejoin="round">'
                              + art + '</svg>')

    def eyes(x, y, size=3):
        return pair(e(coal,x,y,size,w=2))

    region = 'jurassic_'
    add('dodo', pair(p(bone,'M36 48L12 27L10 43L5 50H37Z')) +
        e('87aabe',42,50,29,33) + pair(p('7194a8','M56 30Q45 6 18 19L29 25L20 30Q49 43 56 30Z')) +
        e('b3c0bd',64,50,19,22) + p(gold,'M72 40Q96 36 95 55L89 61L86 56H72Z') + eyes(64,37,4))
    add('stegosaurus', pair(e('709d5e',38,24,8,10)+e('709d5e',65,28,7,9)) +
        p('82b776','M5 50Q20 46 29 34Q53 12 75 34L90 39Q101 50 90 61L75 66Q53 88 29 66Q20 54 5 50Z') +
        pair(l(bone,'M17 49L11 38M26 46L23 33',4)+
             p('c56347','M28 45L34 31L43 39L41 46ZM42 39L49 20L60 35L57 44L46 45ZM60 42L66 28L73 42L68 47Z',3)) + eyes(83,42))
    add('raptor', pair(p('886244','M39 44L25 22L40 13L48 20L39 24L51 37ZM55 37L62 19L79 23L66 26L65 42Z')) +
        p('ce9951','M5 57Q12 38 40 32Q52 27 69 35L89 39Q100 50 89 61L71 63Q47 75 30 61Q16 52 5 57Z') +
        pair(p('a14a37','M73 39L50 22L54 34L40 28L50 43Z',3)) + l('916139','M34 39L42 46M25 44L30 49',4)+eyes(77,42))
    add('pteranodon', pair(p('a97db0','M49 44L26 10L73 5L64 14L69 19L62 22L59 45Z') +
        l('77537b','M34 14L53 17L55 39',4)) +
        p('795785','M10 50L48 35Q72 32 72 50Q72 68 48 65Z') +
        p(gold,'M65 41L96 50L65 59Z')+eyes(59,42))
    add('tyrannosaurus', pair(p('954937','M36 43L22 25L37 11L48 14L43 24L54 37Z') +
        l('934837','M53 36L59 21L65 22',6)) +
        p('be6747','M4 50L31 32Q48 23 70 38V62Q48 77 31 68Z') +
        pair(l('924432','M37 33L41 43M25 39L28 45',5)+p(bone,'M69 32L75 21L79 30L86 24L90 36Z',3))+
        p('ce7351','M53 35L62 23L79 31L92 32Q99 50 92 68L79 69L62 77L53 65Z')+
        pair(l('743e33','M56 38L69 34',5))+eyes(66,39,4)+eyes(87,43,2))
    add('fossil',p('99816b','M8 36L23 15L55 7L83 21L94 50L74 85L38 94L10 73Z')+
        l(bone,'M77 36Q62 15 37 30Q14 48 38 70Q61 88 73 60Q78 42 59 41Q42 41 48 55L57 56',9)+
        l('ad8d66','M46 22L51 32M23 43L34 46M34 75L41 66M64 79L59 69',3))
    add('acid_bubble',e('8eb954',50,50,43,w=6)+e('b4d34f',46,55,21)+e('6a963a',70,31,9)+e('689c49',29,28,6))
    add('ankylosaurus',l('867157','M15 50H44',13)+p('988166','M4 40L15 33L23 42V58L15 67L4 60Z')+
        e('a08a66',81,50,14,17)+eyes(86,42)+pair(p(bone,'M27 42L19 23L37 30L42 12L54 26L66 16L71 31L83 25L78 42Z'))+
        e('8a7054',51,50,28,27)+pair(p('b19773','M34 39L43 30L51 39L46 46H36ZM53 38L60 30L70 40L67 46H56Z',3))+e('d8bc84',51,50,7,w=3))
    add('bush',radial(6,p('559259','M49 54Q17 40 31 12L41 21L51 6Q70 19 49 54Z'))+
        radial(4,p('8eb95b','M50 54L36 39L47 24L57 40Z'))+e('df8950',50,50,8))
    add('elasmosaurus',pair(p('538eac','M26 47L10 19Q26 17 41 36L53 33Q66 8 84 10L66 41Z'))+
        p('70b4b8','M5 50Q28 23 54 36Q66 45 78 40Q96 33 96 50Q96 67 78 60Q66 55 54 64Q28 77 5 50Z')+
        l('397e99','M25 50H59',6)+eyes(83,43))
    add('fern',radial(5,p('75aa4e','M49 52L32 31L43 33L32 17L44 22L49 5L61 22L56 33L65 30L57 48Z')+
        l('547e42','M49 48L50 25',4))+e('b9c96e',50,50,9))
    add('diplodocus',pair(e('729555',32,28,8,10)+e('729555',55,30,8,11))+
        p('9bb65b','M5 66Q8 34 36 28Q56 23 66 38Q72 44 79 37Q96 26 96 43Q96 57 83 55Q75 54 65 62Q45 83 24 64Q16 55 5 66Z')+
        l('688e49','M22 48Q37 36 56 47L64 51',6)+e('bad47c',42,55,7,w=3)+e(coal,85,39,2,w=2)+e(coal,85,48,2,w=2))
    add('meteor',p('db6841','M4 46L24 43L8 17L47 28L72 10L70 39L87 66L62 90L27 82L10 67L30 61Z')+
        p('78584d','M29 51L43 27L73 25L93 49L86 75L65 86L39 76Z')+e('503e40',54,47,9)+e('54423a',73,65,6))
    add('nigersaurus',pair(e('a58560',37,26,11,9)+e('a58560',62,29,10,8))+
        p('c09e70','M5 50L31 29Q57 18 74 42V58Q57 82 31 71Z')+
        pair(l('916a49','M33 33L39 43M45 29L52 41',5))+
        p('cab287','M64 42L83 26Q97 21 94 50Q97 79 83 74L64 58Z')+l(bone,'M87 34V66',6)+eyes(74,41))
    add('volcano',p('704b42','M4 48L18 24L44 7L73 13L95 49L81 77L52 94L19 82Z')+
        radial(3,p('ac5440','M50 55L27 29L41 30L45 14L66 28L70 44Z',3)+l('ed8139','M44 45L51 35L48 24',5))+
        e('702f32',50,50,20)+e('f28c3c',50,50,12))

    region = 'arctic_'
    legs = pair(l(dusk,'M38 40L24 13L10 19M53 36L47 11L37 6M63 38L71 16L83 12M72 43L86 31L94 35',6))
    fangs = pair(p(snow,'M78 42L95 48L88 36Z',3))
    def scuttle():
        return swing(legs, [0,5,0,-5,0],6.2832)
    add('centipede_body',pair(l(sea,'M54 31L44 12L25 9M70 27L65 14',7))+
        e(ice,50,50,32,34)+pair(p('70acc4','M43 30L29 39L50 44L68 29L51 35Z',3)))
    add('centipede',pair(l(dusk,'M51 36L70 12L88 14',5)+p(snow,'M60 35L85 27L94 45L76 42Z'))+
        e(ice,44,50,37,35)+pair(p(sea,'M12 39L28 21L46 20L24 41Z',3))+eyes(62,36,5))
    add('spider_cave',p(sea,'M7 58L15 29L39 8L67 14L93 41L85 79L46 92L13 77Z')+
        e('394861',51,53,30)+p(snow,'M11 40L19 22L44 10L72 16L90 36L69 31L61 50L53 29L35 32L29 48L25 36Z')+
        l(ice,'M16 71L39 65L58 74L85 68M39 65L44 88M58 74L67 86',4))
    add('spider',scuttle()+fangs+e('657aaa',36,50,28,27)+e(ice,67,50,18,20)+
        p(snow,'M15 50L32 34L44 50L32 66Z',3)+eyes(74,42,4))
    for name,base,blade in [('frost_digger',sea,ice),('spider_digger','725d91','c4b0e0')]:
        rotor=radial(6,p(blade,'M39 32L46 6L62 11L53 17L55 31Z'))
        hub=e(base,50,50,30)
        if name=='spider_digger':
            hub+=pair(l('443c65','M46 43L37 32L43 27M57 44L63 33L71 33',4))+e('403752',47,50,13)+eyes(59,45,3)
        else:
            hub+=p(snow,'M29 50L50 28L71 50L50 72Z')+e(sea,50,50,8)
        add(name,swing(rotor,[0,90,180,270,360],6.2832)+hub)
    add('ice_cube',p('84b7d2','M9 26L31 8H89V71L69 92H9Z')+
        p(ice,'M9 26H69V92H9Z')+l('6397b8','M70 25L89 8',4)+p(snow,'M32 29L45 46L37 53L51 76L28 56L35 45L24 29Z',3))
    add('ice_dragon',pair(p(dusk,'M28 44L8 17L27 23L32 6L60 13L65 36Z')+
        p(ice,'M35 42L18 24L33 31L35 13L58 18L55 38Z',3)+p(snow,'M60 41L54 21L80 38Z'))+
        p(sea,'M5 50L32 35L68 36L92 42L96 50L92 58L68 64L32 65Z')+
        p(ice,'M22 50L36 42L50 50L36 58Z',3)+pair(l(snow,'M56 35L71 43',4))+eyes(75,42,3))
    add('ice_hornet',swing(pair(l(dusk,'M72 43Q83 29 94 32',4))+
        pair(p(snow,'M62 41Q24 36 19 7Q54 6 62 41Z'))+
        p(ice,'M4 50L33 29H65Q93 50 65 71H33Z')+l(dusk,'M34 33V67M49 33V67',7)+
        p(sea,'M62 34L85 38L79 50L85 62L62 66Z')+eyes(70,43,3),[0,5,0,-5,0],6.2832))
    add('igloo',e(snow,45,50,39)+l('a4c4d2','M12 31H75M12 69H75M30 16V31M30 69V84M51 31V69M9 50H56',4)+
        p(ice,'M59 30H84Q101 50 84 70H59Q46 50 59 30Z')+e(dusk,84,50,8,16))
    add('nuke',pair(p('ad5458','M9 42V16L34 31L42 44Z'))+
        p('768fa6','M20 28H65Q94 30 95 50Q94 70 65 72H20Z')+
        p('cd6658','M72 30Q94 34 95 50Q94 66 72 70Z')+l(dusk,'M28 31V69',6)+e(gold,50,50,15)+
        radial(3,p(coal,'M50 47L45 39H55Z',2)))
    add('snowbush',radial(5,p('57968c','M50 50L32 28L41 27L43 7L60 19L63 42Z'))+
        radial(4,e(snow,50,30,16,13))+e('b1d8e5',49,50,21)+e('c46358',42,48,6,w=3)+e('c46358',56,56,6,w=3))
    add('snowman',pair(l('8a6555','M51 37L48 9M48 21L35 14',6))+
        e('bddbe5',36,50,30,32)+l('bd4e50','M49 26V74L36 81',9)+e(snow,66,50,21,23)+
        p('e38a41','M73 45L95 50L73 55Z',3)+eyes(67,40,3)+e(coal,21,50,4,w=2)+e(coal,35,50,4,w=2))
    add('snowstorm',swing(radial(3,p(ice,'M51 40Q31 16 9 42Q20 2 55 15L66 32Z')+
        l(snow,'M51 30Q31 16 15 35',5)),[0,90,180,270,360],4)+e(sea,50,50,16)+e(snow,50,50,8))
    add('spider_yoba',scuttle()+fangs+e('8d75b7',38,50,30,29)+
        pair(p('c3acdb','M21 46L15 28L38 38L50 24L55 46Z',3))+
        e(dusk,67,50,18,18)+e(gold,66,50,11)+e(coal,68,50,4,7,w=2))
    add('stalagmite',p('679aba','M7 66L23 27L45 57L69 34L82 21L93 66L68 88H28Z')+
        p(ice,'M25 68L48 6L63 32L72 70L49 91Z')+l('76acc8','M48 12L51 63L70 69M51 63L28 68M51 63L49 88',4))
    add('tick',pair(l(dusk,'M52 40L40 12M61 38L64 12M69 42L85 24',7))+
        pair(swing(p(snow,'M81 42L95 48L88 36Z',3),[0,-12,0,12,0],6.2832,81,42))+e('5e83ab',66,50,18,20)+e('79bcd4',36,50,29,32)+
        pair(p('527b9f','M26 30L49 32L56 45L42 39Z',3))+eyes(74,43))
    return out
