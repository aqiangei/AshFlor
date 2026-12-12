"""Bake the sun court: two climbing routes, a winding eclipse and a central throne."""
import math
import random
import json
from collections import deque, Counter
from xml.etree.ElementTree import fromstring

from canopy_maps import MAPS, props, group, obj, pad, write
from grove_ecology import line, oval, path, pair, LEGS, EIGHT, FEEL, dark
from grove_petals import add as petal, entries

ROOT = MAPS.parent
N = 152
WORLD = "canopy_crown"
P = "realm6_"
RNG = random.Random(60612)
HAZARDS = [["霞粉", P+"kite", 68], ["棘脂", P+"shear", 54], ["日蚀", P+"dial", 42]]
ZONES = [
    ["花信阶",75,122,"补给","先找初绽花虫补齐自动治疗，再收集霞鸢，穿越霞粉时不用绕行。","canopy_6_1","南端台阶连接两条登庭路线。向西可去夜晶窟，向东沿花瓣形跳台前进。"],
    ["曙羽台",35,112,"机动","伏击冲向你的羽蝗，借它掉落的羽梭拉开距离。",P+"lark","羽状平台之间只在根部相连。走中脊避开两翼的霞粉。"],
    ["暮果垂廊",117,116,"回蓝","绕着果实边沿移动，用暮果与月盏瓶维持法力。","canopy_6_2","果串在北端汇入悬藤。从西侧回花信阶，东北侧通往倒棘园。"],
    ["风琴悬阶",21,74,"推拉","风琴蝉王会拉近目标，留一格逆羽将追兵推开。",P+"organ","横向栈桥串起高低不一的琴管。西侧支路有回程站。"],
    ["倒棘园",130,73,"穿甲","先用枝剪穿甲，再贴边施毒。主栏装备枝剪可穿越棘脂。",P+"warden","折返的棘墙之间有横穿树脂的近道，东侧回程站能直接离开。"],
    ["钟乳花穹",35,30,"护盾","在花钟龟靠近前先攒好盾。不要在爆裂种子附近停留。",P+"tortoise","沿钟罩外缘上行，内侧捷径横跨钟舌，西南侧可前往丹枫岭。"],
    ["焰翎巢",115,30,"灼烧","焰翎蜂后会射刺，从侧面绕过。找烬翼蛾收集灼烧花瓣。",P+"phoenix","双翼蜿蜒伸向东侧，翼根有通往北方的宽道，外侧出口通往蜜芽林。"],
    ["日蚀仪",76,20,"破阵","先收集晷针免疫日蚀，再沿南侧长桥下到花皇所在的庭院。",P+"sundog","日晷外圈的两条弧道在正南汇合。北端回程站直达起点附近。"],
    ["天冠御座",76,85,"终战","花皇周期性闪现，保持外圈畅通，受伤后用天冠防御蓄力。","canopy_6_4","御座四周有两道错开的花环。北门通往日蚀仪，东西两条侧桥连接花穹与焰翎巢。"],
]
BOSSES = [(3,22,63,"organ",110),(4,129,63,"warden",114),
          (5,38,42,"tortoise",123),(6,116,42,"phoenix",125),(8,76,73,"canopy_6_4",140)]
PORTS = [(15,127,5),(17,45,3),(134,16,1)]
RETURNS = [(8,81,60,127,"风琴归台"),(144,82,92,127,"棘园归台"),(76,6,76,114,"日晷归台")]

def key(k):
    return k if k.startswith(("bud_", "canopy_")) else P+k

def read(name):
    return json.loads((ROOT/name).read_bytes())

def build_petals():
    # Each SVG shares only the matte outline treatment with the grove pack.
    def add(k,zh,en,hue,outline,detail,stats,desc,english,**kw):
        petal(k,zh,en,desc,english,hue,outline,detail,*stats,price=41,**kw)
        petals[key(k)] = entries.pop("grove_"+k)
        names[key(k)] = [zh,desc]
    petals = {}
    names = {k:v for k,v in read("scripts/canopy_petal_names.json").items() if k.startswith("bud_6_")}
    add("kite","霞鸢","Dawn Kite","f19d86","M20 3L36 15L20 34L4 15ZM20 34L13 37L18 29Z","M20 4V30M6 15L20 18L34 15",(7,8,2170),"提升移速，主栏装备时免疫霞粉减速。","Faster movement and immunity to dawn pollen.",playerModifiers={"speed":1.042})
    add("pip","金蕊","Golden Anther","ffc15d","M11 4H29Q38 13 24 20L23 36H17L16 20Q3 13 11 4Z","M14 11L25 12",(3.8,4,1350),"三枚小花蕊各自装填，持续修补花瓣。","Three reloading stamens mend intact petals.",count=3,independentHealth=True,size=.67,passivePetalHeal=.6)
    add("quill","羽梭","Quill Shuttle","9cd6c6","M4 36L9 15L20 5L35 4L31 18L22 19L26 22Z","M5 35L24 15M15 25L14 17",(6,6,2200),"两枚羽梭分列两侧，扩大攻击半径。","Twin quills extend the orbit.",count=2,independentHealth=True,playerModifiers={"attackRange":27},size=.83)
    add("pinion","折翼","Bent Pinion","eca575","M4 27Q7 6 34 4L28 14L35 13L26 22L32 22L17 34Z","M10 28L23 14",(10,10,2070),"加快花环转速，略微降低移动速度。","Spin faster while moving slower.",playerModifiers={"rotationSpeed":1.12,"speed":.98})
    add("cup","月盏瓶","Moon Flask","ad8eda","M14 4H26L23 14Q41 28 27 35H13Q0 28 17 14Z","M14 10H26M10 24Q20 19 30 24",(5,12,2590),"增加法力上限，防御时缓慢回血。","Increases mana capacity and heals while defending.",baseMaxMana=38,passiveHeal=1.7,passiveHealDefendOnly=True)
    add("plume","逆羽","Backdraft","7dc5cd","M3 20L16 6L29 5L19 16L36 20L19 24L29 35L16 34Z","M5 20H21",(9,15,2640),"命中时强力击退并短暂减速。","Strong knockback and brief slow.",knockback=37,slowFactor=.68,slowDuration=800)
    add("reedpipe","笙管","Reed Pipes","e7b568","M5 13H15V5H25V17H35V33H5Z","M15 12V32M25 16V32M8 20H10M19 12H21M29 24H32",(5,11,2250),"拉近敌人，增强拾取能力。","Pulls enemies in and extends pickup range.",knockback=-28,playerModifiers={"magnetism":120})
    add("echo","回声","Echo Fan","6dc7bc","M5 10L12 15L20 4L28 15L35 10L26 34H14Z","M12 15L17 29M28 15L23 29",(4,6,1850),"三片成簇，命中削弱目标护甲。","Three clustered fans shred armor.",count=3,clumped=True,armorReduction=1.4,size=.77)
    add("shear","枝剪","Pruning Shears","b6c461","M5 4Q17 6 20 15Q23 6 35 4L24 22L33 34L24 36L20 27L16 36L7 34L16 22Z","M18 21H22",(10,8,2340),"穿透护甲，主栏装备时免疫棘脂减速。","Pierces armor and ignores thorn resin.",armorPiercing=True)
    add("sap","青浆","Green Sap","8bc75c","M20 4Q21 12 30 17Q43 35 20 36Q1 36 7 20Q17 11 20 4Z","M12 24L20 29L28 24",(7,9,2100),"命中吸血，并对敌人施毒。","Poisons and steals life on contact.",poison=.004,poisonDuration=2300,lifesteal=.14)
    add("burr","锁棘","Thorn Lock","b7637c","M5 8L15 11L20 3L25 11L35 8L30 20L35 32L25 29L20 37L15 29L5 32L10 20Z","M15 16H25V24H15Z",(8,15,2650),"减速并阻断治疗，适合拦截逃跑的敌人。","Slows enemies and prevents healing.",slowFactor=.54,slowDuration=1500,noHealDuration=2600)
    add("bell","花钟","Flower Bell","f6cb7b","M4 24Q12 22 12 10L20 5L28 10Q28 22 36 24L27 29L20 25L13 29ZM17 28H23V35H17Z","M13 16H27",(8,16,3100),"防御蓄力后补充护盾，花钟自身带甲。","Armored bell restores shield while guarding.",burstShield=16,burstHealChargeMs=1250,defendOnly=True,petalArmor=1.6)
    add("chalc","钙壳","Chalk Shell","b9ced1","M5 16L20 3L35 16L31 34H9Z","M5 16L20 23L35 16M20 23V34M14 11L20 15L26 11",(8,26,3250),"花瓣免疫中毒，提高花心生命上限。","Poison-proof shell increases flower health.",petalPoisonImmune=True,playerModifiers={"maxHealth":1.085},size=1.24)
    add("hour","时砂","Time Sand","ddb068","M8 4H32L27 16L22 20L27 24L32 36H8L13 24L18 20L13 16Z","M13 12H27M13 31L20 26L27 31",(6,7,2300),"持续回蓝并提升花瓣转速。","Regenerates mana and increases orbit speed.",passiveMana=1.3,playerModifiers={"rotationSpeed":1.06})
    add("cinder","烬羽","Cinder Plume","f08752","M6 34L12 15L16 19L23 4L27 15L35 11L29 27L17 35Z","M10 32L24 19",(7,7,2170),"点燃野怪，削弱其护甲。","Burns and weakens armored mobs.",burnPerSecond=6.2,burnMillis=2100,armorReduction=1.6)
    add("coal","炭核","Coal Heart","be6254","M8 7L22 4L35 15L31 30L17 36L4 25Z","M9 7L15 19L5 25M15 19L27 22L31 30M27 22L35 15",(10,17,3470),"重甲炭核点燃野怪并阻断治疗。","Armored core ignites mobs and blocks healing.",burnPerSecond=3.5,burnMillis=3400,noHealDuration=2200,petalArmor=2.3)
    add("blaze","丹翎","Scarlet Fletching","d45865","M5 35L9 19L13 23L17 10L22 15L33 4L35 22L24 31Z","M7 34L28 15",(4.5,5,2120),"双翎各自装填，对高于八成生命的敌人造成额外伤害。","Twin blades deal bonus damage above 80% HP.",count=2,size=.8,independentHealth=True,clawCritDamage=6)
    add("dial","晷针","Gnomon","e7c472","M4 31L20 3L24 26L36 31L24 36H15Z","M20 7L16 28L25 26",(8,9,1800),"略微提升闪避。主栏装备时免疫日蚀减速。","Evade attacks and ignore eclipse terrain.",playerModifiers={"evasion":.027})
    add("umbra","月影","Umbra","967acc","M28 4Q9 19 35 31Q12 41 6 22Q4 5 28 4Z","M12 13Q9 23 18 29",(9,8,2240),"花瓣自身有四成闪避，命中吸血。","Petal evasion and life steal.",petalEvasion=.4,lifesteal=.19)
    add("orbit","星轨","Sidereal Ring","9ea4de","M4 23Q3 10 24 6L36 13L33 26L17 34L6 31Z","M9 24L20 15L30 14L24 23L12 28Z",(3.5,5,2470),"四枚碎片独立装填，扩大拾取范围。","Four independent shards extend pickup range.",count=4,independentHealth=True,size=.69,playerModifiers={"magnetism":80})
    add("seal","皇印","Royal Seal","dc82a2","M6 8L13 4L20 10L27 4L34 8V32L20 36L6 32Z","M12 15H28M20 15V28M12 26H28",(10,18,3420),"放大攻击范围，持续修补未破碎的花瓣。","Extends orbit and mends intact petals.",playerModifiers={"attackRange":21},passivePetalHeal=1.45)
    add("tiara","曦冠","Solar Diadem","f2b64d","M4 10L13 15L20 3L27 15L36 10L31 32L20 36L9 32Z","M10 26H30M20 12L24 18L20 22L16 18Z",(13,13,3230),"穿透护甲，命中吸血并击退目标。","Pierces armor, steals life and pushes enemies away.",armorPiercing=True,lifesteal=.13,knockback=13)
    return petals,names


def build_mobs(names):
    original=read("data/mobs.json")
    ladder=read("data/mob_drops.json")["ladybug"]["drops"][0]["rarityChances"]
    mobs,roster,drops={},{},{}
    elites={key(b[3]) for b in BOSSES}
    def publish(k,zh,areas,hint,loot):
        m=key(k)
        chances={key(a):int(b) for a,b in (word.split(":") for word in loot.split())}
        assert 3<=len(chances)<=5 and chances.keys()<=names.keys()
        role="boss" if m=="canopy_6_4" else "elite" if m in elites else "normal"
        roster[m]=dict(zh=zh,areas=areas,hint=hint,drops=chances,role=role)
        rows=[]
        for pid,rate in chances.items():
            tiers=[[[r,round(w*rate/100,8)] for r,w in row] for row in ladder]
            assert all(abs(sum(w for r,w in row)-rate)<1e-5 for row in tiers)
            rows.append(dict(type="petal",itemType=pid,rarity="common",probability=1,minQuantity=1,maxQuantity=1,rollGroup=0,rarityChances=tiers))
        drops[m]=dict(referenceMob=(mobs.get(m) or original[m])["name"],autoEggDrops=False,drops=rows)
    for n,(areas,hint,loot) in enumerate([
        ([1,2],"趁它停在花阶时靠近。","bud_6_1:38 pip:19 kite:11"),
        ([3],"受击后横移，预留追击距离。","bud_6_2:38 cup:17 umbra:6"),
        ([5,9],"带毒冲锋，避开直线追击。","bud_6_3:35 sap:16 burr:9 shear:8"),
        ([9],"花皇会闪现，绕内圈游走，避开墙角。","bud_6_4:85 tiara:54 seal:45 dial:31 bud_6_1:28")],1):
        k=f"canopy_6_{n}"
        publish(k,original[k]["zh"],areas,hint,loot)

    def creature(k,zh,c,area,build,hp,damage,ai,hint,loot,**attrs):
        m=key(k)
        size=attrs.pop("size",.95)
        chase=attrs.pop("chase",.85)
        speed=attrs.pop("speed",.2)
        reach=attrs.pop("reach",340)
        coef=2.4 if m in elites else min(1.5,.35+hp/180)
        xp={r:max(1,int(n*coef)) for r,n in original["ladybug"]["xp"].items()}
        svg='<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100">'+build(c)+'</svg>'
        fromstring(svg)
        mobs[m]=dict(name="Solar "+k.title(),zh=zh,color="#"+c,image=svg,noEggDrop=True,
                     size=size,health=hp,damage=damage,speed=speed,chase_speed=chase,range=reach,
                     cooldown=2000,xp=xp,ai_type=ai,**attrs)
        publish(k,zh,area,hint,loot)

    def wing(d,c):return pair(path(c,d))
    def star(c,r=32):return path(c,poly([(50+math.cos(i*math.pi/8)*(r if i%2==0 else .64*r),50+math.sin(i*math.pi/8)*(r if i%2==0 else .64*r)) for i in range(16)]))
    eye=pair(oval("382b3b",74,42,3,w=2))
    feel=FEEL+oval("473748",73,50,13)
    feather=wing("M62 50Q52 2 13 9L28 24L13 21Q21 46 62 50Z","ffe2ac")
    jaw=wing("M64 43L73 25L94 28L82 36L79 48Z","bc7856")
    gold="ffce65"
    deep="744759"
    moon="dfd6e9"
    def web(s):
        return dict(web=dict(intervalMs=10200,lifetimeMs=3800,radiusScale=1.14,slowFactor=s,minRarity="common"))
    creature("drift","绒伞籽","f4d393",[1],lambda c:
        pair(line("M63 46L21 20M60 48L13 35","ad8558",3))+path(c,"M18 12Q44 47 18 88Q0 49 18 12Z")+oval("a87350",66,50,21,13),
        46,11,"passive","体轻，偶尔躲开花瓣。","kite:35 pip:16 quill:8",evasion=.17,chase=.45,speed=.15)
    creature("anther","琥蕊步甲","f2ad42",[1,3],lambda c:
        LEGS+feel+oval(c,42,50,29,24)+pair(oval("94543e",41,38,8))+line("M14 50H64","b05a37",4),
        98,16,"neutral","背甲能抵挡轻击，尝试持续伤害。","pip:38 kite:12 bud_6_1:9",armor=2.8)
    creature("lark","羽蝗","e7815c",[2],lambda c:
        pair(line("M50 53L36 13L10 26","683f48",7))+FEEL+oval(c,48,50,34,14)+wing("M65 47L16 29L28 44Z",gold)+eye,
        70,23,"hostile","快速扑向花心，用花环外缘迎击。","quill:38 pinion:19 plume:9",gardn_ai=True,chase=1.19)
    creature("sail","曙帆蛾","f7908a",[2,4],lambda c:
        wing("M64 50L23 6Q1 26 34 50Z",c)+pair(oval(gold,28,28,7))+feel+oval(deep,52,50,24,8),
        64,15,"passive","飞行时频繁变向，等它折返。","pinion:36 kite:20 echo:7",bee_ai="always",evasion=.11)
    creature("berry","酸浆螨","a75f99",[3],lambda c:
        EIGHT+oval(c,46,50,28)+wing("M46 50L71 30L74 47Z","82ae6b")+oval("d9a5cb",42,50,10)+eye,
        72,19,"neutral","走过的地方留下减速网。","cup:33 sap:16 bud_6_2:8",**web(.65))
    creature("pod","灯笼果","dd926a",[3,6],lambda c:
        pair(line("M50 50L37 18L56 12","749b5c",6))+path(c,"M22 50Q21 24 48 24Q87 28 82 50Q87 72 48 76Q21 76 22 50Z")+pair(line("M26 49Q43 25 78 49","a75745",4)),
        68,14,"passive","不能移动，破裂时会爆炸。","bud_6_2:30 hour:14 pip:9",speed=0,chase=0,reach=0,deathBlastRadius=142,deathBlastDamage=22)
    creature("piper","笙笛虫","77bfc2",[4],lambda c:
        FEEL+oval(c,66,50,21,17)+pair(path("d7ba70","M12 46V29L56 40V48Z"))+eye,
        86,22,"neutral","会横移卡住桥头，先把它推走。","reedpipe:36 plume:14 echo:11",crab_ai=True)
    creature("gust","风轮蜂","94c5df",[4,8],lambda c:
        feather+oval(c,45,50,26,15)+feel+pair(line("M27 40L45 47L57 39",deep,4)),
        84,19,"hostile","侧移射刺，避开桥上直线。","plume:39 quill:15 hour:8",hornet_ai=True,stinger=True)
    creature("organ","风琴蝉王","56a9b6",[4],lambda c:
        wing("M70 49L9 9L17 36L5 46Z",c)+wing("M61 44L23 20L33 41Z",moon)+oval(deep,51,50,29,15)+oval(gold,73,50,14,19)+eye,
        355,24,"hostile","牵引附近目标，占住开阔处再迎战。","echo:76 plume:54 reedpipe:43 bell:22 bud_6_2:14",size=1.51,gravityRadius=340,gravityForce=150,chase=.54)
    creature("snip","锯枝蚁","98ac58",[5],lambda c:
        LEGS+jaw+oval(c,26,50,20,16)+oval(deep,47,50,11)+oval(c,66,50,14,20)+eye,
        87,22,"hostile","频繁突进，提前清理近道。","shear:41 burr:18 sap:12",gardn_ai=True,chase=1.07)
    creature("barb","脂背蜱","a95c68",[5,7],lambda c:
        EIGHT+oval(deep,69,50,14)+path(c,"M9 50L27 20L57 27L67 50L57 73L27 80Z")+pair(line("M28 35L44 42L51 34",gold,5)),
        104,20,"neutral","有毒，受击后追击。","sap:37 shear:14 coal:6",poison=.006,poisonDuration=1900,armor=2)
    creature("warden","倒棘螳王","93b057",[5],lambda c:
        LEGS+wing("M51 41L74 9L94 29L76 23L68 43Z",c)+path(c,"M4 50L34 32L63 45L68 32L86 50L68 68L63 55L34 68Z")+eye,
        338,28,"hostile","闪现后带毒，远离黏稠的棘脂。","burr:78 bud_6_3:46 shear:41 sap:34 seal:9",size=1.55,blinkMillis=4500,poison=.006,poisonDuration=2400)
    creature("chime","乳钟螺","e3b577",[6],lambda c:
        FEEL+oval("8eb6a1",65,50,22,16)+oval(c,39,50,32)+line("M36 45Q55 46 42 60Q22 68 20 47Q21 22 51 31","ad7149",5),
        127,18,"passive","慢行厚甲，击退效果较弱。","bell:37 chalc:17 hour:11",speed=.08,chase=.26,armor=4,massMultiplier=2.5)
    creature("tortoise","花钟龟","b3c3bd",[6],lambda c:
        pair(oval("678d79",30,23,12,9)+oval("678d79",62,22,11,9))+oval("678d79",78,50,14)+path(c,"M8 50L22 21H57L74 50L57 79H22Z")+oval(gold,41,50,17)+line("M41 39V50L51 56",deep,4),
        415,23,"neutral","防御极高。枝剪穿甲，回声削甲。","chalc:78 bell:52 hour:41 shear:36 seal:11",size=1.69,armor=6,massMultiplier=3,chase=.49)
    creature("ember","烬翼蛾","ed7954",[7],lambda c:
        wing("M55 50L15 43L6 12L22 22L27 6L47 26Z",c)+pair(oval(gold,30,32,9,6))+feel+oval("a54c45",53,50,22,9),
        78,23,"hostile","扑近后碎裂，留意爆炸范围。","cinder:40 blaze:17 pinion:12",deathBlastRadius=103,deathBlastDamage=19,chase=1.05)
    creature("phoenix","焰翎蜂后","dd5950",[7],lambda c:
        wing("M65 49L10 41L22 34L6 15L36 24L34 4L66 31Z",c)+pair(line("M29 31L58 45",gold,6))+path(gold,"M9 50L40 36H67L73 50L67 64H40Z")+oval(deep,73,50,15)+wing("M68 44L81 24L93 23L82 45Z",gold),
        377,25,"hostile","向两侧闪避蜂刺，等它侧移再切近。","blaze:73 cinder:52 coal:40 pinion:26 tiara:8",hornet_ai=True,stinger=True,evasion=.13,size=1.64)
    creature("slag","焦枝甲","b65c4f",[7,9],lambda c:
        LEGS+jaw+path(c,"M6 50L19 27L52 20L70 50L52 80L19 73Z")+line("M19 28L30 50L19 72M30 50H68",gold,5),
        119,22,"neutral","甲厚且沉重，建议用枝剪。","coal:38 cinder:15 chalc:10",armor=4.5,massMultiplier=1.8)
    creature("sundog","衔日虫","e5b759",[8],lambda c:
        star(c,41)+oval(deep,50,50,22)+oval("ebcd8b",54,46,13),
        98,21,"neutral","近身时会牵引，绕过暗色日蚀带。","dial:41 orbit:19 hour:15",gravityRadius=218,gravityForce=96)
    creature("shadow","残月蛛","7060ac",[8,9],lambda c:
        EIGHT+oval(c,47,50,24)+path(moon,"M60 28Q23 50 60 72Q17 75 23 46Q25 26 60 28Z")+eye,
        96,26,"hostile","在追击路线上撒网，绕外侧转弯。","umbra:37 orbit:19 dial:13",**web(.54))
    creature("eclipse","蚀斑蜂","9a82be",[8],lambda c:
        FEEL+wing("M62 46Q22 45 20 9Q63 9 62 46Z",moon)+oval(c,45,50,28,17)+oval(deep,38,50,11),
        73,22,"hostile","会闪现接近，留出退路。","orbit:33 dial:17 seal:6",blinkMillis=5600)
    creature("guard","御座卫甲","d79966",[9],lambda c:
        LEGS+jaw+oval(deep,68,50,15)+path(c,"M7 50L28 17L59 24L65 50L59 76L28 83Z")+star(gold,19),
        162,26,"hostile","重甲近卫，先拉到外圈逐个处理。","seal:39 tiara:12 bud_6_3:14 bell:8",armor=4.3,gardn_ai=True,chase=.79)
    creature("diadem","冠冕蝶","ec83a4",[9],lambda c:
        wing("M57 50L11 38L18 9L38 18L48 7L64 41Z",c)+feel+pair(oval(gold,33,32,8))+oval(deep,48,50,21,7),
        88,27,"hostile","有闪避且带毒，用多片星轨扫过。","tiara:21 seal:17 umbra:24 blaze:10",evasion=.18,poison=.005,poisonDuration=1800)
    creature("clapper","鸣金蛉","dab758",[6,8],lambda c:
        wing("M54 49Q4 46 12 24Q45 8 54 49Z",moon)+feel+oval(c,48,50,18,12)+oval(deep,22,50,9),
        88,20,"hostile","突然加速，沿弧形走廊侧移。","hour:38 bell:16 dial:8",gardn_ai=True,chase=1.12)
    assert set(names)==set().union(*(m["drops"] for m in roster.values()))
    return mobs,roster,drops

# Field, terrace edge, blossoms, pollen accents. The first path is the terrain swatch.
PALETTES = [
 "8db867 405e4f f5b392 f6d472", "d99d66 72434c ffe4ac fd9472",
 "9d7099 493855 d87cae f5cb91", "65ada5 295565 e9cc77 b4f1cf",
 "739453 354533 bd5655 dbcf72", "acb8af 4b5660 ebc87e e0eee9",
 "cc704f 683941 efb651 e67761", "7874a5 353250 f8c971 cac7ee",
 "bb7b80 68374c f1b356 ffde91"]
EMBLEMS = [
 "M-24 6Q-16 -20 0 -8Q16 -21 24 6L0 23Z",
 "M-23 20L-17 -5L-11 0L-6 -18L24 -24L13 4L3 6L8 13Z",
 "M-18 -7Q-28 12 0 23Q28 12 18 -7L9 -16H-9Z",
 "M-20 -5H-9V-20H9V-9H20V16H-20Z",
 "M-23 18L-14 -11L-3 -4L17 -23L22 -6L3 6L11 14Z",
 "M-24 9Q-13 7 -13 -14L0 -21L13 -14Q13 7 24 9L10 17L0 11L-10 17Z",
 "M-21 22L-7 -10L0 1L15 -22L16 -6L24 -9L16 14Z",
 "M-23 12L3 -23L9 7L25 12L3 21Z",
 "M-23 -13L-9 -5L0 -21L9 -5L23 -13L17 16L0 21L-17 16Z"]
SLOWS = ["ed995e","8a6336","534573"]
def poly(pts):
    return "M"+"L".join(f"{round(x)} {round(y)}" for x,y in pts)+"Z"

def tile(z,v):
    field,stone,flower,seed=PALETTES[z].split()
    accent=dark(field)
    ink=[field,field,field,field,*SLOWS,"bc8853",stone,stone,dark(stone),"31344b"][v]
    rng=random.Random(1800+16*z+v)
    parts=[f'<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256"><path fill="#{ink}" d="M0 0H256V256H0Z"/>']
    def mark(x,y,r,s,d,c):
        parts.append(f'<g transform="translate({x} {y}) rotate({r}) scale({s})">{path(c,d)}</g>')
    def hexes(x,y,a,b):
        return poly([(x+a*math.cos(i*math.pi/3),y+b*math.sin(i*math.pi/3)) for i in range(6)])
    if v<7:
        for i in range(7):
            x,y=rng.randrange(16,238),rng.randrange(12,242)
            parts.append(f'<path d="M{x} {y}l8 -4l7 5l-13 5Z" fill="#{dark(ink)}"/>')
    if v<3:
        for i in range(v+1):
            mark(47+i*75,rng.randint(42,214),rng.randint(-65,65),.64 if not v else 1,EMBLEMS[z],flower if v==2 else accent)
        if v==2:parts.append(oval(seed,127,128,11,9))
    elif v==3:
        for i in range(3):
            parts.append(path(seed,hexes(62+i*65,[69,158,101][i],35,19),4))
    elif v==4:
        for x,y in ((46,52),(132,146),(191,69),(64,192)):
            for a in range(0,360,120):
                mark(x,y,a,1,"M0 0Q-28 -23 0 -39Q28 -23 0 0Z","ffcd72")
            parts.append(oval("cc7448",x,y,10))
    elif v==5:
        for x,y in ((70,76),(186,175)):
            mark(x,y,-22,2,"M0 -27Q-5 -13 -20 2Q-27 22 0 25Q28 25 20 2Z","d39346")
        parts.append(line("M10 190L40 165L39 186L74 167M140 56L172 38L165 58L210 37","633c37",9))
    elif v==6:
        for x,y in ((52,52),(178,142),(70,205)):
            mark(x,y,-23,1.5,"M12 -24Q-6 0 21 18Q-19 36 -24 0Q-22 -23 12 -24Z","b298ce")
            parts.append(oval("d4a968",x+29,y-20,6,w=2))
    elif v==7:
        for i in range(4):
            y=32+64*i
            parts.append(path("daa65e",f"M3 {y-23}l11 -6h232l7 10v41l-13 6H12l-9 -8Z"))
            parts.append(line(f"M30 {y}h95l27 -6h30","b7783f",5))
            parts.append(oval("795044",226,y,8))
    else:
        for x,y,a,b in ((68,65,61,56),(195,83,49,58),(83,184,69,58),(202,201,47,41)):
            parts.append(path(ink,hexes(x,y,a,b),8))
        if v==9:mark(123,114,-16,2.7,EMBLEMS[z],flower)
        if v==10:
            for a in range(0,360,90):
                mark(130,128,a,1.8,"M0 0Q-21 -18 0 -49Q23 -23 0 0Z",stone)
            parts.append(oval(seed,130,128,17))
        if v==11:parts.append(line("M44 60l10 -9l8 9M190 167l8 -12l12 10","68658a",6))
    return ''.join(parts)+'</svg>'

def tileset():
    tiles=[]
    for z in range(9):
        for v in range(12):
            name=f"tiles/realm6_{z}_{v}.svg"
            svg=tile(z,v)
            fromstring(svg)
            (MAPS/name).write_bytes(svg.encode())
            t=dict(id=z*16+v,image=name,imagewidth=256,imageheight=256,properties=props(covers_everything=True))
            if v>=8:
                t["objectgroup"]=group(1,"collision")
                t["objectgroup"]["objects"].append(obj(1,"",0,0,1))
            tiles.append(t)
    write(WORLD+".tsj",dict(type="tileset",name=WORLD,tilewidth=256,tileheight=256,tilecount=len(tiles),columns=0,tiles=tiles))

def geometry():
    cells={}
    def disk(z,x,y,r,h=None,v=0):
        h=h or r
        for j in range(max(1,y-h),min(N-1,y+h+1)):
            for i in range(max(1,x-r),min(N-1,x+r+1)):
                if (i-x)**2/r**2+(j-y)**2/h**2<=1.001:
                    cells[i,j]=(z,v)
    def road(z,r,pts,v=0):
        for (x,y),(a,b) in zip(pts,pts[1:]):
            steps=max(1,2*max(abs(a-x),abs(b-y)))
            for i in range(steps+1):
                disk(z,round(x+(a-x)*i/steps),round(y+(b-y)*i/steps),r,v=v)
    def arc(z,x,y,r,h,t,amin=0,amax=360,v=0):
        road(z,t,[(round(x+r*math.cos(math.radians(i))),round(y+h*math.sin(math.radians(i)))) for i in range(amin,amax+1,3)],v)
    def patch(z,pts):
        for p in pts:disk(z,*p)

    # Five offset stair treads, with a safe main landing.
    patch(0,[(76,139,17,9),(64,130,17,9),(89,130,17,9),(76,123,20,7),(76,114,10,8)])
    for x,y in ((61,129),(89,124),(74,142)):disk(0,x,y,5,2,4)
    road(0,1,[(76,138),(71,128),(79,119),(76,110)],3)
    # Feather spine with asymmetric side vanes. Pollen crosses each vane.
    road(1,5,[(16,91),(26,109),(44,124),(57,129)])
    for x,y in ((22,101),(30,111),(40,119)):
        road(1,4,[(x,y),(x-12,y+3),(x-15,y+10)])
        road(1,4,[(x,y),(x+4,y-11),(x+1,y-16)])
        disk(1,x-9,y+3,3,4,4)
        disk(1,x+4,y-8,3,3,4)
    road(1,2,[(24,120),(15,128),(28,136),(44,131),(52,126)])
    # Six hanging fruits on forked stems, with hollow stone pits.
    road(2,3,[(99,131),(120,119),(132,103),(129,91)])
    road(2,3,[(115,124),(130,139),(140,130),(139,110)])
    for x,y,r in [(109,129,11),(116,108,11),(133,103,10),(137,123,10),(126,138,9),(102,112,9)]:
        disk(2,x,y,r)
        disk(2,x+2,y,3,4,9)
    road(2,3,[(109,124),(102,114),(114,108),(130,104)])
    # Wind organ. Vary pipe lengths. Two staggered horizontal crossings.
    for x,y,b in ((8,64,84),(21,55,91),(34,66,80)):
        road(3,4,[(x,y),(x,b)])
    road(3,2,[(7,69),(20,71),(35,68)],7)
    road(3,2,[(7,82),(22,78),(36,78)],7)
    disk(3,21,62,9,8)
    road(3,3,[(20,88),(19,97)])
    # Thorn palisade. Four alternating cuts with sticky shortcuts.
    disk(4,130,73,19,23)
    for y,x in ((59,121),(68,137),(78,121),(87,137)):
        road(4,2,[(x-9,y),(x+9,y)],8)
        disk(4,x+2,y,2,4,5)
    road(4,3,[(130,92),(131,102)])
    # Bell-shaped vaulted path and swinging clapper.
    arc(5,36,42,23,28,5,175,365)
    road(5,4,[(11,41),(15,47),(55,47),(62,40)])
    road(5,3,[(36,15),(34,25),(38,40)])
    disk(5,38,40,9,8)
    road(5,1,[(18,26),(51,31)],7)
    road(5,3,[(21,57),(25,48)])
    # Ember wings. The tips curl back to a traversable nest.
    arc(6,114,38,15,12,5)
    road(6,4,[(100,38),(96,29),(102,13),(113,24),(117,9),(123,22),(140,12),(130,38)])
    road(6,4,[(127,35),(141,32),(145,43),(126,46),(132,55)])
    road(6,2,[(114,24),(116,43)])
    disk(6,116,41,8,7)
    for x,y in ((103,18),(124,27),(137,39)):disk(6,x,y,4,2,4)
    # Eclipse. Two opposing arcs, with a dry needle cutting across.
    arc(7,76,21,16,14,4)
    arc(7,76,21,16,14,2,15,146,6)
    arc(7,76,21,16,14,2,195,330,6)
    road(7,3,[(76,6),(76,36)])
    disk(7,76,21,8,6)
    road(7,3,[(50,18),(63,21)])
    road(7,3,[(88,18),(99,25)])
    # Closed double corolla. Enter along the sundial or cross a lateral bridge.
    arc(8,76,73,28,23,5)
    arc(8,76,73,16,14,4)
    disk(8,76,73,11,10)
    for x,y in [(49,68),(103,68),(65,94),(87,94)]:
        road(8,3,[(x,y),(76,73)])
    for x,y in ((63,53),(90,54),(77,96)):disk(8,x,y,4,4,6)
    road(8,3,[(76,35),(76,50)],7)
    road(8,2,[(54,48),(55,59)],7)
    road(8,2,[(101,44),(97,58)],7)
    for z,x,y,k,d in BOSSES:disk(z,x,y,5)
    for z,(x,y,t) in zip((1,5,6),PORTS):disk(z,x,y,3,v=3)
    for z,(x,y,u,v,label) in zip((3,4,7),RETURNS):
        disk(z,x,y,3,v=3)
        disk(0,u,v,3,v=3)
    return cells

def near(p):
    x,y=p
    return [(x-1,y),(x+1,y),(x,y-1),(x,y+1)]

# Connected outlines use absolute coordinates as in grove_map.py.
def patches(cells):
    cells=set(cells)
    while cells:
        seed=min(cells)
        part={seed}
        cells.remove(seed)
        stack=[seed]
        while stack:
            for p in near(stack.pop()):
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



def level(roster):
    grid=geometry()
    walk={p for p,(z,v) in grid.items() if v<8}
    arrivals=[(76,136,1)]+[(x,y,1) for x,y,_ in PORTS]
    for x,y,u,v,label in RETURNS:
        arrivals.extend([(x,y,1),(u,v,1)])
    protected=arrivals+[(x,y,2) for z,x,y,m,d in BOSSES]
    def flood(pts):
        seen=set()
        stack=[(76,136)]
        while stack:
            p=stack.pop()
            if p not in seen and p in pts:
                seen.add(p)
                stack.extend(near(p))
        return seen
    seen=flood(walk)
    for p in walk-seen:del grid[p]
    walk=seen
    core=flood({(x,y) for x,y in walk if all((x+i,y+j) in walk for i in [-1,0,1] for j in [-1,0,1])})
    for x,y,r in protected:
        assert (x,y) in core,(x,y,len(core))
    for z,(_,x,y,*_) in enumerate(ZONES):
        assert (x,y) in core and grid[x,y][0]==z,(x,y,z)
    queue=deque(grid)
    while queue:
        p=queue.popleft()
        for q in near(p):
            if 0<=min(q) and max(q)<N and q not in grid:
                edge=any(n in walk for n in near(q))
                v=RNG.choices([8,9,10],[10,2,1])[0] if edge else 11
                grid[q]=grid[p][0],v
                queue.append(q)
    ground,cliffs=[],[]
    for y in range(N):
        for x in range(N):
            z,v=grid[x,y]
            if v==0:v=RNG.choices([0,1,2],[11,4,2])[0]
            gid=z*16+v+1
            ground.append(gid if v<8 else 0)
            cliffs.append(gid if v>=8 else 0)
    zones=group(2,"spawns")
    start=group(3,"player_spawns")
    pads=group(4,"teleporters")
    start["objects"].append(obj(1,"player_spawn",76,136,1,WORLD,spawnId=WORLD,label="天冠庭",order=206,biome=WORLD,pickable=True))
    idx=2
    for x,y,t in PORTS:
        pads["objects"].append(pad(idx,x+.5,y+.5,t))
        idx+=1
    for x,y,u,v,label in RETURNS:
        dest=f"crown_return_{idx}"
        pads["objects"].append(obj(idx,"teleporter",x+.5,y+.5,0,dest,targetMap=WORLD,targetSpawn=dest,label=label,radius=110,color="#ffecd278"))
        start["objects"].append(obj(idx+1,"player_spawn",u,v,1,dest,spawnId=dest,label=label,biome=WORLD,pickable=False))
        idx+=2
    blocked={(i,j) for x,y,r in protected for i in range(x-r,x+r+1) for j in range(y-r,y+r+1)}
    assert blocked<=walk
    normal=[[k for k,m in roster.items() if z+1 in m["areas"] and m["role"]=="normal"] for z in range(9)]
    bins={}
    for x,y in sorted(walk-blocked):
        bins.setdefault((x//13,y//13,grid[x,y][0]),set()).add((x,y))
    total=0
    for (col,row,z),cells in bins.items():
        pool=normal[z]
        focus=(col+2*row)%len(pool)
        options=" ".join(f"{m}:{6 if i==focus else 2}" for i,m in enumerate(pool))
        for part,corners in patches(cells):
            total+=len(part)
            lv=[83,90,92,100,104,113,116,124,130][z]+(col+row)%6
            density=[4.2,3.6,3.6,3.4,3.2,3,3,2.8,2.6][z]
            if z==0 and row>=9:density=5.5
            spawn=obj(idx,"spawn",0,0,0,difficulty=lv,mobs=options,density=density)
            spawn.pop("point")
            spawn["polygon"]=[dict(x=a*256,y=b*256) for a,b in corners]
            zones["objects"].append(spawn)
            idx+=1
    assert total==len(walk-blocked)
    for z,x,y,m,d in BOSSES:
        zones["objects"].append(obj(idx,"spawn",x-2,y-2,5,mobs=key(m),singular=True,difficulty=d))
        idx+=1
    layer=dict(name="ground",id=1,type="tilelayer",width=N,height=N,x=0,y=0,visible=True,opacity=1,data=ground)
    walls=dict(layer,id=5,name="cliffs",data=cliffs,properties=props(has_collision=True))
    write(WORLD+".tmj",dict(type="map",orientation="orthogonal",renderorder="right-down",tilewidth=256,tileheight=256,
          width=N,height=N,infinite=False,nextlayerid=6,nextobjectid=idx,tilesets=[dict(firstgid=1,source=WORLD+".tsj")],
          layers=[layer,walls,zones,start,pads],properties=props(biome=WORLD,displayName="天冠庭",backgroundColor="#31344B",world_scale=1.45)))
    print("walkable",len(walk),"wide",len(core),"spawns",len(zones["objects"]),Counter(grid[p][0] for p in walk))


if __name__=="__main__":
    petals,names=build_petals()
    mobs,roster,drops=build_mobs(names)
    assert not petals.keys()&mobs.keys()
    assert all(m in roster for n,x,y,r,t,m,l in ZONES)
    assert len({p["image"] for p in petals.values()})==len(petals)
    assert len({m["image"] for m in mobs.values()})==len(mobs)
    level(roster)
    tileset()
    data=dict(mobs=mobs,petals=petals,drops=drops,roster=roster,names=names,zones=ZONES,hazards=HAZARDS)
    (ROOT/"scripts/realm6.json").write_bytes((json.dumps(data,ensure_ascii=False,indent=2)+"\n").encode())
    print(len(roster),"mobs",len(names),"petals")
