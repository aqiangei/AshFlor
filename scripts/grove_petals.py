"""Bake the independent Grove drops, preserving the other biome records."""
from pathlib import Path
from canopy_balance import balanced_petals
import json
from xml.etree import ElementTree as ET

ROOT=Path(__file__).resolve().parents[1]
entries={}
names={}

def add(slug,zh,en,text,description,hue,outline,mark,damage,hp,ms,**kw):
    key='grove_'+slug
    assert key not in entries
    stroke='#'+''.join(f'{round(int(hue[n:n+2],16)*.75):02x}' for n in (0,2,4))
    detail=(f'<path d="{mark}" fill="none"/>' if mark else '')
    image=(f'<svg xmlns="http://www.w3.org/2000/svg" width="40" height="40" viewBox="0 0 40 40">'
           f'<g fill="#{hue}" stroke="{stroke}" stroke-width="3.2" stroke-linecap="round" stroke-linejoin="round">'
           f'<path d="{outline}"/>{detail}</g></svg>')
    ET.fromstring(image)
    entries[key]=dict(name=en,zh=zh,description=description,zhDescription=text,
        price=kw.pop('price',18),size=kw.pop('size',1),count=kw.pop('count',1),
        damage=damage,health=hp,cooldown=ms,color='#'+hue,image=image,**kw)
    names[key]=[zh,text]

# Clover meadow. Recovery, cheap replacement and mobility for starter slots.
add('dew','晨露','Morning Dew','受伤时露滴蓄力飞回，短时间内再受伤要等它装填。','Charges and returns to heal missing HP.','82d5dc',
    'M20 3C22 10 32 16 32 23A12 12 0 0 1 8 23C8 16 18 10 20 3Z','M12 25Q19 19 28 25',4,5,2050,
    burstHeal=4.8,burstHealChargeMs=900,size=.87)
add('seed','旋籽','Pinwheel Seed','三粒小籽分布在花环上，各自装填，略微提高转速。','Three separately reloading seeds raise ring speed.','c5c978',
    'M7 32Q7 7 35 5Q33 20 24 26Q19 38 7 32Z','M9 31L24 16M17 24L17 15',3,3.5,1280,
    count=3,size=.67,independentHealth=True,playerModifiers={'rotationSpeed':1.027})
add('sprout','踏青芽','Trail Sprig','移动更快，攻击时可从更远处打到敌人。','Increases movement speed and attack reach.','96d16c',
    'M17 34L18 21Q6 20 4 11Q16 8 20 18Q21 5 35 4Q36 20 23 22L22 34Z','',6,8,1950,
    playerModifiers={'speed':1.023,'attackRange':11})
# Wax apiary. Guard against burst or leech back damage by staying close.
add('wax','蜡盾','Wax Guard','花心缺盾时自动飞回补盾。硬蜡可减少花瓣自身承伤。穿过黏蜜时不减速。','Armored wax automatically returns to replenish shield.','eabe62',
    'M5 9L20 4L35 9L33 23Q29 32 20 36Q9 31 7 23Z','M11 14L20 10L29 14M20 10V28',5,16,3400,
    burstShield=10,burstHealChargeMs=1450,petalArmor=.7,size=1.13)
add('comb','巢室','Hatch Cells','三枚紧凑的巢格聚在一起，近距离连续推开目标。','Three clustered cells push nearby targets back.','f3c04c',
    'M4 12L20 3L36 12V28L20 37L4 28Z','M12 16L20 12L28 16V24L20 28L12 24Z',4.2,5,2550,
    count=3,clumped=True,clumpSpacing=1.22,knockback=9,size=.75)
add('nectar','蜜酿','Wild Nectar','命中时吸血，压低敌人的治疗能力1秒。','Steals life on hit and blocks healing for one second.','ec8f49',
    'M12 5H28V11L25 13Q37 24 30 32Q20 39 10 32Q3 24 15 13L12 11Z','M11 24Q15 20 20 24T29 24M15 13H25',
    8,8,1800,lifesteal=.17,noHealDuration=1000)
# Bell creek. Reach and acceleration complement close-contact gear.
add('chime','风铃','Creek Chime','提高花环转速和攻击半径，铃身较脆。','A fragile bell that expands and accelerates the ring.','89cfbd',
    'M7 28Q11 22 11 15Q11 7 20 7Q29 7 29 15Q29 22 33 28ZM16 30Q20 39 24 30Z','M20 7V3M13 21H27',
    6,5,2400,playerModifiers={'rotationSpeed':1.073,'attackRange':18})
add('reed','折苇','Reed Blade','双叶分列，各自击退敌人，适合守住窄道。穿过浅水时不减速。','Two separate blades repel enemies in narrow passages.','78b38b',
    'M6 36Q4 14 33 4L22 16L28 14Q22 31 6 36Z','M6 36L19 21',4.3,6,2300,
    count=2,independentHealth=True,knockback=21,size=.88)
add('ripple','水旋','Whirlpool','持续回复法力。缺蓝时蓄力飞回，再补一口法力。','Regenerates mana and returns to restore missing mana.','69badd',
    'M34 12A16 16 0 1 0 33 30Q18 38 13 23Q11 13 22 13Q29 14 26 20Q21 24 18 18Q18 33 31 26Q38 21 34 12Z','',
    6,7,2800,passiveMana=.9,burstMana=12,burstManaChargeMs=1050,baseMaxMana=15)
# Rotwood. Stacking debuffs and sustain.
add('spore','菌伞','Spore Cap','接触目标时施毒，并在短时间内减速。','Poisons on contact and briefly slows the target.','c594c7',
    'M16 19H24L28 35H12ZM4 20C4 1 36 1 36 20Z','M13 14H14M21 10H22M26 15H27',
    6,9,2250,poison=.0055,poisonDuration=3500,slowFactor=.78,slowDuration=650)
add('lichen','绒苔','Cushion Moss','定期修补尚未破碎的花瓣，同时缓慢回复生命。','Mends intact petals and regenerates flower health.','80ae59',
    'M9 32Q0 29 6 19Q3 9 13 10Q19 0 26 10Q37 8 34 21Q40 30 29 33Z','M14 25L13 20M21 23V15M27 25L29 21',
    5,12,2850,passivePetalHeal=.95,passiveHeal=.5)
add('rot','朽髓','Rot Pith','命中削甲并施毒，适合先手拆解硬壳。','Breaks armor and poisons hard-shelled enemies.','ac865e',
    'M4 22L11 5L29 8L27 16L36 22L25 35L7 32Z','M12 15L22 19L15 24L20 31M27 23L28 23',
    8,11,2700,armorReduction=1.8,poison=.004,poisonDuration=2400)
# Ring market. A fast gathering build versus a slow defensive one.
add('coin','木钱','Timber Coin','扩大拾取范围，跑图时略微提升移速。','Improves pickup range and movement speed.','d9ac59',
    'M20 4A16 16 0 1 1 19.99 4Z','M14 14H26V26H14ZM8 19V21M32 19V21',5,10,2350,
    playerModifiers={'magnetism':85,'speed':1.012})
add('ring','老年轮','Old Growth','增加生命上限，但会降低移速。','Grants extra max HP at the cost of speed.','c29060',
    'M6 10L19 4L31 8L36 22L29 34L15 36L4 24Z','M12 15L21 11L28 17L26 26L16 28L11 21ZM18 19L21 17L23 22L19 23Z',
    7,19,2650,playerModifiers={'maxHealth':1.115,'speed':.974},size=1.18)
# Hunting ground.
add('thorn','裂荆','Rift Thorn','穿透护甲，对生命值超过80%的目标造成额外伤害。','Bypasses armor and hits harder above 80% target health.','aa4d50',
    'M5 35L11 12L16 17L27 3L36 12L21 23L27 27Z','M9 31L24 17',9,6,2520,
    armorPiercing=True,clawCritDamage=6.5)
add('hook','卷棘','Bramble Hook','将敌人拉向花心并短暂减速，便于内圈连击。','Reels enemies inward and briefly slows them.','729952',
    'M5 8L14 10L13 5L22 8Q39 9 34 26Q30 40 15 31L14 20L23 25Q30 23 24 17L8 16Z','',
    8,12,2300,knockback=-24,slowFactor=.75,slowDuration=550)
add('briar','棘果','Hedge Berry','双果成簇，命中阻断治疗2.8秒。','A pair of berries blocks healing for 2.8 seconds.','d85969',
    'M19 10L25 4L25 10L32 9L29 15Q40 32 20 36Q1 33 10 15L6 9L14 11L13 4Z','M10 15L20 19L29 15',
    5.8,6,2250,count=2,size=.83,clumped=True,noHealDuration=2800)
# Amber vein.
add('amber','虫珀','Amber Fossil','厚甲抵挡花瓣受到的伤害，花瓣自身免疫中毒。','A large armored contact petal immune to poison.','da9237',
    'M3 16L12 5H27L36 17L30 33L15 36L5 27Z','M15 18Q20 11 25 18Q26 27 20 28Q14 27 15 18ZM14 16L11 13M26 16L29 13M15 23L10 25M25 23L30 25',
    9,26,3550,size=1.36,petalArmor=2,petalPoisonImmune=True)
add('flint','燧石','Friction Flint','两枚石片独立装填，轮流点燃野怪。','Two separately reloading shards ignite wild mobs.','d97b50',
    'M4 18L13 7L26 5L35 19L25 35L10 30Z','M13 7L15 19L10 30M15 19L35 19',
    3.9,5,2500,count=2,size=.78,independentHealth=True,burnPerSecond=4,burnMillis=1650)
add('geode','晶髓','Geode Splinter','对生命值超过80%的目标造成强力首击，并击退目标。','Knocks back enemies and deals a heavy opening strike above 80% HP.','c6a1e5',
    'M9 12L20 3L31 12L28 29L20 37L12 29Z','M9 12H31M20 12V36M14 11L20 3L26 12',
    7.5,7,2450,clawCritDamage=15,knockback=16)
# Silk woods.
add('silk','绊丝','Trip Silk','两枚分开的丝结减速敌人，给花心留出撤退空间。穿过地面蛛网时不减速。','Two spread knots slow enemies for a retreat.','d3cbe9',
    'M4 10L13 4L36 30L27 36ZM4 30L13 36L36 10L27 4Z','M15 20L20 15L25 20L20 25Z',
    4.6,6,2400,count=2,independentHealth=True,size=.83,slowFactor=.57,slowDuration=1350)
add('veil','雾纱','Mist Veil','纱片自身有35%几率闪避。装备时花心获得少量闪避。','Veil has 35% evasion and grants flower evasion.','a1a1de',
    'M4 13Q11 3 20 10Q29 16 36 7L31 28Q23 36 17 29Q9 22 4 31Z','M9 18Q14 14 20 19Q26 24 31 18',
    6,7,1850,petalEvasion=.35,playerModifiers={'evasion':.018})
# Elder tree.
add('heartwood','古树髓','Elder Sap','提高生命上限。防御时持续回血，适合配合蜡盾。','Increases max HP and regenerates health while guarding.','cc795a',
    'M20 36L5 20Q0 7 11 6Q17 5 20 12Q24 4 31 7Q40 11 34 21Z','M20 34V21M13 17L20 24L27 17',
    8,15,3400,passiveHeal=1.9,passiveHealDefendOnly=True,playerModifiers={'maxHealth':1.055},price=48)
add('crown','万叶冠','Canopy Bloom','四枚叶刃独立装填，扩大攻击半径，适合横扫成群野怪。','Four separate blades extend ring reach and reload independently.','8fbc60',
    'M20 35Q6 32 4 11L14 16L20 4L26 16L36 11Q33 33 20 35Z','M20 34V18M11 21L20 30L29 21',
    3.3,5,2380,count=4,independentHealth=True,size=.72,playerModifiers={'attackRange':24},price=52)

entries = balanced_petals(entries)

def write():
    dest=ROOT/'data/petals.json'
    raw=dest.read_bytes()
    eol=b'\r\n' if b'\r\n' in raw else b'\n'
    old=json.loads(raw)
    assert len(entries)==24 and len(set(x['image'] for x in entries.values()))==24
    marker=b','+eol+b'  "grove_dew":'
    prefix=raw.partition(marker)[0] if marker in raw else raw.rstrip()[:-1].rstrip()
    combined = entries.copy()
    combined.update({k:old[k] for k in list(old)[list(old).index('grove_dew'):] if k not in entries} if 'grove_dew' in old else {})
    payload=prefix+b','+json.dumps(combined,ensure_ascii=False,indent=2)[1:].encode().replace(b'\n',eol)+eol
    assert json.loads(payload)=={**old,**combined}
    dest.write_bytes(payload)
    (ROOT/'scripts/grove_petals.json').write_bytes((json.dumps(names,ensure_ascii=False,indent=2)+'\n').encode())
if __name__=='__main__':
    write()
