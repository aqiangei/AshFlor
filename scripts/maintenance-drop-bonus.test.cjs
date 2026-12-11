'use strict';
const {test}=require('node:test');
const assert=require('node:assert/strict');
const {apply}=require('./maintenance-drop-bonus.cjs');
const begin=1796527855000,day=Math.floor((begin+8*3600000)/86400000);
const options={id:'update-test',stoppedAt:begin,resumedAt:begin+600000};
function fixture(){return {users:{private:{id:'private'}},councilPolls:[{votes:{a:1}}],players:{
 active:{totalXP:100,inventory:{rare:{petal_rose:2}},dailyDropBonus:{day,streak:4,multiplier:3,until:begin+120000}},
 expired:{dailyDropBonus:{day,streak:2,multiplier:2,until:begin}},
 paused:{dailyDropBonus:{day,streak:2,multiplier:2,until:0,pausedMillis:300000}},
 yesterday:{dailyDropBonus:{day:day-1,streak:2,multiplier:2,until:begin+100000}},
 absent:{totalXP:20}
}};}
test('maintenance banks remaining time and leaves it paused after restart',()=>{
 const db=fixture(),before=structuredClone(db);const result=apply(db,options);
 assert.equal(result.paused,1);assert.equal(result.extended,0);
 const bonus=db.players.active.dailyDropBonus;
 assert.equal(bonus.until,0);assert.equal(bonus.pausedMillis,120000);
 assert.deepEqual(bonus.maintenanceFreeze,{id:options.id,stoppedAt:begin,remainingMillis:120000});
 assert.equal(bonus.day,day);assert.equal(bonus.streak,4);assert.equal(bonus.multiplier,3);
 db.players.active.dailyDropBonus=before.players.active.dailyDropBonus;assert.deepEqual(db,before);
});
test('retrying the same or a later update never adds paused time',()=>{
 const db=fixture();apply(db,options);const once=structuredClone(db);
 assert.equal(apply(db,options).paused,0);
 assert.equal(apply(db,{...options,resumedAt:begin+900000}).paused,0);
 assert.equal(apply(db,{id:'another-update',stoppedAt:begin+1000000,resumedAt:begin+1200000}).paused,0);
 assert.deepEqual(db,once);
});
test('retrying an older deadline-credit implementation banks the original remainder once',()=>{
 const db=fixture();const bonus=db.players.active.dailyDropBonus;
 bonus.until+=600000;bonus.maintenanceCredit={id:options.id,milliseconds:600000};
 apply(db,{...options,resumedAt:begin+900000});assert.equal(bonus.pausedMillis,120000);
 assert.deepEqual(bonus.maintenanceCredit,{id:options.id,milliseconds:600000});
});
test('zero downtime still pauses and corruptly long deadlines cannot exceed the daily duration',()=>{
 const db=fixture();db.players.active.dailyDropBonus.until=begin+1e10;
 apply(db,{...options,resumedAt:begin});assert.equal(db.players.active.dailyDropBonus.pausedMillis,4*3600000);
});
test('cross-midnight maintenance preserves the original day and cannot turn it into a fresh claim',()=>{
 const stop=20000*86400000-8*3600000-60000;
 const db={players:{a:{dailyDropBonus:{day:Math.floor((stop+8*3600000)/86400000),streak:4,multiplier:3,until:stop+120000}}}};
 const originalDay=db.players.a.dailyDropBonus.day;
 apply(db,{id:'midnight',stoppedAt:stop,resumedAt:stop+120000});
 assert.equal(db.players.a.dailyDropBonus.day,originalDay);assert.equal(db.players.a.dailyDropBonus.pausedMillis,120000);
});
test('bad timestamps and malformed credits fail before any mutation',()=>{
 const db=fixture(),before=structuredClone(db);
 assert.throws(()=>apply(db,{...options,resumedAt:begin-1}));assert.deepEqual(db,before);
 db.players.bad={dailyDropBonus:{day,streak:1,multiplier:2,until:begin+300000,maintenanceCredit:{id:options.id,milliseconds:-1}}};
 const invalid=structuredClone(db);assert.throws(()=>apply(db,options));assert.deepEqual(db,invalid);
});
test('deployment CLI writes atomically and retains file permissions',()=>{
 const fs=require('node:fs'),os=require('node:os'),path=require('node:path'),cp=require('node:child_process');
 const directory=fs.mkdtempSync(path.join(os.tmpdir(),'florr-bonus-freeze-'));
 assert.equal(path.dirname(path.resolve(directory)),path.resolve(os.tmpdir()));
 assert(path.basename(directory).startsWith('florr-bonus-freeze-'));
 try{
  const file=path.join(directory,'inventory.json');fs.writeFileSync(file,JSON.stringify(fixture()),{mode:0o600});
  const result=JSON.parse(cp.execFileSync(process.execPath,[require.resolve('./maintenance-drop-bonus.cjs'),file,'test-cli',String(begin)],{encoding:'utf8'}));
  const saved=JSON.parse(fs.readFileSync(file));assert.equal(result.paused,1);
  assert.equal(saved.players.active.dailyDropBonus.until,0);assert.equal(saved.players.active.dailyDropBonus.pausedMillis,120000);
  assert.equal(fs.existsSync(file+'.bonus-next'),false);
  if(process.platform!=='win32')assert.equal(fs.statSync(file).mode&0o777,0o600);

  fs.writeFileSync(file,JSON.stringify(fixture()));
  const fallback=JSON.parse(cp.execFileSync(process.execPath,[require.resolve('./maintenance-drop-bonus.cjs'),file,'fallback-cli',String(begin),'--extend-deadline'],{encoding:'utf8'}));
  const credited=JSON.parse(fs.readFileSync(file)).players.active.dailyDropBonus;
  assert.equal(credited.until,begin+120000+fallback.durationMs);
  assert.equal(credited.pausedMillis,undefined);
  assert.equal(credited.maintenanceFreeze,undefined);
  assert.deepEqual(credited.maintenanceCredit,{id:'fallback-cli',milliseconds:fallback.durationMs});
 }finally{
  assert.equal(path.dirname(path.resolve(directory)),path.resolve(os.tmpdir()));
  assert(path.basename(directory).startsWith('florr-bonus-freeze-'));fs.rmSync(directory,{recursive:true});
 }
});
