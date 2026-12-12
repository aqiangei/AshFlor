const assert = require('node:assert/strict'), fs = require('node:fs'), vm = require('node:vm');
const {combineRanking} = require('./unified-council.cjs');
const player = (id,apexCount,qCount=0)=>({id,name:id,apexCount,qCount,level:10,levelScore:9,recordedSeconds:3600});
const rows = combineRanking([{realm:1,players:[player('a',2)]},{realm:2,players:[player('b',1)]},{realm:3,players:[player('c',0)]}]);
assert.deepEqual(rows.map(r=>r.units),[1037868,1012132,950000]);
const equal=combineRanking([{realm:1,players:[player('q',0,1),player('a',5),player('both',15,1)]}]);
assert.deepEqual(equal.map(r=>r.units),[1025000,987500,987500]);
assert.throws(()=>combineRanking([{realm:1,players:[player('bad',0,-1)]}]));
const empty=combineRanking([{realm:1,players:[player('a',0),player('b',0)]}]);assert.equal(empty[0].units,1500000);assert.ok(Math.abs(empty[0].activityWeight-.50)<1e-12);
for(const [file,gateway] of [['./council.html',true],['../../../cpp/client/web/council.html',false]]){
 const html=fs.readFileSync(require('node:path').resolve(__dirname,file),'utf8');const js=html.match(/<script>([\s\S]*?)<\/script>/)[1];new vm.Script(js);
 assert.ok(html.includes('<th>Apex 总数</th><th>Unique 总数</th>'));
 assert.ok(html.includes('当前 Unique 花瓣') && !html.includes('唯一花瓣'));
 const node=(tag,text)=>({tag,text,setAttribute(k,v){this[k]=v},dataset:{},children:[],append(...nodes){this.children.push(...nodes)},replaceChildren(){this.children=[]}});
 const elements={};const $=id=>elements[id]??=(Object.assign(node(id),{value:''}));
 const ctx={node,$,closePlayer(){},ranking:rows,currentAccount:'',duration:String,realmName:String,pct:String,rankingTarget:0};
 const fn=js.match(/function renderRanking\([^\n]*\n[\s\S]*?\n}/)[0];vm.runInNewContext(fn,ctx);ctx.renderRanking({players:rows,pagination:{page:1,pages:1,matches:3,query:''}});
 assert.equal($('players').children.length,3);assert.deepEqual($('players').children.map(tr=>tr.children[5].text),[2,1,0]);assert.ok($('players').children.every(tr=>tr.children.length===8&&tr.children.every(c=>c.tag==='td')));assert.deepEqual($('players').children.map(tr=>tr.children[6].text),[0,0,0]);
 let selected;ctx.togglePlayer=(p,row,button)=>{selected=p.id;assert.equal(row.children[1].children[0],button);};
 const first=$('players').children[0];first.onclick();assert.equal(selected,rows[0].id);
 assert.equal(first.children[1].children[0]['aria-expanded'],'false');
 assert.doesNotMatch(html,/id="player-dialog"/);
}
console.log('Gateway allocation and both ranking pages passed');
