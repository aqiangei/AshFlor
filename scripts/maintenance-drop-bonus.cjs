'use strict';
// Only the deployment runner calls this, after a verified stopped-save backup.
// Bank time in the normal manual-pause field. Restarting the game or logging
// back in must not start spending it before the player chooses to resume.
const assert=require('node:assert/strict');
function validate(database,{id,stoppedAt,resumedAt}){
  assert(typeof id==='string'&&/^[a-zA-Z0-9_-]{1,100}$/.test(id),'Invalid maintenance identity');
  assert(Number.isSafeInteger(stoppedAt)&&stoppedAt>0,'Invalid stop timestamp');
  assert(Number.isSafeInteger(resumedAt)&&resumedAt>=stoppedAt,'Invalid resume timestamp');
  assert(database?.players&&typeof database.players==='object'&&!Array.isArray(database.players),'Missing players');
}
function apply(database,{id,stoppedAt,resumedAt}){
  validate(database,{id,stoppedAt,resumedAt});
  const day=Math.floor((stoppedAt+8*3600000)/86400000),changes=[];
  for(const player of Object.values(database.players)){
    const bonus=player?.dailyDropBonus;
    if(!bonus||typeof bonus!=='object'||!Number.isSafeInteger(bonus.until)||bonus.day!==day)continue;
    if(typeof bonus.pausedMillis==='number'&&bonus.pausedMillis>0)continue;
    const previous=bonus.maintenanceCredit;
    const credited=previous?.id===id?previous.milliseconds:0;
    assert(Number.isSafeInteger(credited)&&credited>=0,'Invalid previous maintenance credit');
    const remaining=bonus.until-credited-stoppedAt;
    if(!(remaining>0))continue;
    const maximum=(bonus.multiplier===3?4:3)*3600000;
    changes.push({bonus,remaining:Math.min(remaining,maximum)});
  }
  // Validate the whole plan before changing even an in-memory account.
  for(const {bonus,remaining} of changes){
    bonus.until=0;
    bonus.pausedMillis=remaining;
    bonus.maintenanceFreeze={id,stoppedAt,remainingMillis:remaining};
  }
  return {id,stoppedAt,resumedAt,durationMs:resumedAt-stoppedAt,extended:0,paused:changes.length};
}

// Keep the deadline-based fallback for coordinated releases whose rollback
// binaries have not passed the explicit pause compatibility proof.
function extendDeadline(database,{id,stoppedAt,resumedAt}){
  validate(database,{id,stoppedAt,resumedAt});
  const duration=resumedAt-stoppedAt;
  const changes=[];
  for(const player of Object.values(database.players)){
    const bonus=player?.dailyDropBonus;
    if(!bonus||!Number.isSafeInteger(bonus.until)||bonus.pausedMillis>0)continue;
    const previous=bonus.maintenanceCredit;
    const credited=previous?.id===id?previous.milliseconds:0;
    assert(Number.isSafeInteger(credited)&&credited>=0,'Invalid previous maintenance credit');
    if(bonus.until-credited<=stoppedAt||duration<=credited)continue;
    const until=bonus.until+duration-credited;
    assert(Number.isSafeInteger(until),'Bonus deadline overflow');
    changes.push({bonus,until});
  }
  for(const {bonus,until} of changes){
    bonus.until=until;
    bonus.maintenanceCredit={id,milliseconds:duration};
  }
  return {id,stoppedAt,resumedAt,durationMs:duration,extended:changes.length};
}
module.exports={apply,extendDeadline};
if(require.main===module){
  const fs=require('node:fs');
  const [file,id,stop,mode]=process.argv.slice(2);
  assert(mode===undefined||mode==='--extend-deadline','Unknown maintenance bonus mode');
  const db=JSON.parse(fs.readFileSync(file,'utf8'));
  const adjust=mode==='--extend-deadline'?extendDeadline:apply;
  const report=adjust(db,{id,stoppedAt:Number(stop),resumedAt:Date.now()});
  const temporary=file+'.bonus-next';
  const stat=fs.statSync(file);
  const fd=fs.openSync(temporary,'wx',stat.mode&0o777);
  try{
    fs.writeFileSync(fd,JSON.stringify(db));
    if(process.platform!=='win32')fs.fchownSync(fd,stat.uid,stat.gid);
    fs.fsyncSync(fd);
  }finally{fs.closeSync(fd);}
  fs.renameSync(temporary,file);
  console.log(JSON.stringify(report));
}
