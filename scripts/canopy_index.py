"""Produce a compact six-map visual index next to the atlas."""
from grove_guide import catalog
from pathlib import Path
import sys
def generate(target):
    page="""<!doctype html><html lang="zh"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
    <title>树海六境</title><style>*{box-sizing:border-box}body{background:#101d1b;color:#fff6db;margin:0;font:16px "Microsoft YaHei",sans-serif}main{max-width:1440px;margin:auto;padding:32px 50px}
    header,section,footer{display:flex;align-items:center;justify-content:space-between}h1{margin:0;font-size:36px;letter-spacing:3px}header{margin-bottom:22px}header div{color:#c3d7ba;font-size:18px}strong{color:#ffda7a}
    article{display:grid;grid-template-columns:repeat(3,1fr);gap:18px}
    a{color:inherit;text-decoration:none;padding:17px;border:1px solid #405649;background:#172d26;border-radius:20px;display:block}a:hover{border-color:#f7d482}section{height:40px}h2{font-size:22px;margin:0}
    small{font-size:14px;color:#b4cfbc}img{width:38px;height:38px}svg{display:block;width:100%;height:296px;margin:10px 0}footer{padding-top:5px;border-top:1px solid #355045}footer span{display:flex;align-items:center;gap:5px;font-size:15px}
    @media(max-width:980px){article{grid-template-columns:1fr 1fr}main{padding:16px}header{flex-wrap:wrap}}
    @media(max-width:660px){article{grid-template-columns:1fr}header div{font-size:14px}}
    </style><main><header><h1>树海六境</h1><div><strong>50</strong> 个生境　 <strong>153</strong> 种生物　 <strong>142</strong> 种花瓣</div></header><article>"""
    for n in range(1,7):
        b=catalog(n)
        width,height=b['width'],b['height']
        svg=b['terrain']
        for kind,title,z,x,y,dest in b['marks']:
            color=dict(start='#dcff83',boss='#fa714d',elite='#ffb4ae',gate='#ffe299',station='#82ebfa')[kind]
            svg+=f'<circle cx="{x}" cy="{y}" r="{2.9 if kind in ("start","boss") else 1.7}" fill="{color}" stroke="#142821" stroke-width=".8"><title>{title}</title></circle>'
        foot=''
        for name,rate,item,color in b['hazards']:
            p=b['petals'][item]
            foot+=f'<span><img src="{p["img"]}">{p["name"]}</span>'
        page+=f"""<a href="Atlas.html#{n}"><section><h2>{b["title"]}</h2><small>{len(b["zones"])} 区 · {len(b["mobs"])} 生物 · {len(b["petals"])} 花瓣</small></section>
        <svg viewBox="0 0 {width} {height}">{svg}</svg><footer>{foot}</footer></a>"""
    target.write_text(page+'</article></main></html>',encoding='utf8')
if __name__=='__main__':generate(Path(sys.argv[1]))
