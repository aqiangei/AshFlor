"""Coral Bay. Rebuild the atoll, species and loot in one deterministic pass."""
from realm2 import Realm, o,p,l,star,twin,INK,PEARL,LEGS,FEEL,web,mod,dark

def reef():
    f=Realm(4,128,152,(62,137),[
        ('白沙湾',62,137,'潮线拾贝','先在岸边凑齐海浮石和蹼轮，沿两条潮线离湾。','hermit','白沙月牙'),
        ('裙带藻峡',22,111,'海藻穿行','石拱之间能直穿藻丛，也可沿西侧干路进海沟。','kelp_ray','四道海藻帘'),
        ('盐花潮池',98,113,'涨潮近路','沿高地绕过盐滩，避开盐晶爆裂时的冲击。','salt_urchin','三层盐池'),
        ('骨珊瑚林',44,81,'鱼骨岔道','顺主脊找出口，支路引开追兵后从肋骨间折回。','jawfish','巨骨主脊'),
        ('沉船锚地',89,76,'船舱穿梭','从断开的甲板切到另一舷，三个浮标能送你回船。','anchor_crab','双舷与桅杆'),
        ('黑烟海沟',22,47,'热泉险径','走海沟西侧稳妥，带海浮石可沿热泉脊抄近道。','vent_worm','双黑烟囱'),
        ('蓝扇环礁',97,36,'环流追击','内圈直达蓝扇，外弧能躲开连射的箭鱼。','fan_fish','三瓣扇礁'),
        ('王螯断崖',53,22,'双钳合围','从两侧钳尖入场，避开横向突进，保存爆发破甲。','4','蟹钳状石门')],
        [50,54,58,61,65,71,78,86],[('绞藻','wheel',47),('盐汐','brine',68),('热泉','pumice',58)])
    f.arenas((1,22,111,'kelp_ray',62),(2,98,113,'salt_urchin',67),(5,22,47,'vent_worm',83),(6,97,36,'fan_fish',90),(7,53,22,'4',99))
    I,A,T=f.islands,f.arc,f.trail
    # A horseshoe-shaped beach with two isolated rock pools.
    A(0,62,109,44,29,8,0,12,171)
    A(0,62,109,43,30,1,3,30,153)
    I(0,(61,137,17,10),(43,125,11,10),(75,128,13,10))
    I(0,(46,135,4,2),(76,132,3),t=8)
    T(0,3,[(61,134),(60,122),(50,114),(49,101)],7)
    T(0,2,[(71,126),(77,113),(75,103),(82,97)],5)
    # Hanging curtains divided by stone arches and a permanent western channel.
    I(1,(23,108,18,23),(34,96,12,14),(12,104,8,25))
    for x,y in [(15,94),(22,113),(29,96),(36,111)]:
        T(1,2,[(x,y-11),(x-3,y),(x+1,y+13)],4)
        T(1,1,[(x,y-7),(x-2,y-3)],9)
    T(1,2,[(10,122),(11,92),(16,78),(15,66),(24,61)],3)
    T(1,3,[(26,106),(30,92),(28,83),(40,76)],7)
    # Salt terraces. Bridges between the rings puncture two outer ridges.
    I(2,(98,113,23,19),(102,94,11,11),(110,120,11,14))
    A(2,98,113,17,14,3,5)
    A(2,98,113,11,9,1,8,25,160)
    A(2,98,113,11,9,1,8,202,337)
    A(2,98,113,6,6,1,5)
    T(2,1,[(84,123),(99,112),(113,105)],7)
    T(2,3,[(111,102),(117,89),(115,71),(107,62)],5)
    # The skeleton's spine and offset ribs. Shortcuts through submerged bones.
    T(3,5,[(43,105),(42,93),(44,78),(48,58)],3)
    for y in (61,72,83,94):
        T(3,3,[(21,y+3),(31,y-3),(44,y),(56,y-5),(66,y+3)])
    T(3,2,[(26,58),(21,75),(25,93)],6)
    T(3,3,[(61,58),(65,72),(59,87),(65,97)],4)
    I(3,(44,81,10),(41,64,9))
    T(3,3,[(46,59),(51,50),(49,38)],3)
    # Ruined ship with a hollow hold, cargo, two racing lines and broken prow.
    T(4,5,[(67,91),(69,66),(85,53),(107,65),(109,91),(69,92)])
    T(4,4,[(64,75),(111,75)],7)
    T(4,4,[(72,93),(89,85),(94,55)],7)
    I(4,(88,76,14,15),(105,90,11,8))
    I(4,(81,70,4),(97,84,3),(100,67,2),t=8)
    T(4,3,[(67,83),(56,84)],5)
    T(4,3,[(77,61),(68,51),(72,37)],7)
    T(4,3,[(99,57),(102,49),(98,40)],3)
    # Hot fissure along a zig-zag trench with alternate bypass at each plume.
    T(5,7,[(21,60),(24,47),(17,36),(27,21),(24,13)])
    T(5,4,[(22,59),(28,43),(17,36),(27,22)],6)
    T(5,4,[(17,62),(9,51),(8,32),(17,18),(30,16)],3)
    I(5,(22,47,12,10),(27,24,9,10))
    I(5,(17,28,3),(29,55,3),t=11)
    T(5,3,[(28,44),(39,38),(41,25)],6)
    T(5,3,[(25,15),(36,10),(45,12)],7)
    # Three lobes of a sea fan, threaded together by fine inner ribs.
    A(6,98,36,20,17,4)
    for x,y in [(83,26),(96,15),(113,23)]:
        I(6,(x,y,10,9))
        T(6,3,[(97,42),(x,y)],4 if x==83 else 3)
    I(6,(97,36,10,9))
    T(6,4,[(83,31),(72,37),(63,28)],5)
    T(6,3,[(92,14),(75,8),(61,12)],7)
    # Central carapace, paired pincers and the open southern throat.
    I(7,(53,21,14,14),(54,12,13,7))
    A(7,42,33,10,10,4,0,59,285)
    A(7,64,33,10,10,4,0,-95,121)
    I(7,(45,27,3),(61,27,3),t=9)
    T(7,3,[(52,42),(53,30),(52,24)],6)
    reef_art(f)
    reef_petals(f)
    reef_mobs(f)
    f.finish([(31,130,3),(110,17,5)],[(12,89,78,76,'西舷浮标'),(110,120,100,90,'右舷浮标'),(28,19,88,60,'船首浮标')],'164766')

def reef_art(f):
    palettes=[('dbbf8d','8d7058','ffde9a'),('48a391','245958','91cc65'),('6dc4c8','3d778d','d4f1e2'),('c38778','704e5c','f8c9a1'),('588fa6','394b63','e2a562'),('4e6791','283451','f29779'),('6689bd','303f79','89dcd8'),('cb705d','653344','ffc179')]
    hazards=[('317966',l('M-4 90Q42 53 65 115T146 84T260 121M61 260Q108 204 58 158T112 -4','76b958',22)+p('a3cb65','M156 195Q134 118 208 104Q213 168 156 195Z',7)),
             ('56aabe',p('a9dbd9','M19 82L52 41L103 75L71 113Z M166 121L227 170L188 218L148 163Z',7)+l('M15 168L53 181L99 162M157 56L181 68L212 48','cde9dd',11)),
             ('8b5659',l('M12 167L61 123L118 131L172 77L199 78L260 36M130 126L165 206L221 227','e1875c',26)+o('f5ac63',76,59,21,15,6)+o('f8a369',50,201,12,10,5))]
    def embellish(z,t,base,rock,c):
        if t==7:
            return p(dark(base),'M13 66L117 12L227 48L246 161L160 240L47 210Z',8)+l('M68 159L131 76L190 148M97 157L129 122L165 161',c,13)
        if 8<=t<12 and t!=10:
            return l(['M72 163L86 96L153 63M108 86L135 129','M61 79L114 122L105 178M114 122L192 102','','M54 97L109 63L161 78M102 168L165 149L177 113'][t-8],rock,16)
        icons=[
            p(c,'M112 204L40 90L85 53L148 44L210 83L160 201Z',10)+l('M78 93L120 169M128 71L133 168M176 92L147 172',dark(c),9),
            p(c,'M104 222Q147 156 72 117Q32 64 107 32Q76 82 155 117Q211 195 104 222Z',8)+l('M156 129L202 76M106 148L64 183',c,20),
            p(c,'M52 151L71 72L154 50L203 120L166 198L96 195Z',10)+l('M71 72L133 119L203 120M133 119L96 195',dark(c),9),
            l('M49 140Q123 123 194 97M79 133L67 90M79 133L95 177M130 116L116 73M130 116L146 158',c,21)+o(c,190,103,32,30,7)+o(rock,197,96,10,w=4),
            o(c,127,64,24,24,7)+l('M127 85V194M76 105H179M52 140Q129 252 204 140',c,20)+p(c,'M186 155L207 128L213 177Z M40 175L48 128L76 158Z',6),
            p(c,'M44 200L78 81L158 74L211 194Z',10)+o(rock,118,80,44,25,8)+o(c,155,36,16,13,5)+o(c,87,33,10,w=4),
            l('M119 200L123 91M123 164L68 119L52 61M122 145L180 115L198 65M72 123L99 73M174 120L154 58',c,17)+o(c,120,205,52,13,6),
            p(c,'M131 188Q49 198 45 117L92 45L97 103L136 123L184 52Q233 160 131 188Z',10)+o(rock,124,154,19,w=6)]
        x,y,s={1:(20,24,.42),2:(78,74,.57),10:(49,43,.6),12:(2,16,.84),13:(50,42,.72),14:(13,62,.71),15:(44,3,.9)}[t]
        return f'<g transform="translate({x} {y}) scale({s})">'+icons[z]+'</g>'
    f.sheet(palettes,embellish,hazards)


def reef_petals(f):
    q=f.petal
    q('sand','星砂','Star Sand','三粒分列的星砂，提升拾取距离，破碎后各自恢复。','Three independent grains increase pickup reach.','e9c588','M20 4L25 14L36 17L27 24L29 35L20 29L9 35L13 23L4 15L15 14Z','',3.7,4,1620,count=3,size=.62,independentHealth=True,**mod(magnetism=65))
    q('pumice','海浮石','Sea Pumice','花瓣免疫中毒，装备后略微提升移动速度。','Poison-proof stone with extra movement speed.','bea28d','M6 18L15 6L27 7L36 19L29 32L11 35Z','M12 17L16 14M25 20L28 16M17 28L21 25',6,16,2110,petalPoisonImmune=True,**mod(speed=1.024))
    q('wheel','蹼轮','Flipper Wheel','成对叶轮增加转速，接触时短暂减速。','Paired fins speed the ring and slow enemies.','92c85f','M21 34L4 22L15 18L11 6L24 10L32 4L36 19Z','M21 30L23 15M21 25L30 17',4.5,7,2180,count=2,clumped=True,size=.84,slowFactor=.74,slowDuration=690,**mod(rotationSpeed=1.046))
    q('cord','海索','Kelp Cord','缠住目标拉至近处，并在命中时吸血。','Pulls targets inward and drains life.','4cab86','M8 36L13 22L6 11L14 4L20 15L29 6L35 12L22 25L26 34Z','M14 30L18 20',8.2,10,2250,lifesteal=.14,knockback=-31)
    q('frond','海带裙','Kelp Frill','持续修复花瓣，并在防御时回复花心生命。','Mends the ring and heals the guarding flower.','75c99a','M7 31Q15 24 6 17L11 6L21 12L35 6L31 19L35 29L23 35Z','M12 25L26 17M18 23L21 28',6,11,2470,passivePetalHeal=1.2,passiveHeal=1.1,passiveHealDefendOnly=True)
    q('brine','盐花','Salt Bloom','六角盐晶先削甲，再施加短暂禁疗。','Reduces armor and briefly denies healing.','9bd4cc','M20 4L34 12V28L20 36L6 28V12Z','M6 12L34 28M6 28L34 12M20 5V35',8,10,2480,armorReduction=1.72,noHealDuration=1370)
    q('spike','棘轮针','Urchin Prong','四枚独立小针施加两秒毒伤。','Four independent points apply two seconds of poison.','8d78bc','M14 35L18 22L8 23L26 4L24 16L34 13L22 33Z','',2.7,4,2730,count=4,size=.61,independentHealth=True,poison=.004,poisonDuration=2000)
    q('prism','海棱','Brine Prism','对高生命目标追加伤害，命中将其推远。','Opening burst with heavy knockback.','73d2dd','M6 17L21 4L35 11L29 32L15 36Z','M6 17L24 21L35 11M24 21L15 36M21 4L24 21',8.8,8,2790,knockback=25,clawCritDamage=12)
    q('rib','珊瑚肋','Coral Rib','一对独立骨片，扩大花环范围并穿甲。','Two independent ribs pierce armor at longer reach.','edaf91','M9 35Q20 18 4 8L18 5Q40 15 26 35Z','M16 12Q27 20 20 29',5,8,2850,count=2,size=.82,independentHealth=True,armorPiercing=True,**mod(attackRange=14))
    q('marrow','礁髓','Reef Marrow','缓慢补充法力，受伤时蓄力治疗花心。','Restores mana and recalls to heal the flower.','ef8d7a','M5 27Q5 18 18 18Q17 6 23 4Q37 5 34 17Q34 22 23 23Q24 36 12 35Z','M12 27L26 12',6,12,2820,burstHeal=8.8,burstHealChargeMs=1200,passiveMana=.96)
    q('ballast','压舱锭','Ballast Ingot','沉重铁块提高生命上限，略降移速，接触时强力击退。','Heavy ballast grants HP and knockback at the cost of speed.','778a9c','M5 15L14 6H28L36 24L29 33H11Z','M6 15H22L29 33M22 15L28 6',11,23,3250,knockback=34,size=1.24,**mod(maxHealth=1.09,speed=.972))
    q('compass','罗盘','Helmsman','扩大拾取距离与攻击半径，增加法力上限。','Increases pickup range, attack reach and mana capacity.','d6af68','M20 4L29 7L36 20L32 30L20 36L8 29L4 20L9 9Z','M11 28L17 16L29 11L23 24Z',6,11,2320,baseMaxMana=22,**mod(magnetism=95,attackRange=15))
    q('chimney','烟囱石','Black Smoker','装甲石柱点燃靠近的目标，灼烧持续两秒。','Armored vent burns targets for two seconds.','ab715f','M5 33L11 9L17 4L29 9L35 33Z','M11 9L21 14L29 9M16 27L20 19L24 27',8,18,3140,burnPerSecond=6.5,burnMillis=2000,petalArmor=1.55)
    q('sulfur','硫珠','Sulphur Bead','两颗硫珠成簇，命中同时造成灼烧和禁疗。','Paired beads ignite enemies and block healing.','f29d50','M7 11L18 4L31 9L35 22L21 36L8 28Z','M8 28L19 19L31 9M19 19L21 36',4.7,6,2680,count=2,clumped=True,size=.79,burnPerSecond=4.2,burnMillis=1650,noHealDuration=1850)
    q('fan','扇珊瑚','Sea Fan','三枝扇骨各自装填，转动加快并推开敌人。','Three separate branches spin faster and push away enemies.','8bc7d8','M17 35L4 14L9 7L15 17L18 4H24L25 17L32 9L36 16L24 35Z','M18 26L24 24',3.9,6,2420,count=3,independentHealth=True,size=.74,knockback=13,**mod(rotationSpeed=1.039))
    q('scale','蓝鳞','Azure Scale','鳞片有四成概率闪避，击中目标短暂减速。','Forty percent petal evasion and a brief slow.','698ad5','M5 10L21 4L35 10Q36 27 20 36Q4 26 5 10Z','M10 15L21 22L30 15M14 24L21 29L26 24',8,9,2200,petalEvasion=.4,slowFactor=.64,slowDuration=900)
    q('mandible','裂钳','Rending Claw','双钳成簇，首击重创高生命目标，并吸取生命。','A clustered pair drains life and deals opening damage.','e4795c','M6 20L11 4L18 18L25 13L31 5Q40 24 20 35Z','M12 23L21 29L29 19',5.8,8,2790,count=2,clumped=True,size=.89,lifesteal=.12,clawCritDamage=5.2)
    q('carapace','湾王甲','King Plate','坚甲定期修补花瓣，缺盾时蓄力飞回补盾。','Armored plate mends nearby petals and restores missing shield.','d65f54','M4 13L13 6H27L36 13L31 28L20 36L9 28Z','M4 13L20 19L36 13M20 19V35M9 24L20 29L31 24',9,26,3560,petalArmor=2.1,passivePetalHeal=1.38,burstShield=13,burstHealChargeMs=1520,price=58,size=1.23)


def reef_mobs(f):
    m=f.mob
    f.pool('1',[1,3],'沿着沙岸缓慢漂移，可用来补充恢复花瓣。','1:35 sand:18 brine:12')
    f.pool('2',[2,4],'受击追赶，退到空地打破厚壳。','2:32 frond:20 rib:12')
    f.pool('3',[3,5],'横移贴近，绕开涡刺的侧面。','3:38 prism:18 compass:9')
    f.pool('4',[8],'利用弯钳后方的缺口绕行，等冲刺结束贴近。','4:100 carapace:67 mandible:48 ballast:28 fan:24')
    m('hermit','扁壳寄居蟹','cf9567',79,13,1.05,.13,.56,200,'passive',dict(armor=2.7,crab_ai=True),[1],'退到壳外时击退它，保持外圈距离。','pumice:34 sand:19 2:9',
      LEGS+twin(o('d77c4e',77,32,13,10))+o('cf9567',43,50,32,31)+l('M66 49Q62 23 38 32Q16 51 41 65Q55 70 54 51Q54 41 44 49','925838',6))
    m('glass_fry','琉璃鱼苗','99cdcc',41,11,.81,.28,.67,170,'passive',dict(evasion=.16,bee_ai='idle'),[1,3],'鱼苗容易闪避，带星砂追击。','sand:35 wheel:24 scale:7',
      p('99cdcc','M6 32L29 45Q53 16 91 50Q53 84 29 55L6 68L12 50Z')+l('M37 42L43 56M51 38L57 61','e2dfaf',4)+o(INK,73,48,4,w=2))
    m('algae_pipe','藻管鱼','73a955',58,16,.96,.21,.75,290,'neutral',dict(bee_ai='always',stinger=True),[2],'沿藻墙侧飞射击，绕过藻帘再反击。','wheel:32 cord:18 3:10',
      twin(p('88be5b','M37 46Q18 26 27 11Q48 18 55 46Z'))+p('73a955','M7 28L29 43Q43 35 61 40L94 45V55L61 60Q43 65 29 57L7 72L15 50Z')+o(INK,59,44,4,w=2))
    m('anemone','缠丝葵','ac696f',82,14,.98,0,0,260,'hostile',web(8700,1.18,.61),[2,4],'固定在礁上布网，别让海草封住另一侧。','cord:34 frond:16 marrow:10',
      star(l('M44 39Q24 18 43 9L52 18','d6877d',8),7)+o('ac696f',50,50,25)+o('e1af66',50,50,12))
    m('kelp_ray','长裙鳐','569d7c',400,23,1.87,.2,.94,440,'hostile',dict(bee_ai='always',gravityForce=135,gravityRadius=310),[2],'鳐鱼来回摆动吸附周围目标，向开阔处退。','frond:72 wheel:47 cord:37 2:23 fan:10',
      l('M39 50L5 50',INK,6)+p('569d7c','M17 50L30 34L36 6L78 26L92 50L78 74L36 94L30 66Z')+twin(l('M43 23L70 40L45 38','9bcd79',6))+twin(o(INK,78,42,4,w=2)))
    m('salt_nodule','盐泡晶','b3ddd7',89,10,1,0,0,0,'passive',dict(deathBlastRadius=135,deathBlastDamage=16,massMultiplier=6),[3],'保持距离击碎盐晶，别被碎片击中。','brine:36 prism:17 pumice:12',
      p('79b4bc','M13 37L31 13L62 21L86 50L75 80L44 86L15 73Z')+p('b3ddd7','M38 22L64 14L81 40L57 66L32 49Z')+l('M38 22L59 39L81 40M59 39L57 66','77acae',5))
    m('needle_eel','棘尾鳗','706c9d',62,20,1,.26,1.11,385,'hostile',dict(poison=.005,poisonDuration=2300),[3,6],'棘尾带毒，提前用击退拉开间距。','spike:33 3:15 sulfur:8',
      p('706c9d','M4 72Q41 72 26 45Q20 11 62 30L83 35L93 52L75 67L56 52Q66 96 4 72Z')+l('M32 30L41 42L53 35L68 44','c098c3',5)+o(INK,78,44,5,w=2))
    m('salt_urchin','紫冠海胆','865396',456,25,1.63,.08,.49,460,'hostile',dict(armor=3.2,stinger=True,deathBlastRadius=165,deathBlastDamage=23),[3],'躲开针刺，临死前退出内池。','spike:69 prism:52 brine:35 3:25 carapace:6',
      star(p('5a416d','M39 30L50 5L61 30Z',3),10)+o('865396',50,50,30)+star(o('cd90b2',50,31,6,w=2),5)+o('523458',50,50,9))
    m('jawfish','骨颚鱼','cd9476',105,22,1.1,.19,.85,350,'hostile',dict(armor=2.7,gardn_ai=True),[4],'跳跃追击，等其经过骨架缺口再进攻。','rib:34 mandible:11 2:12',
      p('cd9476','M5 24L29 39Q53 8 91 33L67 50L91 69Q55 92 29 61L5 76L16 50Z')+twin(p('f3d8b5','M65 36L88 34L73 46L72 39L65 43Z',2))+l('M33 39L33 61M45 32L45 67','935d4f',5))
    m('bone_jelly','髓灯水母','eb8c95',68,17,1.04,.16,.62,285,'neutral',dict(blinkMillis=4800,emissive=True,light_radius=150),[4,6],'闪现越过狭道，跟随落点移动。','marrow:35 rib:17 sulfur:9',
      twin(l('M53 42Q29 14 13 30M50 44Q34 39 10 48','c67b80',5))+p('eb8c95','M43 16Q89 12 89 50Q89 88 43 84L54 65L39 50L54 35Z')+l('M63 29Q84 48 63 71','ffc7a7',5))
    m('anchor_crab','铁锚蟹','65758b',134,22,1.25,.1,.65,305,'neutral',dict(crab_ai=True,armor=4,massMultiplier=3),[5],'重甲守住甲板，先用盐花削甲。','ballast:35 compass:18 4:6',
      LEGS+twin(p('69535b','M60 38L66 16L92 11L82 26L93 32L72 42Z'))+p('65758b','M11 50L27 19H58L74 50L58 81H27Z')+l('M27 50H58M38 40V60M52 35Q66 50 52 65','d7a365',6))
    m('cabin_octopus','罗盘章鱼','bc7653',96,19,1.06,.16,.82,335,'hostile',dict(gravityRadius=240,gravityForce=130,blinkMillis=5100),[5],'闪现后拉近目标，提前离开狭窄船舱。','compass:33 cord:16 ballast:12',
      twin(l('M52 39L44 15L28 12M46 44L22 27L10 35M48 48L8 44M54 38L63 15','ad6547',7))+o('bc7653',64,50,26,25)+twin(o(INK,77,41,5,w=2))+p('efbb6e','M40 50L57 38L68 50L57 62Z',3))
    m('ash_squid','烬墨乌贼','a45b53',69,23,.95,.3,1.06,400,'hostile',dict(stinger=True,hornet_ai=True),[6],'侧移射击，穿过喷泉切向靠近。','sulfur:34 chimney:14 3:12',
      twin(l('M69 42Q81 17 94 36M74 44L93 44','954d46',6))+p('a45b53','M5 50L23 20L36 30L67 35L79 50L67 65L36 70L23 80Z')+twin(o('ffae63',60,40,6,w=2)))
    m('smoker','烟囱螺','846576',132,19,1.23,.07,.33,205,'neutral',dict(armor=4.1,deathBlastRadius=148,deathBlastDamage=19),[6],'硬壳爆开前先后撤。','chimney:33 pumice:18 ballast:10',
      FEEL+o('a96458',53,50,37,21)+p('846576','M7 50L39 17L64 25L74 50L64 75L39 83Z')+l('M27 36L35 63M40 25L52 74M56 27L65 61','dd865e',6))
    m('vent_worm','熔管巨蠕','cc604e',467,27,1.65,.17,.84,485,'hostile',dict(blinkMillis=4600,deathBlastRadius=175,deathBlastDamage=25),[6],'闪现前撤离落点，结束前退出爆裂范围。','chimney:68 sulfur:54 pumice:35 marrow:19 mandible:10',
      o('773e52',22,58,16)+o('97455a',39,48,22)+o('cc604e',62,50,30)+o('f39f50',66,50,20)+o('653a4d',68,50,12)+twin(p('ef8d56','M40 39L26 8L58 25Z')))
    m('sail_slug','蓝帆海蛞蝓','737bce',82,18,.98,.09,.5,255,'neutral',dict(**web(8800,1.25,.67),evasion=.14),[7],'黏网减速，避开扇骨根部。','fan:30 scale:18 wheel:10',
      FEEL+twin(p('858bce','M15 52L21 19L39 34L52 10L60 35L71 26L82 50Z'))+o('525990',46,50,37,11)+l('M22 50L62 50','8fd8da',4))
    m('arrowfish','飞箭鱼','4fb2be',72,24,.92,.26,1.16,420,'hostile',dict(bee_ai='always',stinger=True),[7],'会边游边射，在礁石后切换方向。','scale:34 3:16 prism:11',
      twin(p('598bba','M21 49L18 13L47 29L61 48Z'))+p('4fb2be','M4 38L25 41L49 35L95 50L49 65L25 59L4 62L12 50Z')+o(INK,61,48,4,w=2))
    m('fan_fish','千鳍狮鱼','5c7ec2',442,27,1.72,.23,.99,520,'hostile',dict(stinger=True,hornet_ai=True,poison=.005,poisonDuration=2200),[7],'近身带毒，沿外弧侧向躲避射击。','fan:71 scale:53 spike:22 3:21 carapace:11',
      twin(p('5c7ec2','M11 44L8 19L28 27L36 7L53 21L64 11L72 42Z')+l('M38 40L23 29M47 36L38 15M58 37L63 21','98d5dd',5))+o('36588f',53,50,38,18)+l('M37 37L29 60M55 35L45 65M67 38L61 61','9fdce0',5)+o(INK,78,46,5,w=2))
    m('cliff_lobster','断崖龙虾','b64446',127,26,1.21,.2,.91,400,'hostile',dict(armor=3.5,crab_ai=True),[8],'侧移封住钳口，带骨片穿甲。','mandible:31 4:13 rib:13',
      LEGS+twin(p('d76550','M56 42L56 20L88 9L81 25L94 30L72 43Z'))+p('b64446','M8 32L34 38L52 30L75 38V62L52 70L34 62L8 68Z')+l('M26 39V61M42 36V64','ec8e6b',5))
    m('red_barnacle','赤甲藤壶','d57964',156,17,1.17,0,0,355,'hostile',dict(stinger=True,armor=4.2,massMultiplier=8),[8],'固定炮台，贴住射线边缘逐个击破。','carapace:6 ballast:25 mandible:20 4:8',
      star(p('d57964','M24 34L40 10L64 8L76 36L50 52Z',3),5)+o('f4aa78',50,50,22)+p('8c4143','M36 50L51 35L65 50L50 65Z',3))

if __name__=='__main__':
    reef()
