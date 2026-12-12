"""Author the Grove's inhabitants and their independent per-trial loot pools."""
import json
from pathlib import Path
from xml.etree.ElementTree import fromstring

ROOT = Path(__file__).resolve().parents[1]
INK='413e43'
def dark(c):
    return ''.join(f'{round(i*.77):02x}' for i in bytes.fromhex(c))

def draw(c,tag,d,w):
    return f'<{tag} {d} fill="#{c}" stroke="#{dark(c)}" stroke-linejoin="round" stroke-width="{w}"/>'
def oval(c,x=50,y=50,r=30,b=None,w=4):
    return draw(c,'ellipse',f'cx="{x}" cy="{y}" rx="{r}" ry="{b or r}"',w)
def path(c,d,w=4):
    return draw(c,'path',f'd="{d}"',w)
def line(d,c=INK,w=5):
    return f'<path d="{d}" stroke="#{c}" fill="none" stroke-linejoin="round" stroke-linecap="round" stroke-width="{w}"/>'
def pair(s):
    return s+'<g transform="translate(0 100) scale(1 -1)">'+s+'</g>'
FEEL=pair(line('M70 43 Q83 28 93 31',w=4))
LEGS=pair(line('M32 41L17 24 M48 31L42 13 M62 39L72 18',w=6))
SHELL='ffe1ab'
GOLD='ffc454'
PEARL='f7f4d7'
FERN='a2d269'
PINK='e28798'
ANTLER=pair(path('a65338','M65 43L71 22L86 11L82 29L95 26L89 41L78 47Z'))
EIGHT=pair(line('M29 40L14 32L7 18 M42 36L31 14L22 9 M54 34L60 13L73 7 M67 41L81 28L94 26',w=6))
CRYSTAL=path('ffc965','M23 50L40 23H60L77 50L60 77H40Z')+line('M40 25L32 49L40 75M32 49H73','d89240',3)
PLUME=pair(path(FERN,'M51 52Q18 50 18 12Q54 17 51 52Z'))
def art(k,c):
    if k=='dewbug':
        return FEEL+oval(INK,72,50,12)+path(c,'M8 50Q43 -2 72 35Q84 52 69 68Q40 96 8 50Z')+oval('9fe4e5',48,50,12)
    if k=='seedling':
        return PLUME+oval(c,57,50,20,17)+line('M18 50H39','657d43',6)+oval(PEARL,56,50,6,w=2)
    if k=='wax_drone':
        return LEGS+oval(INK,76,50,14)+path(c,'M9 50L28 19H62L80 50L62 81H28Z')+pair(line('M23 33L41 42L62 30','945626',7))
    if k=='nectar_moth':
        return FEEL+pair(path(c,'M58 51Q12 60 13 30L32 8Q74 9 66 43Z')+oval(GOLD,36,27,9))+oval('a26549',51,50,30,9)
    if k=='queen':
        return FEEL+pair(path(PEARL,'M68 41Q65 5 20 6Q24 32 68 41Z'))+path(c,'M4 50L30 29H67Q95 50 67 71H30Z')+line('M33 33V67M46 32V68','814729',7)+path('ae6240','M56 35L75 30L69 42L85 50L69 58L75 70L56 65Z')
    if k=='skipper':
        return pair(line('M35 47L12 16 M48 42L58 5 M57 47L88 29','4e5459',5))+oval(c,48,50,29,10)+oval('324654',75,50,9,w=3)
    if k=='bell_snail':
        return FEEL+oval('7c9875',51,50,42,19)+path(c,'M18 24Q59 4 68 38L74 61L34 85Q5 75 18 24Z')+line('M55 41C31 12 13 62 39 61Q54 60 43 47',dark(c),6)
    if k=='reed_crab':
        return LEGS+ANTLER+oval(c,40,50,30,26)+pair(path(FERN,'M20 50Q34 20 53 39L38 50Z',3))
    if k=='sporecap':
        return oval('d5b488',70,50,18)+path(c,'M19 19Q49 4 69 27Q92 60 63 79Q24 96 12 61Q6 38 19 19Z')+oval(SHELL,30,38,9)+oval(SHELL,54,57,12)+oval(SHELL,32,68,6)
    if k=='bark_louse':
        return LEGS+FEEL+oval(c,44,50,37,26)+line('M28 30Q13 50 28 70M47 26Q29 50 47 74M65 31Q52 50 65 69',dark(c),5)
    if k=='mold_beetle':
        return LEGS+oval(INK,70,50,19)+oval(c,42,50,34,33)+line('M10 50H73',dark(c),4)+oval(FERN,27,36,10)+oval(FERN,41,27,8)+oval('81b565',55,64,13)
    if k=='colony':
        return path('80553e','M9 26L51 15L92 47L67 84L25 75Z')+oval('d79466',57,29,20)+oval('ab6167',70,66,21)+oval(c,35,55,30)+oval(SHELL,35,55,13)
    if k=='thorn_mantis':
        return pair(line('M49 45L22 13M32 43L10 28'))+oval(c,37,50,31,11)+pair(path('acdc6a','M42 38L68 8L95 39L74 28L70 36L65 25Z'))+path(c,'M54 36H72L86 50L72 64H54Z')
    if k=='briar_tick':
        return EIGHT+oval(INK,72,50,14)+oval(c,41,50,28)+path('ff9b70','M20 50L48 37L41 50L48 63Z',3)
    if k=='burr_hog':
        return oval('764d39',78,50,14,18)+path(c,'M5 50L18 37L11 20L35 23L45 9L54 23L76 19L71 36L81 50L71 64L76 81L54 77L45 91L35 77L11 80L18 63Z')+oval('c47d4b',44,50,17)
    if k=='huntsman':
        return EIGHT+oval(c,36,50,27)+oval('452f41',67,50,18)+pair(path('ed7552','M74 41L85 26L95 43L87 40L83 49Z'))+path('ffd684','M16 50L47 34L39 50L47 66Z')
    if k=='resin_slug':
        return FEEL+path(c,'M5 50Q24 57 43 35Q80 21 85 50Q80 79 43 65Q24 43 5 50Z')+oval('e6922b',56,50,14)
    if k=='ore_ant':
        return LEGS+FEEL+oval(c,25,50,20,17)+oval('945e48',50,50,12)+oval(c,70,50,15)+path(GOLD,'M16 50L25 39L34 50L25 61Z',2)
    if k=='ore_crystal':
        return path(c,'M5 49L22 18L64 9L87 26L94 56L71 87L36 90Z')+CRYSTAL
    if k=='chip_mite':
        return LEGS+path(c,'M17 25L63 22L85 50L63 78L17 75L25 50Z')+pair(line('M39 27L53 44L68 32',SHELL,4))
    if k=='silk_moth':
        return FEEL+pair(path(c,'M51 50Q30 12 80 4L75 31L58 50Z')+path('bfabea','M46 50Q28 55 8 21Q47 14 54 41Z'))+oval('59516b',54,50,23,9)
    if k=='veil_spider':
        return EIGHT+oval('564771',64,50,16)+oval(c,36,50,25,24)+pair(path('c0c0f7','M23 35L49 33L35 46Z',2))
    if k=='lantern':
        return FEEL+pair(oval(c,53,35,24,10,3))+oval('41435b',65,50,18)+oval('ffe380',30,50,21,18)+line('M25 34V66','dbaf48',4)
    if k=='weaver':
        return EIGHT+oval(c,42,50,34,30)+oval('3f315d',75,50,15)+pair(line('M18 37L42 50L59 28M28 30L43 38L52 25','c5a2e2',4))+oval(PINK,42,50,9)
    if k=='guardian':
        return LEGS+ANTLER+path(c,'M8 50L23 16L63 24L78 50L63 76L23 84Z')+oval('bb834b',42,50,20)+oval('e4bc72',42,50,11)+oval('774632',42,50,4,4,2)
    raise ValueError(k)

# id, Chinese, base ink, HP, touch damage, size, roam, chase, detection,
# AI, extra actions, region(s), counterplay, independent chance per trial.
SPEC={}
def add(k,zh,c,h,d,s,v,r,a,ai,attrs,z,hint,drops):
    SPEC[k]=(zh,c,h,d,s,v,r,a,ai,attrs,z,hint,drops)
def web(t,r,s):
    return dict(web=dict(intervalMs=t,lifetimeMs=3700,radiusScale=r,slowFactor=s,minRarity='common'))
add('dewbug','露珠瓢虫','5bbcac',30,5,.84,.09,.32,100,'passive',dict(bee_ai='idle'),[1],'行动缓慢，适合在草地边缘收集回复花瓣。','dew:32 sprout:12 seed:9')
add('seedling','长脚草籽','bee47a',21,4,.74,.21,.36,95,'passive',dict(evasion=.09),[1,5],'在草原与市集间飘动，偶尔躲开攻击。','seed:33 sprout:14 coin:4')
add('wax_drone','蜡甲工蜂','dda445',90,13,1.11,.12,.66,230,'neutral',dict(armor=3.5,massMultiplier=1.8),[2],'重蜡甲能抵挡碎片，用腐朽削甲。','wax:37 comb:13 bud_1_3:8')
add('nectar_moth','吸蜜天蛾','f6ae8d',53,9,.91,.20,.61,200,'passive',dict(bee_ai='always',evasion=.13),[2,5],'飞行路线曲折，守在转角比追逐更有效。','nectar:23 dew:21 coin:11 comb:4')
add('queen','蜜蜡蜂后','efa540',410,23,1.83,.16,.87,520,'hostile',dict(hornet_ai=True,stinger=True),[2],'蜂后侧移射刺，绕开直线并贴近反击。','comb:74 nectar:47 wax:34 bud_1_1:23 ring:10')
add('skipper','银足水黾','72b8c7',37,12,.85,.24,.98,280,'neutral',dict(crab_ai=True,evasion=.16),[3],'沿水岸横移，适合用棘钩拉回。','ripple:30 reed:18 sprout:8')
add('bell_snail','风铃蜗牛','8ab7d7',104,10,1.18,.06,.25,155,'passive',dict(armor=4,massMultiplier=2.7),[3],'厚壳慢行，持续伤害更有效。','chime:28 dew:19 ripple:14')
add('reed_crab','青苇蟹','468d91',85,18,1.22,.19,.88,320,'hostile',dict(crab_ai=True,armor=2.1),[3],'绕到侧翼夹击，避免被堵在浅滩。','reed:36 chime:13 wax:10 hook:5')
add('sporecap','爆孢菇','d16a68',45,7,.91,0,0,0,'passive',dict(deathBlastRadius=128,deathBlastDamage=12),[4],'破裂时爆开，用最外圈花瓣收割。','spore:34 rot:16 seed:9')
add('bark_louse','枯木潮虫','97786e',82,13,.94,.16,.37,160,'neutral',dict(armor=2.4),[4],'甲片吸收小额伤害。','lichen:35 rot:12 bud_1_2:8')
add('mold_beetle','青霉锹甲','7d644d',93,18,1.04,.18,.7,300,'hostile',dict(poison=.004,poisonDuration=2100),[4,9],'撞击留下霉毒，尽量保持距离。','rot:30 spore:14 lichen:10 heartwood:3')
add('colony','朽木菌母','be7852',470,18,1.88,.04,.23,380,'hostile',dict(gravityForce=155,gravityRadius=345,deathBlastRadius=150,deathBlastDamage=23),[4],'近身受牵引，击败前先退出爆裂区。','lichen:72 rot:46 spore:41 ring:21 heartwood:12')
add('thorn_mantis','钩刃螳螂','83b94b',68,22,.98,.24,1.14,375,'hostile',dict(blinkMillis=4400),[6,9],'会突然闪到近处，留一组击退花瓣。','hook:31 thorn:15 reed:9')
add('briar_tick','红棘蜱','b64554',48,15,.78,.28,1.02,340,'hostile',dict(poison=.005,poisonDuration=2500),[6],'高速带毒，优先清除靠近的个体。','briar:32 thorn:12 bud_1_1:10')
add('burr_hog','苍耳刺猬','b99d46',136,21,1.24,.11,.68,230,'neutral',dict(armor=3.8,deathBlastRadius=115,deathBlastDamage=16),[6],'带刺背甲在死亡时炸裂。','thorn:37 briar:15 flint:7')
add('huntsman','棘爪猎蛛','8e4b59',385,27,1.53,.20,1.1,490,'hostile',dict(blinkMillis=5200,poison=.007,poisonDuration=1800),[6],'闪现后附毒，先清空两侧退路。','hook:66 briar:46 thorn:35 silk:21 veil:10')
add('resin_slug','松脂蛞蝓','e7b451',84,12,1.08,.08,.33,170,'neutral',web(12000,1.04,.72),[7],'留下减速区，沿外圈移动。','amber:26 wax:16 lichen:8')
add('ore_ant','赤矿蚁','a7623e',81,17,.95,.27,.91,310,'hostile',dict(gardn_ai=True),[7],'迅速追赶进入矿道的花朵。','flint:32 amber:12 coin:12 geode:5')
add('ore_crystal','琥珀原石','90736a',162,10,1.22,0,0,0,'passive',dict(armor=5,massMultiplier=7),[7],'厚重的固定矿脉，用穿甲花瓣凿开。','geode:24 amber:20 flint:18 ring:6')
add('chip_mite','碎晶螨','d67545',40,13,.73,.27,1.06,270,'hostile',dict(deathBlastRadius=99,deathBlastDamage=12),[7],'追击后碎裂，击退可拉开距离。','flint:28 geode:14 coin:10')
add('silk_moth','雾绡蛾','9386d0',60,14,.93,.19,.76,215,'neutral',dict(bee_ai='always',evasion=.15),[8],'飘飞时偶尔闪避，适合用多段伤害。','silk:32 veil:10 nectar:12')
add('veil_spider','紫纱蛛','7857a8',88,19,1.04,.17,.84,360,'hostile',web(9500,1.13,.65),[8],'用蛛网切断退路，优先击杀。','silk:26 veil:17 hook:8')
add('lantern','萤灯虫','827fca',56,12,.85,.21,.55,195,'passive',dict(emissive=True,light_radius=160,bee_ai='idle'),[8,9],'柔光萤虫也出没在古树附近。','veil:22 chime:14 ripple:16 heartwood:5')
add('weaver','织雾蛛后','644798',430,24,1.69,.15,.86,510,'hostile',dict(poison=.006,poisonDuration=2100,**web(6800,1.55,.56)),[8],'大网和毒伤叠加，贴着网边绕行。','veil:64 silk:55 spore:22 geode:18 crown:7')
add('guardian','年轮守卫','926246',170,22,1.27,.10,.49,320,'neutral',dict(armor=3,gravityForce=-115,gravityRadius=240),[9],'推开靠近者，伸长花瓣敲碎木甲。','ring:32 heartwood:19 amber:13 crown:4')
ORIGINAL={
    'canopy_1_1':([1,2],'三叶原野和蜂场常见，绕开飞行方向。','bud_1_1:35 nectar:9 seed:10'),
    'canopy_1_2':([1,5],'温和的草食甲虫，受击才反击。','bud_1_2:35 sprout:16 ring:8'),
    'canopy_1_3':([1,2],'快速接近花朵，适合练习伸展攻击。','bud_1_3:33 seed:12 comb:6'),
    'canopy_1_4':([9],'古树核心牵引周围生物，绕行清除守卫后再接近。','bud_1_4:100 crown:66 heartwood:72 ring:38 geode:17'),
}
ELITES={'queen','colony','huntsman','weaver'}


def encode(obj):
    return json.dumps(obj,ensure_ascii=False,indent=2)+'\n'

def main():
    mobs_path=ROOT/'data/mobs.json'
    drops_path=ROOT/'data/mob_drops.json'
    mobs=json.loads(mobs_path.read_bytes())
    drops=json.loads(drops_path.read_bytes())
    ladder=drops['ladybug']['drops'][0]['rarityChances']
    assert all(abs(sum(w for _,w in row)-100)<.00001 for row in ladder)
    pools=ORIGINAL.copy()
    roster={}
    for k,(zh,c,h,d,s,v,r,a,ai,attrs,z,hint,loot) in SPEC.items():
        key='grove_'+k
        svg='<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100">'+art(k,c)+'</svg>'
        fromstring(svg)
        factor=2.5 if k in ELITES else min(1.35,.35+h/150)
        xp={tier:max(1,int(n*factor)) for tier,n in mobs['ladybug']['xp'].items()}
        mobs[key]=dict(name=k.replace('_',' ').title(),zh=zh,health=h,damage=d,
                       size=s,speed=v,chase_speed=r,range=a,cooldown=2000,color='#'+c,
                       xp=xp,ai_type=ai,noEggDrop=True,image=svg,**attrs)
        pools[key]=z,hint,loot
    for key,(z,hint,loot) in pools.items():
        chances={}
        rows=[]
        for item in loot.split():
            petal,pct=item.split(':')
            petal=petal if petal.startswith('bud_') else 'grove_'+petal
            assert petal not in chances and 0<int(pct)<=100
            chances[petal]=int(pct)
            # rollGroup 0 rolls each petal independently. The rarity ladder
            # contains absolute percentages per trial, including the miss.
            tiers=[[[tier,round(w*int(pct)/100,8)] for tier,w in row] for row in ladder]
            assert all(abs(sum(w for _,w in row)-int(pct))<.00001 for row in tiers)
            rows.append(dict(type='petal',itemType=petal,rarity='common',probability=1,
                             minQuantity=1,maxQuantity=1,rollGroup=0,rarityChances=tiers))
        assert 2<=len(rows)<=5
        drops[key]=dict(referenceMob=mobs[key]['name'],autoEggDrops=False,drops=rows)
        role='boss' if key=='canopy_1_4' else 'elite' if key[6:] in ELITES else 'normal'
        roster[key]=dict(zh=mobs[key]['zh'],role=role,areas=z,drops=chances,hint=hint)
    for path,data in ((mobs_path,mobs),(drops_path,drops)):
        src=path.read_bytes()
        eol=b'\r\n' if b'\r\n  "canopy_1_1":' in src else b'\n'
        start=list(data).index('canopy_1_1')
        tail=encode({k:data[k] for k in list(data)[start:]})[2:].encode().replace(b'\n',eol)
        result=src[:src.index(b'  "canopy_1_1":')]+tail
        assert json.loads(result)==data
        if src!=result:
            path.write_bytes(result)
    (ROOT/'scripts/grove_roster.json').write_bytes(encode(roster).encode())
    print(len(roster),'mobs',len(set().union(*(x['drops'] for x in roster.values()))),'petals')

if __name__=='__main__':
    main()
