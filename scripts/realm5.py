"""Nightcrystal Hollow. The upper galleries feed two different descents."""
from realm3 import Region, bug, path, line, oval, pair, dark, transform, web


def hollow():
    zones = [
        ['月白洞口',69,15,'双翼入口','从月牙形的石台两侧下潜。西边有菌毯，东边是蝠群。','canopy_5_1','弯月碎片'],
        ['蓝菌岔窟',24,46,'菌床暗道','顺着菌盖走外圈，穿过孢尘可快速接近菌母。','realm5_spore_tick','蓝斑菌盖'],
        ['倒悬钟塔',109,43,'分层回廊','沿钟乳柱交替换边，留意追击的蝠群。','canopy_5_2','倒挂铜钟'],
        ['黑潮井',65,73,'双环井壁','内环有短路，外环出口更多。躲避水母时别走进暗流。','realm5_lamp_jelly','蓝黑涡心'],
        ['盲鱼暗河',24,96,'分流河道','主河道有暗流，沿西岸的石滩能绕到鱼王身后。','realm5_cave_fry','白鳍盲鱼'],
        ['折光盐廊',110,92,'折线矿道','绕开盐柱消耗甲虫，盐廊下层有通往天冠庭的门。','realm5_salt_crab','粉色盐簇'],
        ['蚕星裂谷',69,119,'交织网桥','丝毯连接两岸，先取得纺轮，再走中央的短桥。','canopy_5_3','紫色丝轴'],
        ['陨星王座',70,144,'晶簇王庭','侧室可以躲避推力，清除卫星后进入中心。','canopy_5_4','紫晶王座']]
    r = Region(5,138,158,zones,[
        '7889b0 394262 d8dfff a6c8ee 929cc2','4e9c9a 264d59 6ce3cb b4eeed 79b8af',
        '866185 443551 e49985 f1c4ac a57e9e','416d98 203959 89c4f1 b4d7fa 568ab3',
        '418a92 234458 80dadf a7ece8 63a2ae','ad7e92 583958 f9bdba f5d8d1 c695a8',
        '76559a 352a51 c18ced e9cff0 926cb0','56549b 29224d e1a9ff c6beff 7675bd'],
        [64,70,73,79,84,87,93,98],[('孢尘','cap',62),('暗流','eddy',55),('丝毯','spool',45)])
    p = r.petal
    p('crescent','月弧','扩大攻击距离，缓慢回复法力。','Increases reach and regenerates mana.','c0d4f5','M72 12Q38 28 47 56Q57 79 88 71Q61 99 26 76Q5 58 17 31Q32 4 72 12Z','M33 40Q26 54 40 67',9,13,1950,passiveMana=1.1,playerModifiers={'attackRange':15})
    p('dust','月鳞','三片月鳞独立装填，增加法力储量。','Three scales reload separately and add mana capacity.','9aafe7','M13 68L21 24L58 10L86 31L74 76L35 90Z','M25 28L51 43L58 15M51 43L35 85M51 43L78 67',4.8,6,1920,count=3,size=.68,independentHealth=True,baseMaxMana=20)
    p('cap','幽蓝菌盖','免疫孢尘减速。持续恢复生命。','Ignores spores and regenerates health.','4fc9ba','M9 61Q13 9 51 10Q89 10 91 61L62 67L68 88H31L37 67Z','M15 61H85M34 38L42 31M64 38L69 45',7,17,2680,passiveHeal=1.3)
    p('hypha','菌络','命中持续施毒，附带短暂禁疗。','Poisons and prevents healing briefly.','92d89e','M16 11Q38 14 47 36L65 11L75 24L61 44L87 39L90 54L59 61L51 90L35 83L42 55L11 44Z','M23 35L50 49L70 24M49 50L44 74',8,10,1930,poison=.006,poisonDuration=3700,noHealDuration=1700)
    p('bell','回声钟','向外击退敌人并短暂减速。','Knocks back and briefly slows foes.','d89475','M12 70Q24 58 24 39Q28 18 42 18L50 8L59 18Q76 20 77 42Q77 59 88 70L66 76Q51 96 35 76Z','M18 70H82M29 37Q50 28 70 37',13,19,2850,knockback=24,slowFactor=.69,slowDuration=650)
    p('echo','双响','两道声波分开装填，提升花环转速。','Two waves increase ring speed and reload separately.','e2a8b3','M25 18Q-3 49 24 82L39 71Q21 48 40 27ZM51 19Q87 50 51 81L65 91Q107 50 65 9Z','',7,8,1510,count=2,size=.79,independentHealth=True,playerModifiers={'rotationSpeed':1.074})
    p('eddy','涡心','免疫暗流减速，将目标牵向花环。','Ignores undercurrents and pulls targets closer.','66aada','M84 24Q51 -4 20 28Q-2 66 38 87Q72 100 88 63Q58 84 36 60Q24 35 53 30Z','M50 47Q56 34 72 46Q80 60 56 63',10,16,2100,knockback=-23)
    p('lantern','井灯','提高法力上限，蓄力后补盾。','Stores mana and charges a shield.','8bcce3','M31 15H70L68 29L86 45L73 77L58 80V90H42V80L25 77L14 45L33 29Z','M34 29H67M28 71H72M49 41L41 55L50 62L60 55Z',7,13,2700,baseMaxMana=26,burstShield=14,burstHealChargeMs=1400)
    p('fin','盲鱼鳍','双鳍加快移动，增加碰撞击退。','Twin fins increase speed and push enemies away.','a1dfdf','M8 73Q11 26 88 11Q73 47 83 70L62 62L45 86Z','M19 68L67 30M33 72L59 52',7,10,1820,count=2,clumped=True,knockback=12,playerModifiers={'speed':1.033})
    p('pearl','玄珠','受伤时蓄力回身，恢复生命并持续修复花瓣。','Returns to heal and passively repairs petals.','7e93be','M10 51A40 40 0 1 0 90 51A40 40 0 1 0 10 51Z','M21 57Q50 29 79 57M34 67Q50 56 66 67',7,19,3150,burstHeal=9,burstHealChargeMs=1030,passivePetalHeal=.85)
    p('salt','晶盐','三枚盐晶聚成一簇，命中时削甲。','Three clustered salt crystals strip armour.','efb9be','M9 64L12 30L36 39L44 11L65 17L68 46L87 35L89 69L52 90Z','M34 39L45 71L62 61L65 44M17 55L42 74L83 60',5.5,8,2450,count=3,clumped=True,armorReduction=1.2,size=.74)
    p('mirror','折光镜','厚镜面拥有护甲，碰撞时无视目标护甲。','Armoured lens ignores enemy armour.','a7bbec','M50 7L84 30L78 69L50 93L17 70L13 31Z','M16 32L46 45L80 31M46 45L47 85M34 28L49 19',15,27,3500,armorPiercing=True,petalArmor=2.1)
    p('spool','纺轮','免疫丝毯减速。两卷丝线分别装填，拉近敌人。','Ignores silk carpets. Twin threads pull enemies.','c796df','M18 12H82V29L72 35V68L82 74V88H18V74L28 68V35L18 29Z','M24 29H75M24 73H76M30 51L70 39M31 63L68 54',7,10,1750,count=2,independentHealth=True,knockback=-12)
    p('shuttle','穿梭','束状双梭可以穿甲，命中后减速。','Paired shuttles pierce armour and slow foes.','b196dc','M12 70L38 23L87 10L67 62L25 88Z','M35 67L62 35L53 59Z',9,10,2260,count=2,clumped=True,armorPiercing=True,slowFactor=.76,slowDuration=1000)
    p('cocoon','星茧','厚茧提升生命上限并在受伤时蓄力补盾。','Adds health and charges a shield.','ecd5db','M50 8C83 10 95 86 52 92C7 91 13 15 50 8Z','M29 31L74 50L25 62L69 78M67 28L30 42',8,27,3790,burstShield=16,burstHealChargeMs=1650,playerModifiers={'maxHealth':1.09})
    p('throne','陨星座','提升转速和攻击距离，持续恢复法力。','Improves rotation and reach while restoring mana.','ae90e3','M9 34L29 46L50 8L71 46L91 34L79 78L50 91L20 78Z','M29 48L50 69L71 48M50 32V54M28 74H72',12,17,3300,passiveMana=1.6,playerModifiers={'rotationSpeed':1.065,'attackRange':19})
    p('comet','彗尾','快速装填的彗星，命中持续灼烧并阻止治疗。','A fast reloading comet burns and prevents healing.','eb9fb5','M8 68L21 32L50 18L43 33L88 8L76 47L88 41L61 80L29 91Z','M20 62L31 43L54 52L46 75L27 74Z',11,8,1590,burnPerSecond=8,burnMillis=1900,noHealDuration=1500)
    p('orbit','卫星','三颗卫星分别装填，碰撞时吸取生命。','Three independent satellites steal life.','a4a5ec','M29 29Q59 7 80 36L91 25L86 47Q104 83 65 86L31 81L7 89L16 67Q8 45 29 29Z','M16 67L78 37M30 78L81 55',6,9,2120,count=3,independentHealth=True,lifesteal=.1,size=.72)
    r.inhabit('canopy_5_1',[1,2],'月翅蛾盘旋在洞口，采集月翅后再下潜。','1:34 crescent:18 dust:13')
    r.inhabit('canopy_5_2',[1,3],'招惹后飞行速度很快，沿钟乳柱换边。','2:34 echo:15 bell:10')
    r.inhabit('canopy_5_3',[6,7,8],'在狭窄的裂谷里布网，用远距离花瓣试探。','3:34 spool:16 shuttle:10 cocoon:6')
    r.inhabit('canopy_5_4',[8],'晶王会推开周围目标，靠近侧室出口时及时换位。','4:100 throne:68 comet:54 orbit:45 3:25')
    def m(key,zh,z,c,shape,mark,h,d,s,w,v,a,ai,hint,loot,**kw):
        body = bug(c,r.icons[mark],shape,.45)
        # Fin-like antennae on the deep-water species, orbiting fragments
        # around the stellar colony. All images are rendered once to atlas.
        if shape in ('fish','jelly'):
            body += pair(line('M68 38Q85 20 93 28','9ce6ec',3)+oval('a1ebe9',93,28,3,w=1))
        elif shape in ('spike','idol'):
            body += pair(path('dfb6fa','M5 21L12 6L20 15L12 28Z',2))
        r.mob(key,zh,z,c,body,h,d,s,w,v,a,ai,hint,loot,**kw)
    m('lunette','月角蠹',[1,2],'87a1cf','grub','crescent',69,15,.87,.15,.65,215,'neutral','受击后反扑，保持距离。','crescent:33 dust:20 1:11',bee_ai='idle')
    m('powder_fly','鳞粉蝇',[1,3],'9facc4','fly','dust',54,13,.79,.23,.81,184,'passive','微光会暴露位置，沿台阶搜寻。','dust:35 1:17 cap:8',emissive=True,light_radius=124,bee_ai='always')
    m('spore_tick','孢子壁虱',[2],'4ca999','tick','cap',85,18,.9,.24,.92,322,'hostile','离开孢尘再反击，留意持续毒伤。','cap:34 hypha:18 dust:11',poison=.005,poisonDuration=2600)
    m('mold_slug','苔丝蠕虫',[2,4],'8aba63','slug','hypha',116,14,1.13,.08,.3,155,'passive','缓慢蠕动，贴近时注意黏液。','hypha:33 cap:14 eddy:7',**web(12700,.94,.71))
    m('mycelium','菌床母体',[2],'297a77','clam','cap',479,26,1.78,.09,.49,400,'hostile','毒孢和黏液会一起压缩退路，绕外圈。','cap:64 hypha:55 pearl:21 eddy:19 1:25',elite=True,poison=.006,poisonDuration=2800,**web(6500,1.43,.62))
    m('bell_moth','鸣钟蛾',[3],'b4758c','moth','bell',89,18,1,.19,.73,265,'neutral','鳞粉让攻击容易落空，换上多段花瓣。','bell:35 echo:14 2:12',evasion=.17,bee_ai='always')
    m('noctule','声波蝠',[3,4],'73476b','hawk','echo',82,23,.96,.19,1.02,365,'hostile','快速追击并推开近身目标，背靠空地迎敌。','echo:34 bell:17 lantern:9',gravityForce=-96,gravityRadius=180,bee_ai='always')
    m('belfry_bat','吊钟蝠王',[3],'805372','beast','bell',461,28,1.7,.22,1.04,515,'hostile','隔一段时间会闪烁，等它现身再伸展花瓣。','echo:65 bell:57 2:36 lantern:24 mirror:12',elite=True,gardn_ai=True,blinkMillis=3900,evasion=.12)
    m('lamp_jelly','提灯水母',[4,5],'5186b0','jelly','lantern',104,19,1.07,.12,.6,209,'neutral','会发光，触碰后造成持续毒伤。','lantern:32 eddy:18 pearl:8',emissive=True,light_radius=188,poison=.006,poisonDuration=2100)
    m('maelstrom','漩涡螺',[4],'41658a','snail','eddy',161,20,1.18,.07,.36,245,'hostile','井口有牵引，尽量在外环输出。','eddy:36 lantern:15 fin:8',armor=3,gravityForce=108,gravityRadius=236)
    m('cave_fry','白鳍盲鱼',[5],'5aa6a6','fish','fin',75,18,.89,.25,1.09,283,'neutral','受击后追击很快，别沿主河道逃跑。','fin:33 eddy:16 pearl:10',bee_ai='always')
    m('river_mussel','潜河蚌',[5,6],'547690','clam','pearl',168,19,1.19,.03,.24,140,'passive','甲壳厚实，不易推动。','pearl:30 salt:13 mirror:9',armor=5,massMultiplier=4)
    m('deep_angler','垂灯鱼王',[5],'365675','fish','lantern',508,31,1.84,.17,.92,495,'hostile','鱼灯能牵引目标，逆着拉力移动。','pearl:62 fin:58 lantern:48 eddy:33 shuttle:9',elite=True,emissive=True,light_radius=197,gravityForce=147,gravityRadius=312)
    m('salt_crab','盐壳蟹',[6],'da9398','crab','salt',127,21,1.16,.19,.9,325,'hostile','侧移遮挡通道，命中后尝试绕到侧面。','salt:33 mirror:15 spool:7',crab_ai=True,armor=3)
    m('prism','碎镜原矿',[6,8],'8d7fa9','idol','mirror',207,15,1.27,0,0,0,'passive','静止矿体，击碎后晶片会爆开。','mirror:30 salt:19 orbit:5',armor=6,massMultiplier=6,deathBlastDamage=20,deathBlastRadius=127)
    m('salt_mite','卤晶螨',[6,7],'c18299','mite','spool',91,19,.89,.2,.95,353,'hostile','追击时会放出黏液，勿在桥头逗留。','spool:32 salt:16 shuttle:8',gardn_ai=True,**web(9700,1.08,.68))
    m('silkworm','吐星蚕',[7],'a791c2','grub','cocoon',119,21,1.05,.09,.48,210,'neutral','在丝桥一带游走，厚茧能吸收伤害。','cocoon:32 spool:15 3:12',armor=3)
    m('needle','穿梭蜂',[7,8],'876ca9','wasp','shuttle',99,24,.98,.27,1.08,371,'hostile','横穿丝桥追击，靠石柱切断路线。','shuttle:33 cocoon:16 comet:7',bee_ai='always',poison=.004,poisonDuration=3200)
    m('silk_matron','裂谷纺后',[7],'603d85','tick','spool',544,31,1.83,.19,.91,530,'hostile','闪烁接近后铺网，留出两条可退的桥。','spool:57 shuttle:54 cocoon:49 3:35 throne:13',elite=True,blinkMillis=5300,**web(6300,1.55,.53))
    m('orbiter','环星卫',[8],'7979c2','spike','orbit',122,24,1.1,.22,.91,328,'hostile','靠近后爆裂，先隔着花环清除。','orbit:26 comet:15 mirror:13',gardn_ai=True,deathBlastDamage=25,deathBlastRadius=145)
    m('aster','流星甲',[8],'935d96','beetle','comet',167,27,1.24,.19,.98,360,'hostile','护甲坚硬，穿甲花瓣能快速解决。','comet:27 throne:12 orbit:9 2:16',armor=4,blinkMillis=4900)
    d,t,a,road = r.disk,r.trail,r.arc,r.road
    # A moon-shaped landing. Two staircases leave the shelf at an angle.
    d(0,67,17,29,13)
    d(0,70,25,17,12)
    a(0,66,11,23,13,1,17,165,t=8)
    t(0,3,[(51,16),(60,23),(66,29),(74,33)])
    t(0,3,[(85,13),(81,23),(84,29)])
    road(0,3,(47,15),(69,15),(90,17))
    road(0,3,(50,15),(35,16),(28,29))
    road(0,3,(88,17),(99,14),(111,26))
    # Mushroom vaults. Short toxic spoke through the caps or outer circuit.
    for x,y,rx,ry in [(28,30,18,12),(19,46,16,16),(39,46,14,14),(31,59,13,11),(12,27,8,9)]:d(1,x,y,rx,ry)
    a(1,27,44,16,15,1,15,105,t=8)
    a(1,27,44,16,15,1,160,255,t=8)
    for x,y,rx,ry in [(21,30,6,3),(31,48,6,6),(39,38,4,5),(17,55,4,3)]:d(1,x,y,rx,ry,4)
    d(1,32,44,3,3,9)
    road(1,3,(48,30),(54,36),(55,45),(48,51))
    road(1,3,(19,55),(20,65),(27,71),(25,79))
    # Pendant walls divide the east into a sequence of alternating exits.
    d(2,109,39,23,22)
    d(2,92,47,14,14)
    d(2,123,57,11,13)
    for pts in [[(96,22),(96,38),(93,43)],[(104,60),(104,36)],[(116,17),(116,36),(120,40)],[(124,57),(115,51),(115,45)]]:
        t(2,1,pts,8)
    road(2,3,(80,27),(84,36),(91,39))
    road(2,2,(123,30),(127,21),(118,13),(109,14))
    road(2,3,(124,62),(122,72),(118,80))
    # Central shaft. An axial bridge crosses the two circular galleries.
    a(3,68,71,25,23,5)
    a(3,68,71,14,13,3)
    t(3,3,[(41,74),(56,71),(68,74),(82,70),(96,71)],5)
    road(3,3,(68,29),(69,44),(68,60))
    road(3,2,(45,54),(53,59),(59,66))
    road(3,2,(83,49),(84,60),(77,61))
    road(3,2,(49,86),(58,80))
    road(3,2,(80,80),(87,88))
    d(3,64,73,5,4)
    # Split river with multiple dry landings and a small isolated eddy.
    t(4,7,[(25,74),(13,84),(14,98),(29,107),(31,126)])
    t(4,7,[(32,79),(38,91),(30,102),(18,115),(20,133)])
    d(4,24,95,15,14)
    d(4,16,123,12,14)
    t(4,2,[(23,76),(17,87),(23,97),(32,106),(30,126)],5)
    t(4,2,[(18,86),(29,83),(38,90),(32,100),(20,109),(15,118)],5)
    d(4,25,88,3,3,11)
    d(4,29,99,2,3,11)
    road(4,3,(15,93),(12,102),(15,108),(15,121))
    road(4,3,(33,88),(42,84),(49,85))
    road(4,2,(28,74),(35,68),(45,70))
    # The eastern salt mines are cut diagonally into chevrons.
    for y in [77,93,109]:
        t(5,5,[(91,y+3),(105,y-6),(119,y+5),(129,y-4)])
    t(5,4,[(100,69),(97,84),(101,105),(102,116)])
    t(5,4,[(125,75),(115,90),(124,102),(124,119)])
    d(5,110,93,9,8)
    road(5,2,(98,90),(110,92),(123,82))
    road(5,3,(93,72),(101,74),(110,65),(112,54))
    road(5,3,(87,86),(90,96),(99,103))
    d(5,110,108,6,4,4)
    # Three crossing web bridges connect porous banks.
    d(6,50,116,14,12)
    d(6,86,119,13,12)
    t(6,4,[(31,119),(43,120),(50,116),(58,103),(68,94)])
    t(6,4,[(80,99),(88,110),(96,115),(103,113)])
    t(6,2,[(57,109),(71,116),(81,127)],6)
    t(6,2,[(57,126),(68,119),(83,109)],6)
    t(6,2,[(49,111),(66,104),(84,111)])
    t(6,2,[(49,124),(66,132),(88,122)])
    d(6,69,119,5,5,6)
    d(6,47,116,3,4,9)
    d(6,87,116,3,3,8)
    # Three-lobed throne. Outer tunnels bypass the central choke.
    d(7,70,142,18,12)
    d(7,45,143,18,11)
    d(7,100,142,19,12)
    road(7,3,(18,133),(26,145),(45,143),(56,139))
    road(7,3,(125,116),(126,129),(113,144),(95,145))
    road(7,3,(68,131),(70,145))
    road(7,2,(49,125),(44,139))
    road(7,2,(91,127),(99,136))
    for x,y in [(54,145),(84,139),(103,144),(37,141)]:
        d(7,x,y,3,3,9)
    d(7,89,145,5,3,6)
    d(7,47,148,5,2,6)
    r.finish((69,15),[(45,16,4),(126,117,6),(11,127,2)],
        [(34,60,57,14,'月台西阶'),(107,103,84,16,'月台东阶'),(106,137,65,73,'黑潮井心')],
        [(1,16,46,'realm5_mycelium',78),(2,110,30,'realm5_belfry_bat',82),
         (4,16,120,'realm5_deep_angler',94),(6,80,122,'realm5_silk_matron',101),(7,70,144,'canopy_5_4',109)])
    fish = path('97e0df','M9 26L30 41Q67 11 94 49Q67 88 30 59L9 76Z')+line('M64 32Q49 51 64 68','5caeab')
    r.icons['blind'] = fish
    r.tiles(['crescent','cap','bell','eddy','blind','salt','spool','throne'],[
        ('386976',oval('6fc698',40,42,22)+oval('97d5ac',75,67,11)+oval('63b78c',26,79,7)),
        ('284e72',line('M5 33Q26 14 47 33T90 33M8 53Q29 34 50 53T93 53M16 73Q31 61 51 73','628dc3',7)),
        ('4d3669',line('M8 19L84 71M8 40L71 86M25 8L91 53M8 65L72 8M22 82L88 24M47 91L93 48','af8dd5',5))])


if __name__=='__main__':
    hollow()
