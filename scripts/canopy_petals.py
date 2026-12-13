"""Regenerate only the authored Canopy entries while preserving unrelated JSON bytes."""
from pathlib import Path
from canopy_balance import balanced_petals
import json
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
SETS = [
    ('蜜芽林','生命上限 +5/12%', 'Grove', 'max HP +5/12%'),
    ('镜沼','移速 +3/8%', 'Fen','speed +3/8%'),
    ('丹枫岭','转速 +9/22%', 'Ridge','spin +9/22%'),
    ('珊瑚湾','拾取距离 +40/100', 'Reef','pickup range +40/100'),
    ('夜晶窟','回蓝倍率 +10/25%', 'Hollow','mana regen +10/25%'),
    ('天冠庭','花瓣伤害 +4/10%', 'Crown','petal damage +4/10%'),
]
entries = {}
names = {}

def petal(en, zh, description, text, color, art, damage, hp, reload, **params):
    family, slot = divmod(len(entries),4)
    key = f'bud_{family+1}_{slot+1}'
    region, bonus, area, buff = SETS[family]
    text += f' 主栏{region}不同种2/4件{bonus}。集齐3区花瓣伤害+4%，6区另加8%生命上限。'
    description += f' Equip 2/4 distinct {area} pieces for {buff}. 3 regions give +4% petal damage, 6 also give +8% max HP.'
    ink = '#' + ''.join(f'{round(int(color[i:i+2],16)*.76):02x}' for i in (0,2,4))
    art = art.replace('@', ink)
    image = (f'<svg xmlns="http://www.w3.org/2000/svg" width="40" height="40" viewBox="0 0 40 40">'
             f'<g fill="#{color}" stroke="{ink}" stroke-width="3.4" stroke-linecap="round" stroke-linejoin="round">'
             + art + '</g></svg>')
    ET.fromstring(image)
    entries[key] = dict(name=en, zh=zh, description=description, zhDescription=text,
                        price=[18,20,24,52][slot], count=params.pop('count',1),
                        size=params.pop('size',1), damage=damage, health=hp,
                        cooldown=reload, color='#'+color, image=image, **params)
    names[key]=[zh,text]

def path(d):
    return f'<path d="{d}"/>'

def line(d):
    return f'<path d="{d}" fill="none"/>'

def circles(*dots):
    return ''.join(f'<circle cx="{x}" cy="{y}" r="{r}"/>' for x,y,r in dots)

petal('Nectar Thorn','蜜针','Poisons for 2 seconds.','命中施毒2秒。','f5bd45',
      path('M4 35L15 10Q22 0 32 8Q40 17 31 24Z')+line('M15 12L28 25'),10,7,1850,poison=.006,poisonDuration=2000)
petal('Twin Shoot','双芽','Two shoots break independently. Slowly regenerates HP.','双芽独立破碎，持续回复生命。','93c658',
      path('M20 32V23Q4 24 3 8Q18 6 20 21Q22 6 37 8Q36 24 20 23Z'),4,6,2050,count=2,independentHealth=True,passiveHeal=.7,size=.83)
petal('Pollen Comb','金粉','Three clustered grains increase pickup range.','三粒成簇，扩大拾取距离。','ffda62',
      path('M20 3L27 7V15L20 19L13 15V7Z M12 18L19 22V30L12 34L5 30V22Z M28 18L35 22V30L28 34L21 30V22Z'),
      3.8,5,2550,count=3,size=.75,clumped=True,playerModifiers={'magnetism':25})
petal('Heartwood','树心','An armored core that repairs surviving petals.','硬甲树核，定期修复尚未破碎的花瓣。','c58a53',
      path('M4 14L14 4L30 6L37 20L27 35L11 33L4 24Z')+line('M13 19L19 13L27 18L22 26L15 25Z'),8,21,3400,petalArmor=1,passivePetalHeal=1.4,size=1.2)
petal('Whorl','螺纹','Heavy shell with high knockback.','厚壳重击，大幅击退。','edca89',
      circles((20,20,16))+line('M20 36C5 32 7 12 21 12C32 12 30 27 22 26Q16 26 19 20'),9,24,3200,knockback=38,size=1.27)
petal('Reed Tongue','青舌','Pulls targets inward and suppresses healing for 1.5 seconds.','拉近敌人并禁疗1.5秒。','a0c554',
      path('M5 31Q3 25 12 22L25 17Q29 10 21 12L14 15Q9 11 14 7Q34 -2 36 16Q37 26 12 35Z'),
      8,11,1850,knockback=-16,noHealDuration=1500)
petal('Mirror Wing','镜翼','Nimble wing with a 25% chance to dodge. Raises movement speed.','翼片有25%几率闪避，提升移速。','7addd5',
      path('M4 34Q6 8 30 4Q44 18 26 29Q16 35 4 34Z')+line('M6 32L24 15'),8,8,1550,petalEvasion=.25,playerModifiers={'speed':1.016})
petal('Rush Plume','苇穗','Guard to charge a heal. Also accelerates regeneration while guarding.','防御蓄力治疗，防御期间持续回血。','decf85',
      line('M8 36L25 12')+path('M14 22L21 8Q25 1 32 5Q38 10 32 17L20 27Z'),
      5,8,3300,burstHeal=8,burstHealChargeMs=1100,defendOnly=True,passiveHeal=1.2,passiveHealDefendOnly=True)
petal('Ember Maple','赤枫','Ignites wild enemies for 2 seconds.','灼烧野怪2秒。','ef883e',
      path('M20 32Q6 31 3 15L14 16L20 3L26 16L37 15Q34 31 20 32Z')+line('M20 36V19'),10,8,2150,burnPerSecond=9,burnMillis=2000)
petal('Crosswood','交枝','Twin branches spin the ring faster.','双枝分列，加快花瓣旋转。','be7848',
      line('M6 7L34 33M5 14L12 13L13 6M6 33L33 6M27 5L27 12L35 13'),5,7,1950,count=2,independentHealth=True,playerModifiers={'rotationSpeed':1.05})
petal('Stag Vice','锹钳','Twin jaws strip armor.','双钳成簇，命中削甲。','a36342',
      path('M4 9Q18 16 35 5Q30 22 4 19Z M4 31Q18 24 35 35Q30 18 4 21Z'),6,6,2500,count=2,clumped=True,armorReduction=1.7)
petal('Maple Syrup','枫糖','Steals health on contact. Recovers quickly after breaking.','碰撞吸血，破碎后快速装填。','cc6032',
      path('M20 3Q34 17 34 24A14 13 0 1 1 6 24Q6 17 20 3Z')+line('M13 25Q20 19 27 25'),11,7,1450,lifesteal=.21)
petal('Tide Star','潮星','Slowly restores HP and mana.','持续回复生命和法力。','ff9882',
      path('M20 3L25 14L37 16L28 24L31 36L20 30L9 36L12 24L3 16L15 14Z'),7,11,2550,passiveHeal=1,passiveMana=.75)
petal('Pearl Scale','珠甲','Guard to call the pearl home and add shield.','防御时召回珍珠，补充护盾。','a1cbec',
      path('M13 34L3 14Q4 7 12 9Q20 -2 28 9Q36 7 37 14L27 34Z')+circles((20,22,7)),
      6,13,3500,burstShield=17,burstHealChargeMs=850,defendOnly=True)
petal('Riptide Barb','涡刺','Two small barbs pierce armor.','两根小刺无视护甲。','6acac9',
      path('M4 34Q6 10 35 4L22 15L29 15L13 25L18 26Z'),6,4,1950,count=2,independentHealth=True,armorPiercing=True,size=.8)
petal('Reef Claw','赤螯','Crushes armor and throws foes back.','重钳削甲并击退敌人。','f26356',
      path('M4 20Q11 -2 36 8L24 20L36 32Q11 42 4 20Z'),16,17,3100,armorReduction=2.5,knockback=25,size=1.2)
petal('Lunar Sail','月翅','Expands mana capacity and restores mana.','增加法力上限，持续回蓝。','bca3e6',
      path('M8 4Q8 29 36 31Q24 42 9 30Q-2 19 8 4Z')+circles((25,13,5)),6,10,2300,baseMaxMana=35,passiveMana=2)
petal('Dusk Fang','夜牙','Drains life and prevents healing for 2 seconds.','吸血并禁疗2秒。','a886c8',
      path('M5 9Q12 3 19 9Q17 25 9 33Q10 20 5 9Z M35 9Q28 3 21 9Q23 25 31 33Q30 20 35 9Z'),
      12,8,2250,lifesteal=.16,noHealDuration=2000)
petal('Prism Thread','晶丝','Poisoned threads draw enemies closer.','毒丝牵引，持续施毒3秒。','849cdb',
      path('M4 20L20 4L36 20L20 36Z')+line('M4 20H36M20 4V36M12 20L20 12L28 20L20 28Z'),
      8,10,2200,knockback=-12,poison=.008,poisonDuration=3000)
petal('Star Geode','星簇','Three piercing crystals. Each reloads independently.','三枚穿甲晶片各自装填。','9f7ce2',
      path('M12 33L3 15L14 19L20 3L26 19L37 15L28 33Z')+line('M14 19L17 33M26 19L23 33'),
      4.5,6,2400,count=3,independentHealth=True,armorPiercing=True,size=.8)
petal('First Bloom','初绽','Returns to heal even without guarding.','受伤后自动蓄力飞回治疗，无需防御。','f295b4',
      path('M4 11L13 16L20 4L27 16L36 11Q36 34 20 35Q4 34 4 11Z')+line('M13 16L20 29L27 16'),
      5,7,3300,burstHeal=7,burstHealChargeMs=1450)
petal('Twilight Plum','暮果','Restores mana on return and expands the mana pool.','增加法力上限，缺蓝时飞回补充法力。','ad73cd',
      circles((18,23,14))+path('M19 10Q23 2 36 4Q32 14 19 10Z'),7,12,2850,baseMaxMana=28,burstMana=16,burstManaChargeMs=1200)
petal('Briar Knot','棘藤','Armored poisonous vine. Immune to poison itself.','藤身带甲且免疫毒素，命中施毒2秒。','72b269',
      path('M4 32L12 19L6 12L18 14L28 4L28 12L37 14L24 22L28 30L17 27Z'),
      11,17,2700,petalArmor=1.3,petalPoisonImmune=True,poison=.007,poisonDuration=2000)
petal('Sun Canopy','天冠','Guard to restore both health and shield.','防御蓄力后同时恢复生命和护盾。','ebbf4d',
      path('M7 32L3 9L13 17L20 4L27 17L37 9L33 32Z')+line('M7 25H33'),
      10,17,3850,burstHeal=8,burstShield=11,burstHealChargeMs=1150,defendOnly=True,size=1.15)

entries = balanced_petals(entries)

def write():
    dest=ROOT/'data/petals.json'
    raw=dest.read_bytes()
    nl='\r\n' if b'\r\n' in raw else '\n'
    original=raw.decode().replace('\r\n','\n')
    old=json.loads(original)
    assert len(entries)==24
    remaining={k:v for k,v in old.items() if k not in entries}
    prefix=original.split(',\n  "bud_1_1":',1)[0] if 'bud_1_1' in old else original.rstrip()[:-1].rstrip()
    # Preserve independent habitat packs appended after the core sets.
    before=json.loads(prefix+'}')
    extra={k:v for k,v in remaining.items() if k not in before}
    rebuilt=prefix+','+json.dumps({**entries,**extra},ensure_ascii=False,indent=2)[1:]+'\n'
    assert json.loads(rebuilt)=={**remaining,**entries}
    dest.write_bytes(rebuilt.replace('\n',nl).encode())
    (ROOT/'scripts/canopy_petal_names.json').write_text(json.dumps(names,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')

if __name__=='__main__':
    write()
