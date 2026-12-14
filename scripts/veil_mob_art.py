"""Generate original flat vector art for the four Veil families."""
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ink, deep, cream, gold, teal, red = '393448','252236','f6dfa9','edaf4e','69c8b3','d85a59'


def style(c, edge=None, w=5):
    if c and not edge:
        edge = ''.join('%02x' % int(x*.69) for x in bytes.fromhex(c))
    fill = '#'+c if c else 'none'
    return f'fill="{fill}" stroke="#{edge}" stroke-width="{w}" stroke-linejoin="round" stroke-linecap="round"'


def path(d, c, edge=None, w=5):
    return f'<path d="M{d}" {style(c,edge,w)}/>'


def line(d, c=ink, w=5):
    return path(d,None,c,w)


def oval(x,y,r,c,h=None,edge=None,w=5):
    return f'<ellipse cx="{x}" cy="{y}" rx="{r}" ry="{h or r}" {style(c,edge,w)}/>'


def dot(x,y,r,c=ink):
    return oval(x,y,r,c,w=0)


def rot(a,s):
    return f'<g transform="rotate({a} 50 50)">{s}</g>'


def fan(n,s):
    return ''.join(rot(i*360//n,s) for i in range(n))


def pair(s):
    return s+'<g transform="translate(100 0) scale(-1 1)">'+s+'</g>'


def walk(s):
    values=';'.join(f'{a} 50 50' for a in range(0,361,45))
    return f'<g><animateTransform attributeName="transform" type="rotate" values="{values}" dur="6.28s" repeatCount="indefinite"/>{s}</g>'


def svg(s):
    motion = ' data-motion="walk"' if '<animate' in s else ''
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100"{motion}>{s}</svg>'


def draw():
    v,b={},{}
    eyes=pair(oval(36,48,5,deep,8,w=0))
    face=pair(line('38 30Q34 10 22 13',ink,6)+dot(21,13,5,ink))+path('50 91Q13 71 12 43C10 4 90 4 88 43Q87 71 50 91Z','95cb65')+pair(path('42 63Q20 62 23 39Q43 41 42 63Z',ink,deep,3))+line('45 73Q50 77 55 73','507748',3)
    v['alien']=face
    v['alien_digger']=walk(fan(8,path('38 20L45 5L60 5L63 24Z','64577d')))+oval(50,50,37,'393747')+oval(50,50,28,'99cc66')+oval(50,47,13,cream)+oval(50,47,5,deep,9,w=0)+line('43 67Q50 71 57 67','477743',3)
    wing=path('35 40Q18 41 5 21Q2 42 12 50L6 48Q9 62 20 65L14 65Q19 78 39 71Z','f3dfaa','be914c',4)
    eye=path('23 51Q50 19 77 51Q50 82 23 51Z',cream,ink,4)+oval(50,51,12,teal,w=3)+dot(50,51,6,deep)
    v['angel']=pair(wing)+oval(50,14,19,gold,7,w=4)+oval(50,52,29,'d99746')+eye
    for k,c,d,r in [('black_hole',deep,'674470','db7054'),('white_hole','fff0c4','6491ac','77d2d0')]:
        v[k]=rot(-16,oval(50,51,46,r,16,d,4)+oval(50,50,32,c,edge=d)+line('5 50Q10 73 95 52',d,12)+line('5 50Q10 73 95 52',r,5))
    v['cicada_3301']=pair(path('46 38Q28 7 6 14Q6 50 37 57L9 72Q18 91 45 70Z','827a9e',ink)+line('15 24L39 47M21 72L41 62',ink,4))+path('50 93Q17 51 50 28Q83 51 50 93Z','49425c')+line('39 60H61M43 72H57','b7a1bf',5)+oval(50,32,20,'645678',15)+pair(dot(34,28,6,gold))
    v['eye']=path('7 88L15 39H85L93 88Z','514562')+line('24 80L27 53M76 80L73 53',ink,6)+path('9 39Q50 -23 91 39Q50 101 9 39Z','df6547','97423d')+oval(50,39,15,gold,22)+oval(50,39,5,deep,17,w=0)
    v['ghost']=path('10 83Q6 8 50 8Q94 8 90 83Q83 96 71 79Q60 99 50 81Q39 99 29 79Q15 96 10 83Z','e6cb78')+eyes+oval(50,66,4,'a37744',6,w=0)
    v['grave_digger']=walk(fan(6,path('30 18L44 6H61L70 19L54 33Z','837a82',ink)))+oval(50,50,36,'5f596a')+path('39 77V68C8 47 34 23 50 24C66 23 92 47 61 68V77Z','ded2af')+pair(dot(39,50,7))+line('50 70V76',ink,4)
    v['gravestone']=path('18 86L14 32L29 13L57 8L84 25L80 86Z','a590a1')+path('35 30L53 25L68 35L65 68H35Z','756579',w=4)+line('50 37V56M42 44H58','d7c6be',5)+path('8 90L15 77H85L92 90Z','807484')
    v['illuminati']=path('5 83L50 7L95 83Z','dcaa54')+line('27 73H73M50 23V28','95633e',4)+eye
    v['momy']=pair(line('42 23Q37 7 30 8M32 28Q19 13 13 22'))+path('12 51L21 25L49 18L76 25L89 55L68 82L50 93L29 82Z','b68067')+pair(oval(34,47,15,cream,edge='6f4a45')+dot(34,47,7))+line('34 68L50 78L66 68','5a3e41',6)
    v['rain_frog']=pair(oval(21,68,14,'877b60',19))+oval(50,58,39,'b1a771',32)+pair(oval(28,30,16,'c1b57e')+oval(28,29,9,ink,5,w=0)+dot(24,58,5,'827455'))+line('36 64Q50 52 64 64','695748',5)
    v['tesla_coil']=oval(50,81,25,'65546d',11)+path('39 80L35 33H65L61 80Z','a85245')+line('34 61L66 68M34 48L66 55','efaa52',6)+oval(50,30,39,'7bbaba',17,'3d6475')+line('53 7L34 33H51L45 51L66 24H49Z','d0f2d3',5)
    v['troll']=pair(path('13 46L6 13L35 29Z','797486'))+path('9 42Q50 -17 91 42L74 81L50 94L26 81Z','aba7ab')+pair(path('22 34L43 40L38 49L25 47Z',deep,w=3))+path('21 55Q50 71 79 54Q54 108 21 55Z',cream,ink,4)+line('40 64L42 73M59 63L58 73',ink,3)
    v['ufo']=oval(50,60,31,'615470',25)+oval(50,49,29,'71bdbd',32)+oval(50,57,45,'867994',17)+''.join(dot(x,y,5,gold) for x,y in [(17,55),(38,60),(62,60),(83,55)])
    v['unabomber']=path('10 72L14 31L50 6L86 31L90 72L50 94Z','3c5961')+path('24 41L50 25L76 41L70 73L50 83L30 73Z','c68f60')+pair(path('20 42H47Q47 68 25 55Z',ink,w=4))+line('41 69Q50 64 59 69',ink,5)
    v['zatan']=pair(path('32 43Q3 36 8 10Q19 28 38 22Z','b44448')+path('25 47L4 59L8 84L23 72L35 84Z','903b51'))+oval(50,12,19,'d4544a',6,w=4)+path('20 44L36 25H64L80 44L74 75L50 93L26 75Z','514256')+pair(path('27 43L47 52L40 62L31 60Z','ff7a4d','a43841',3)+path('35 67L42 78L46 68Z',cream,w=2))
    b['atom']=fan(3,oval(50,50,19,None,45,'447981',5)+dot(50,6,6,teal))+oval(50,50,13,'ed8053')
    b['bacteria']=rot(-24,fan(2,line('30 33Q18 19 33 10M50 33Q37 19 53 10M70 33Q60 19 73 12','436d51',6))+path('28 28H72C102 28 102 72 72 72H28C-2 72 -2 28 28 28Z','78be64')+line('28 51Q37 36 49 51T72 49','437850',7))
    b['bacteriophage']=pair(line('45 62L22 54L7 77M50 62L32 71L29 92',ink,5))+line('50 37V69','a55f46',12)+path('50 6L75 20L71 45L50 55L29 45L25 20Z','d57a45')+line('29 22L50 31L71 22M50 31V51','994f39',4)
    b['barrel']=path('17 24L24 84Q50 98 76 84L83 24Z','7ca84b')+oval(50,25,33,'b5ce58',14)+oval(50,25,21,'668d45',6,w=0)+line('21 69Q50 80 79 69','446342',7)+path('50 43Q29 66 50 66Q71 66 50 43Z','deea71',w=3)
    b['biologist']=path('13 68Q6 15 50 8Q94 15 87 68L65 91H35Z','82aa9a')+oval(50,47,32,'eee2c3',29)+line('18 39H82',ink,6)+pair(oval(34,43,13,'76babc',edge=ink,w=4))+path('36 64L50 58L64 64V78H36Z','55797d',w=4)
    b['cancer']=fan(6,oval(50,27,18,'ca6865',19))+oval(50,50,33,'e28874',w=0)+oval(43,44,14,'ad535c')+oval(65,61,10,'be5964',w=4)+dot(34,71,6,'b75b5d')
    b['parasite']=path('66 39L91 32L81 49L94 62L67 63Z','bb8b6b')+path('19 34Q46 30 70 36L70 64Q44 70 19 66C1 65 1 36 19 34Z','d8d4a2')+line('30 35Q22 50 30 65M48 35Q40 50 48 65','9f946e',4)+dot(60,47,4)
    b['red_blood_cell']=rot(-26,oval(50,50,44,'d9574e',37)+oval(50,50,24,'b13f42',16,'a4393b',4))
    b['stem_cell']=path('8 42Q9 16 36 11Q63 1 82 24Q103 52 80 79Q60 99 29 86Q5 74 8 42Z','599ba0')+oval(43,52,24,'37677d',26)+oval(61,38,13,'86d5b4',w=4)+dot(69,67,6,'95d9b3')
    b['virus']=fan(8,line('50 9V27','945460',7)+oval(50,10,7,'de7666',6,w=3))+oval(50,50,31,'5db4af')+fan(3,oval(50,34,6,'ba5361',w=3))+dot(50,50,5,'32646b')
    b['white_blood_cell']=fan(7,oval(50,25,17,'c4d2c2',17,'879c96',4))+oval(50,50,33,'c4d2c2',w=0)+line('34 57Q43 30 63 56','70597a',12)+oval(35,54,13,'877398',17)+oval(65,46,12,'877398',15)
    b['assembler']=fan(8,path('36 24L40 7H60L64 24Z','b76a64',w=4))+oval(50,50,36,'df9082')+oval(50,50,26,'544155')+fan(3,path('42 36L50 26L58 36L50 46Z','ecbe6b',w=3))
    return {prefix+k:svg(s) for prefix,group in [('void_',v),('bio_',b)] for k,s in group.items()}


if __name__ == '__main__':
    from veil_cold_mobs import draw as cold
    art = {**draw(), **cold()}
    file = ROOT/'data/mobs.json'
    text = file.read_bytes().decode('utf8')
    before = json.loads(text)
    assert set(art) == {k for k in before if k.startswith(('arctic_', 'void_', 'jurassic_', 'bio_'))}
    for k, image in art.items():
        key = '  "' + k + '": {'
        start = text.index('    "image": ',text.index(key))+len('    "image": ')
        end = start + json.JSONDecoder().raw_decode(text[start:])[1]
        text = text[:start] + json.dumps(image) + text[end:]
        before[k]['image'] = image
        # The old bitmaps had asymmetric margins and up to 4.5x enlargement.
        # New outlines centre their body on (50,50) with room for appendages.
        for field in ('visual_scale', 'visualOffsetX', 'visualOffsetY'):
            if field not in before[k] or k == 'bio_assembler':
                continue
            value = 0
            if field == 'visual_scale':
                value = 1.45 if k.startswith('jurassic_') else 1.25
                if k in ('bio_parasite','void_angel','arctic_spider','arctic_ice_hornet',
                         'bio_atom','arctic_spider_yoba','bio_bacteriophage','arctic_ice_dragon'):
                    value = 1.55
                if k in ('jurassic_acid_bubble','jurassic_meteor','jurassic_volcano',
                         'jurassic_bush','jurassic_fern','jurassic_fossil','bio_red_blood_cell',
                         'arctic_ice_cube','arctic_igloo','arctic_snowbush','void_ghost'):
                    value = 1.15
            marker = '    "' + field + '": '
            start = text.index(marker,text.index(key))+len(marker)
            end = start + json.JSONDecoder().raw_decode(text[start:])[1]
            text = text[:start] + str(value) + text[end:]
            before[k][field] = value
    assert json.loads(text) == before
    file.write_bytes(text.encode())
