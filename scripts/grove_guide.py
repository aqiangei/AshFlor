"""Build the offline Grove field guide from the actual terrain and loot tables."""
import argparse
import base64
from itertools import groupby
import json
from pathlib import Path
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[1]
ZONES = [
    ("三叶原野", 74, 128, "起步", "从露珠瓢虫身上找晨露。捡到双芽和蜜针后，把两种都放进主栏，先提高生命上限。", "grove_dewbug"),
    ("蜜蜡蜂场", 30, 115, "续航", "想补盾就找蜡甲工蜂，想靠命中回血就找吸蜜天蛾。挑战蜂后前留出横移空间。", "grove_queen"),
    ("风铃溪滩", 118, 114, "控距", "找风铃蜗牛拿风铃，拉长花环。配上折苇，能把贴近花心的敌人推开。", "grove_bell_snail"),
    ("腐木菌床", 25, 75, "毒伤", "先用朽髓削甲，再用菌伞减速施毒。花瓣频繁破碎时，加一片绒苔修补。", "grove_colony"),
    ("年轮集市", 73, 79, "采集", "追上长脚草籽找木钱，扩大拾取范围。需要扛伤时换上老年轮，记得给减速留余地。", "canopy_1_2"),
    ("荆棘狩猎场", 122, 74, "近战", "让裂荆先触到满血敌人，再用卷棘把它拉进花环。血量不足时收起卷棘。", "grove_thorn_mantis"),
    ("琥珀矿谷", 30, 32, "破阵", "敲琥珀原石找晶髓。用它抢第一击，再让燧石接手持续灼烧。", "grove_ore_crystal"),
    ("雾丝林", 121, 31, "游击", "用绊丝拖慢追兵，边退边用花环外缘打。雾纱能提供闪避，仍要主动躲开正面攻击。", "grove_weaver"),
    ("蜜心古树", 76, 22, "首领", "先找年轮守卫拿古树髓，防御时回血。再挑战蜜心树王，收集套装花瓣树心。", "canopy_1_4"),
]


# Label anchors are offset from the actual landmarks to leave them visible.
LABELS = [(73, 123), (29, 128), (122, 109), (25, 83), (73, 79),
          (121, 82), (28, 31), (119, 39), (76, 25)]
LANDMARKS = [
    "南边的旗标是起点。沿北侧小径去集市，向西去蜂场，向东去溪滩。",
    "蜂后守在西侧巢室。穿过橙色蜜浆会减速，沿蜂巢外缘可以绕开。",
    "深水无法通行。北边和中段各有一座木桥，南边的浅滩也能涉水通过。",
    "倒木将菌床分成几条窄路。西侧有朽木菌母，往北能找到年轮西站。",
    "两圈木道连接各区。西站、东站和北站均可单向返回集市。",
    "沿荆棘间的缺口向东找棘爪猎蛛，西北角的年轮东站可返回集市。",
    "沿环形矿道向内探索，东北侧木桥连通两段矿道，能少绕一段弯路。",
    "织雾蛛后守在内侧。避开淡紫色蛛网，沿两圈蛛网之间的空隙移动。",
    "树环南北两侧有障碍，绕到侧面接近树王。南侧的年轮北站可返回集市。",
]
HAZARDS = {
    1: ("蜜浆", 60, "grove_wax", "#ff832d"),
    2: ("浅水", 72, "grove_reed", "#66e6fa"),
    7: ("蛛网", 50, "grove_silk", "#d5b1ff"),
}



WORLD_IDS = ("garden", "canopy_grove", "canopy_fen", "canopy_ridge", "canopy_reef", "canopy_hollow", "canopy_crown")
TITLES = ("花园", "蜜芽林", "镜沼", "丹枫岭", "珊瑚湾", "夜晶窟", "天冠庭")
BONUSES = ("", "生命上限提高 5% / 12%", "移速提高 3% / 8%", "转速提高 9% / 22%",
           "拾取距离增加 40 / 100", "法力回复倍率提高 10% / 25%", "花瓣伤害提高 4% / 10%")


def load(name):
    return json.loads((ROOT / name).read_bytes())


def markers(level, num, roster):
    marks = []
    base = level["layers"][0]["data"]
    for layer in level["layers"]:
        for obj in layer.get("objects", []):
            props = {p["name"]: p["value"] for p in obj.get("properties", [])}
            x = (obj["x"] + obj.get("width", 0)/2) / level["tilewidth"]
            y = (obj["y"] + obj.get("height", 0)/2) / level["tileheight"]
            target = -1
            if props.get("pickable"):
                kind, title = "start", "起点"
            elif obj["type"] == "teleporter":
                dest = WORLD_IDS.index(props["targetMap"])
                if dest == num:
                    kind, title = "station", props["label"]
                else:
                    kind, title, target = "gate", "前往" + TITLES[dest], dest
            elif props.get("singular"):
                mob = roster[props["mobs"].split(":")[0]]
                kind, title = mob["role"], mob["zh"]
            else:
                continue
            zone = (base[int(y)*level["width"] + int(x)]-1)//16
            assert zone >= 0, (num,title)
            marks.append([kind, title, zone, x, y, target])
    return marks


def terrain(level, num):
    w,h = level["width"], level["height"]
    base, surface = [l["data"] for l in level["layers"] if l["type"] == "tilelayer"][:2]
    assert len(base) == len(surface) == w*h
    paths = {}
    palette = {}
    for tile in load("maps/"+level["tilesets"][0]["source"])["tiles"]:
        if tile["id"] % 16 >= 12:
            continue
        art = ElementTree.parse(ROOT/"maps"/tile["image"])
        palette[tile["id"]] = next(e.attrib["fill"] for e in art.iter() if e.get("fill","").startswith("#"))
    for y in range(h):
        x = 0
        row = [(surface[i] or base[i]) & 0x0fffffff for i in range(y*w, (y+1)*w)]
        for gid, group in groupby(row):
            n = len(list(group))
            if gid:
                z, v = divmod(gid-1, 16)
                paint = palette[gid-1]
                if num == 1:
                    if v == 4 and z in HAZARDS:
                        paint = HAZARDS[z][3]
                    if v == 5 and z in (2, 6):
                        paint = "#ffeb9c"
                elif 4 <= v <= 7:
                    paint = ("#ff832d","#66e6fa","#d5b1ff","#ffeb9c")[v-4]
                paths.setdefault((z, paint), []).append(f"M{x} {y}h{n}v1h-{n}Z")
            x += n
    return ''.join(f'<path data-z="{z}" fill="{paint}" d="{"".join(parts)}"/>'
                   for (z, paint), parts in paths.items())


def icon(item):
    svg = item["image"]
    assert svg.startswith("<svg")
    return "data:image/svg+xml;base64," + base64.b64encode(svg.encode()).decode()


def catalog(num=1):
    mobs = load("data/mobs.json")
    drops = load("data/mob_drops.json")
    petals = load("data/petals.json")
    level = load("maps/"+WORLD_IDS[num]+".tmj")
    if num == 1:
        roster = load("scripts/grove_roster.json")
        names = {**load("scripts/canopy_petal_names.json"), **load("scripts/grove_petals.json")}
        zones,labels,tips,hazards = ZONES,LABELS,LANDMARKS,list(HAZARDS.values())
    else:
        pack = load(f"scripts/realm{num}.json")
        roster, names, zones = pack["roster"], pack["names"], pack["zones"]
        mobs.update(pack["mobs"])
        drops.update(pack["drops"])
        petals.update(pack["petals"])
        labels = [z[1:3] for z in zones]
        tips = [z[6] for z in zones]
        hazards = [[name, pct, pid, color] for (name,pid,pct),color in
                   zip(pack["hazards"], ("#ff832d","#66e6fa","#d5b1ff"))]
    items = {}
    for key, mob in roster.items():
        mob["hint"] = mob["hint"].replace("腐朽削甲", "朽髓削甲").replace("棘钩", "卷棘").replace("市集", "集市")
        mob["img"] = icon(mobs[key])
        actual = {d["itemType"]: round(sum(p for _, p in d["rarityChances"][0]), 5)
                  for d in drops[key]["drops"]}
        assert actual == mob["drops"], key
        for pid in actual:
            name, desc = names[pid]
            if pid.startswith("bud_"):
                desc = desc.split(" 主栏")[0]
            items[pid] = dict(name=name, desc=desc, img=icon(petals[pid]))
    assert all(z[5] in roster for z in zones)
    assert all(any(i+1 in m["areas"] for m in roster.values()) for i in range(len(zones)))
    core = "、".join(items[f"bud_{num}_{i}"]["name"] for i in range(1,5))
    bonus = f"{TITLES[num]}套装包含{core}。主栏装备其中不同的两种或四种，{BONUSES[num]}。"
    return dict(zones=zones, mobs=roster, petals=items, labels=labels, tips=tips, hazards=hazards,
                marks=markers(level,num,roster), title=TITLES[num], width=level["width"],
                height=level["height"], terrain=terrain(level,num), bonus=bonus, num=num)


PAGE = """<!doctype html>
<html lang="zh-CN"><meta charset="UTF-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>蜜芽林 · 生境与掉落图鉴</title>
<style>
*{box-sizing:border-box}
:root{color-scheme:dark;--ink:#fff4d6;--sage:#b6c9af;--line:#3b5142;--gold:#ffcf70;--dark:#13241f}
body{margin:0;background:#0e1b18;color:var(--ink);font:15px/1.55 "Microsoft YaHei","PingFang SC",sans-serif}
main{max-width:1310px;margin:auto;padding:20px clamp(12px,3vw,42px)}
header,.row,.bar,.entry,.drops,.detail,.tags{display:flex;align-items:center;gap:10px}
header,.bar{justify-content:space-between}
header{margin-bottom:14px}
h1,h2,h3,p{margin:0}
h1{font-size:29px;letter-spacing:.08em}h2{font-size:24px}h3{font-size:16px}
small,footer,.hint{color:var(--sage);font-size:13px}
em{color:var(--gold);font-style:normal;font-weight:700}
section,aside{background:var(--dark);border:1px solid var(--line);border-radius:20px;padding:16px;min-width:0}
.layout{display:grid;grid-template-columns:minmax(0,1fr) minmax(430px,1fr);gap:16px;align-items:start}
.map{position:relative;isolation:isolate;aspect-ratio:1;max-width:67vh;margin:10px auto;background:#0a1714;border-radius:14px;overflow:hidden}
.map{container-type:inline-size}.map svg{width:100%;height:100%;shape-rendering:crispEdges}
path{cursor:pointer}path.muted{opacity:.71}
button{font:inherit;color:inherit;border:1px solid transparent;cursor:pointer}
button:is(:hover,:focus-visible){outline:2px solid var(--ink);outline-offset:1px}
.pin{position:absolute;transform:translate(-50%,-50%);border-radius:9px;background:#10221eee;font-size:clamp(11px,1.05vw,14px);font-weight:bold;white-space:nowrap;padding:3px 7px;box-shadow:0 3px 0 #0d1e1a7a}
.pin[aria-pressed=true]{background:var(--gold);color:#34250d;border-color:#fff4c0}
.note{padding:5px 4px 1px;line-height:1.7}
.tag{color:var(--gold);font-size:12px;border:1px solid #76603e;border-radius:6px;padding:1px 6px}
.detail{background:#233a30;padding:12px;margin:12px 0;border:1px solid #49604e;border-radius:12px;min-height:104px}
.detail img{width:56px}
.detail p{font-size:14px}
.entry{padding:11px 0;border-top:1px solid var(--line)}
.entry:last-child{padding-bottom:0}
.entry>img{width:59px}
.drops{gap:5px;flex-wrap:wrap;margin-top:6px}
.drops button{display:flex;align-items:center;gap:4px;padding:4px 7px;border-radius:8px;background:#253c32;font-size:13px}
.drops button[aria-pressed=true]{background:#4d462b;border-color:var(--gold)}
.drops img{width:23px}
.drops b{color:var(--gold);font-size:12px;font-weight:500}
footer{padding:13px 4px}
@media(max-width:930px){.layout{grid-template-columns:1fr}main{max-width:680px}.map{max-width:none}header{flex-wrap:wrap;gap:3px}}
@media(max-width:490px){section,aside{padding:10px}.entry>img{width:42px}.pin{padding:2px 4px}.bar small{font-size:11px}.detail img{width:42px}.entry{align-items:flex-start}h1{font-size:24px}}
.map .pin{font-size:clamp(10px,3.1cqw,14px);line-height:1.18;padding:1px 5px}
.map.bare .pin{display:none}
#toggle{background:#314b3b;border-radius:7px;color:var(--ink);font-size:12px;padding:3px 7px}
.legend,.hazards{display:flex;flex-wrap:wrap;gap:6px 12px;font-size:13px;align-items:center}
.legend span,.hazards span{display:inline-flex;align-items:center;gap:5px}
.hazards{margin:5px 0 10px;color:var(--sage)}
.marker{display:inline-grid;place-items:center;border-radius:50%;border:1px solid #101e19;font-size:13px;font-weight:bold;width:19px;height:19px;line-height:1;color:#10221d;padding:0;font-style:normal}
.map .marker{position:absolute;transform:translate(-50%,-50%);box-shadow:0 1px 3px #0007;width:5cqw;height:5cqw;font-size:3.5cqw}
.start{background:#c1ff90}.station{background:#aeedff}.boss{background:#ff8b75}
.swatch{width:12px;height:12px;border-radius:3px;display:inline-block}
#route{font-size:14px;color:var(--sage);margin-top:6px}
@container(max-width:330px){.map .pin{font-size:3cqw;padding:0 4px}}
@media(max-width:430px){aside .bar{flex-wrap:wrap}aside h2{font-size:20px}}
.tools,nav,#matches{display:flex;gap:7px;flex-wrap:wrap;align-items:center}
.tools{justify-content:space-between;margin-bottom:12px}
nav button,#matches button,input{font:inherit;border:1px solid var(--line);background:#20362e;color:var(--ink);padding:6px 12px;border-radius:10px}
nav img,#matches img{vertical-align:middle;width:27px;margin-right:6px}
nav button[aria-pressed=true]{background:#465636;border-color:var(--gold);color:var(--gold)}
#matches:not(:empty){margin-bottom:12px}
.marker.gate{background:#fff1b5}.marker.elite{background:#f7bed2}
@media(max-width:540px){nav button{font-size:13px;padding:4px}nav img{width:23px}input{width:100%}}
</style>
<main>
<header><div class="row"><img id="logo" alt="" width="46"><h1 id="heading">蜜芽林</h1><small>生境与掉落图鉴</small></div><div id="totals"></div></header>
<div class="tools"><nav id="worlds"></nav><input id="search" type="search" autocomplete="off" placeholder="搜索怪物或花瓣" aria-label="搜索怪物或花瓣"></div>
<div id="matches"></div>
<div class="layout">
<section><div class="bar"><h3>区域全图</h3><small>点选区域查看掉落</small><button id="toggle">隐藏地名</button></div>
<div class="map" id="map"><svg viewBox="0 0 152 152" aria-hidden="true">__TERRAIN__</svg></div>
<div class="legend"><span><i class="marker start">⚑</i>起点</span><span><i class="marker station">↩</i>回程站</span><span><i class="marker boss">♛</i>首领</span><span><i class="marker elite">◆</i>精英</span><span><i class="marker gate">➜</i>跨图出口</span><span><i class="swatch" style="background:#ffeb9c"></i>桥与地标</span><small>深色地块为障碍</small></div>
<div class="hazards" id="hazards"></div><small>百分比为基础移速比例。主栏装备对应花瓣可免减速。<span id="flow"></span></small>
<div class="note" id="route"></div><div class="note" id="tip"></div></section>
<aside><div class="bar"><div class="row"><img id="localArt" alt="" width="38"><h2 id="zone"></h2><span class="tag" id="role"></span></div><small id="count"></small></div>
<div id="detail" class="detail" aria-live="polite"></div>
<div id="list"></div></aside>
</div>
<footer>点击掉落查看花瓣效果。百分比为每种花瓣的基础独立掉落率，同一只怪物可掉落多种花瓣。<span id="bonus"></span>凑齐三个不同地图的套装花瓣，伤害提高 4%。凑齐六图额外增加 8% 生命上限。</footer>
</main>
<script>

const books=__DATA__;
const el=id=>document.getElementById(id);
let current,zones,mobs,petals,marks,tips,hazards,labels,all;
el('toggle').onclick=()=>{el('toggle').textContent=el('map').classList.toggle('bare')?'显示地名':'隐藏地名'};
function positionLabels(){
 const map=el('map');
 const used=[...document.querySelectorAll('.map .marker')].map(b=>b.getBoundingClientRect());
 const bounds=map.getBoundingClientRect();
 const pins=[...document.querySelectorAll('.map .pin')];
 if(!pins.length||!pins[0].offsetWidth)return;
 const dims=pins.map(b=>[b.offsetWidth,b.offsetHeight]);
 const clamp=(v,a,b)=>Math.max(a,Math.min(v,b));
 pins.forEach((b,i)=>{
  const [w,h]=dims[i], [x,y]=labels[i];
  for(let r=0;r<160;r++){
   const a=r*2.4, dist=Math.sqrt(r)*5;
   const left=clamp(x/current.width*bounds.width+Math.cos(a)*dist-w/2,1,bounds.width-w-1);
   const top=clamp(y/current.height*bounds.height+Math.sin(a)*dist-h/2,1,bounds.height-h-1);
   const L=left+bounds.left,T=top+bounds.top;
   if(r<159&&used.some(p=>L+w+1>p.left&&L<p.right+1&&T+h+1>p.top&&T<p.bottom+1))continue;
   b.style.left=left+w/2+'px';b.style.top=top+h/2+'px';
   used.push({left:L,top:T,right:L+w,bottom:T+h});break;
  }
 });
}
new ResizeObserver(positionLabels).observe(el('map'));
el('toggle').addEventListener('click',positionLabels);
function drawBook(book){
 current=book;
 ({zones,mobs,petals,marks,tips,hazards,labels}=current);
 all=Object.values(mobs);
 el('logo').src=petals['bud_'+book.num+'_4'].img;
 el('heading').textContent=book.title;
 el('bonus').textContent=book.bonus;
 el('totals').innerHTML='<em>'+zones.length+'</em> 个区域　<em>'+all.length+'</em> 种生物　<em>'+Object.keys(petals).length+'</em> 种花瓣';
 const flow={'没膝水':' 没膝水向东','横风带':' 横风带向西','盐汐':' 盐汐向北','暗流':' 暗流向南'}[hazards[1][0]];
 el('flow').textContent=flow ? flow+'可恢复全速。' : hazards[2][0]==='日蚀'?' 日蚀中防御时移速回升至82%。':'';
 el('hazards').innerHTML=hazards.map(([name,rate,key,color])=>'<span><i class="swatch" style="background:'+color+'"></i>'+name+' '+rate+'% · '+petals[key].name+'</span>').join('');
 const map=el('map');
 map.style.aspectRatio=book.width+'/'+book.height;
 map.innerHTML='<svg viewBox="0 0 '+book.width+' '+book.height+'" aria-hidden="true">'+book.terrain+'</svg>';
 marks.forEach(([kind,name,z,x,y,target])=>{
  const b=document.createElement('button');
  b.className='marker '+kind;b.dataset.z=z;
  b.style.left=x/book.width*100+'%';b.style.top=y/book.height*100+'%';
  b.title=name;b.setAttribute('aria-label',name);
  b.textContent={start:'⚑',station:'↩',boss:'♛',elite:'◆',gate:'➜'}[kind]||'◆';
  if(target>0&&books.some(k=>k.num===target))b.dataset.dest=target;
  map.append(b);
 });
 zones.forEach(([name],z)=>{
  const btn=document.createElement('button');
  btn.className='pin';btn.dataset.z=z;btn.textContent=name;
  map.append(btn);
 });
 document.querySelectorAll('nav button').forEach(b=>b.setAttribute('aria-pressed',+b.dataset.dest===book.num));
 positionLabels();
 showZone(0);
}
function go(n){
 const page=books.find(b=>b.num===+n)||books[0];
 drawBook(page);
 if(books.length>1)history.replaceState(null,'','#'+page.num);
}
if(books.length>1){
 el('worlds').innerHTML=books.map(b=>'<button data-dest="'+b.num+'"><img alt="" src="'+b.petals['bud_'+b.num+'_4'].img+'">'+b.title+'</button>').join('');
 el('worlds').onclick=e=>{const b=e.target.closest('[data-dest]');if(b)go(b.dataset.dest)};
}
el('search').oninput=()=>{
 const q=el('search').value.trim();
 const results=[];
 if(q)for(const page of books){
  for(const [id,item] of Object.entries(page.petals)){
   if(!item.name.includes(q))continue;
   const source=Object.values(page.mobs).find(m=>m.drops[id]);
   results.push([page.num,source.areas[0]-1,id,page.title+' · '+item.name,item.img]);
  }
  for(const mob of Object.values(page.mobs))if(mob.zh.includes(q)){
   for(const z of mob.areas)results.push([page.num,z-1,Object.keys(mob.drops)[0],page.zones[z-1][0]+' · '+mob.zh,mob.img]);
  }
 }
 el('matches').innerHTML=results.slice(0,16).map(([n,z,id,text,img])=>'<button data-n="'+n+'" data-zone="'+z+'" data-key="'+id+'"><img alt="" src="'+img+'">'+text+'</button>').join('')||(q?'没有找到对应的怪物或花瓣。':'');
};
el('matches').onclick=e=>{
 const b=e.target.closest('[data-n]');if(!b)return;
 go(b.dataset.n);showZone(+b.dataset.zone);showPetal(b.dataset.key);
 el('matches').innerHTML='';el('search').value='';
};
function showPetal(key){
 const p=petals[key];
 const sources=all.filter(m=>m.drops[key]).map(m=>m.zh);
 el('detail').innerHTML='<img alt="" src="'+p.img+'"><div><h3><em>'+p.name+'</em></h3><p>'+p.desc+'</p><small>可从'+sources.join('、')+'获得</small></div>';
 document.querySelectorAll('[data-item]').forEach(b=>b.setAttribute('aria-pressed',b.dataset.item===key));
}
function showZone(z){
 const [name,x,y,role,tip]=zones[z];
 const local=all.filter(m=>m.areas.includes(z+1));
 const choices=new Set(local.flatMap(m=>Object.keys(m.drops)));
 el('zone').textContent=name;el('role').textContent=role;
 el('count').textContent=local.length+' 种生物 · '+choices.size+' 种掉落';
 el('localArt').src=mobs[zones[z][5]].img;
 el('route').innerHTML='<em>地标　</em>'+tips[z];
 el('tip').innerHTML='<em>'+name+'　</em>'+tip;
 document.querySelectorAll('.pin').forEach(b=>b.setAttribute('aria-pressed',+b.dataset.z===z));
 document.querySelectorAll('path').forEach(b=>b.classList.toggle('muted',+b.dataset.z!==z));
 el('list').innerHTML=local.map(m=>{
  const label={boss:'首领',elite:'精英'}[m.role];
  const drops=Object.entries(m.drops).map(([id,rate])=>'<button data-item="'+id+'"><img alt="" src="'+petals[id].img+'">'+petals[id].name+' <b>'+rate+'%</b></button>').join('');
  return '<div class="entry"><img alt="" src="'+m.img+'"><div><div class="row"><h3>'+m.zh+'</h3>'+(label?'<span class="tag">'+label+'</span>':'')+'</div><div class="hint">'+m.hint+'</div><div class="drops">'+drops+'</div></div></div>';
 }).join('');
 showPetal(choices.values().next().value);
}
el('map').onclick=e=>{const b=e.target.closest('[data-z]');if(b){if(b.dataset.dest)go(b.dataset.dest);else showZone(+b.dataset.z)}};
el('list').onclick=e=>{const b=e.target.closest('[data-item]');if(b)showPetal(b.dataset.item)};
go(location.hash.slice(1));
</script></html>
"""


def main(combined=False):
    parser = argparse.ArgumentParser(description=__doc__)
    name = "Atlas" if combined else "grove"
    parser.add_argument("output", type=Path, nargs="?", default=Path.cwd()/(name+".html"))
    dest = parser.parse_args().output
    books = [catalog(i) for i in range(1,7 if combined else 2)]
    data = json.dumps(books, ensure_ascii=False, separators=(",", ":")).replace("<", "\\u003c")
    html = PAGE.replace("__DATA__", data).replace("__TERRAIN__", "")
    if combined:
        html = html.replace("<title>蜜芽林", "<title>树海六境")
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(html.encode())
    print(dest, len(books), "maps")


if __name__ == "__main__":
    main()
