'use strict';
(async () => {
  const realm = /^\/transfer\/([123])\/$/.exec(location.pathname)?.[1];
  if (!realm || !isSecureContext) return;
  const names = ['','一服','二服','三服'];
  const games = ['','http://202.189.8.109:67/','http://202.189.23.253:67/','http://103.91.210.16:6868/'];
  const path = '/transfer/' + realm;
  const endpoint = path + '/api/account-transfer';
  const storageKey = 'ashflor.transfer.portal.' + realm;
  const login = document.querySelector('#login');
  for (const field of [login.elements.username, login.elements.password]) {
    field.addEventListener('focus', event => {
      if (event.isTrusted) field.readOnly = false;
    });
  }
  const transfer = document.querySelector('#transfer');
  const status = document.querySelector('[role=status]');
  const done = document.querySelector('#done');
  const target = transfer.elements.realm;
  let token = '';
  let sourceCredentials;
  let pending;
  document.querySelector('#source').textContent = '原服：' + names[realm];
  const messages = {
    username_taken:'目标服已有该账号，请换一个名称。',
    invalid_username:'目标账号名称不符合要求。',
    invalid_password:'目标账号密码不符合要求。',
    login_required:'请重新输入原服账号和密码。',
    source_credentials_required:'请重新输入正确的原服账号和密码。',
    ineligible_account:'该账号暂不支持自助转服。',
    no_character:'原服没有可迁移的角色。',
    transfer_cooldown:'转服冷却尚未结束，请稍后再试。',
    transfer_capacity:'原服待处理的转服申请已满，本次未扣除花瓣，请稍后再试。',
      transfer_refund_full:'返还材料超出背包容量，转服未办理，请整理背包后重试。',
    transfer_unavailable:'原服已有转服记录，请保留原申请并联系服主核对。',
    transfer_forge_review:'原服仍持有锻造名额，请刷新页面并确认解除规则后转服。',
    password_mismatch:'请填写首次提交时设置的目标账号密码。',
    cancelled:'该笔转服已撤销，可重新登录原服。',
  };
  const encode = new TextEncoder();
  const decode = new TextDecoder('utf-8',{fatal:true});

  // Protocols 170 and 171 send the bag and both rows separately after authentication.
  // This fallback cannot see the server's private ownership register.
  let loginQ;
  function countQ(profile) {
    const zenith = 14;
    let offset = 7 + profile.getUint16(5,true) + 1 + 8 + 2 + 8 + 4;
    const stacks = profile.getUint16(offset,true);
    offset += 2;
    let count = 0;
    for (let n=0; n<stacks; n++,offset+=11) {
      if (profile.getUint8(offset+2)===zenith) count += profile.getUint32(offset+3,true);
    }
    const slots = profile.getUint8(offset++);
    for (let n=0; n<slots; n++,offset+=3) {
      if (profile.getUint8(offset+2)===zenith && profile.getUint16(offset,true)!==65535) count++;
    }
    return count;
  }

  function signIn(version, username, password) {
    loginQ = undefined;
    const values = [encode.encode(username),encode.encode(password)];
    if (values[0].length > 64 || values[1].length > 72) return Promise.reject(new Error('账号或密码过长。'));
    const socket = new WebSocket('wss://' + location.host + path + '/ws','binary');
    socket.binaryType = 'arraybuffer';
    return new Promise((resolve,reject) => {
      let finished = false;
      let authToken, profileTimer;
      // The transport splits its byte stream into 16 KiB WebSocket messages.
      // Both the length prefix and the payload can straddle a message boundary.
      const header = new Uint8Array(4);
      let frame = header, used = 0;
      function failOrFinish(error) {
        // Only the server's successful AuthResult can establish a session.
        // Profile is optional and used solely for the local loss estimate.
        if (authToken) close(null,authToken);
        else close(error);
      }
      function close(error,value) {
        if (finished) return;
        finished = true;
        clearTimeout(timer);
        clearTimeout(profileTimer);
        socket.close();
        if (error) reject(error); else resolve(value);
      }
      const timer = setTimeout(() => failOrFinish(new Error('登录超时，请重试。')),12000);
      function send(body) {
        const data = new Uint8Array(body.length+4);
        new DataView(data.buffer).setUint32(0,body.length,true);
        data.set(body,4);
        socket.send(data);
      }
      socket.addEventListener('open',() => {
        const hello = new Uint8Array(7);
        const view = new DataView(hello.buffer);
        hello[0] = 1;
        view.setUint16(1,version.protocol,true);
        view.setUint32(3,version.contentHash,true);
        send(hello);
      });
      socket.addEventListener('message',event => {
        try {
          const chunk = new Uint8Array(event.data);
          for (let p=0; p<chunk.length && !finished;) {
            const take = Math.min(frame.length-used,chunk.length-p);
            frame.set(chunk.subarray(p,p+take),used);
            used += take;
            p += take;
            if (used < frame.length) continue;
            used = 0;
            if (frame === header) {
              const length = new DataView(header.buffer).getUint32(0,true);
              if (!length || length > 1024*1024) throw Error('服务器响应格式异常。');
              frame = new Uint8Array(length);
              continue;
            }
            const buffer = new DataView(frame.buffer);
            const length = buffer.byteLength;
            frame = header;
            const tag = buffer.getUint8(0);
            if (tag===1) {
              if (length<4 || buffer.getUint8(3)!==1) throw Error('服务器版本正在切换，请刷新重试。');
              const auth = new Uint8Array(1+values.reduce((n,v)=>n+2+v.length,0));
              const view = new DataView(auth.buffer);
              let cursor = 1;
              auth[0] = 3;
              for (const value of values) {
                view.setUint16(cursor,value.length,true);
                auth.set(value,cursor+2);
                cursor += 2+value.length;
              }
              send(auth);
            } else if (tag===2) {
              if (length<4 || buffer.getUint8(1)!==0) throw Error('登录失败。请检查原服账号、密码或转服状态。');
              const size = buffer.getUint16(2,true);
              if (!size || size>512 || size+4>length) throw Error('登录响应格式异常。');
              authToken = decode.decode(new Uint8Array(buffer.buffer,4,size));
              if (!authToken) throw Error('登录响应格式异常。');
              if (version.protocol!==170 && version.protocol!==171) return close(null,authToken);
              profileTimer = setTimeout(() => close(null,authToken),1500);
            } else if (tag===3 && authToken) {
              loginQ = countQ(buffer);
              return close(null,authToken);
            }
          }
        } catch (e) { failOrFinish(e); }
      });
      socket.addEventListener('error',()=>failOrFinish(new Error('连接失败，请稍后重试。')));
      socket.addEventListener('close',()=>failOrFinish(new Error('连接中断，请重试。')));
    });
  }

  function showTransfer() {
    const confirmation = transfer.elements.confirmPassword;
    confirmation.disabled = Boolean(pending);
    confirmation.closest('label').hidden = Boolean(pending);
    if (pending) confirmation.value = '';
    login.hidden = true;
    transfer.hidden = false;
    if (pending) {
      target.value = pending.realm;
      target.disabled = true;
      transfer.elements.username.value = pending.username;
      transfer.elements.username.readOnly = true;
      status.textContent = '有一笔申请待确认，请填写首次提交时设置的目标服密码。';
    } else {
      target.disabled = false;
      transfer.elements.username.readOnly = false;
    }
  }

  let version;
  window.opener = null;
  try {
    const responses = await Promise.all([fetch('/transfer/release.json',{cache:'no-store'}),fetch(endpoint,{cache:'no-store'})]);
    if (responses.some(r=>!r.ok)) throw Error();
    const [around,config] = await Promise.all(responses.map(r=>r.json()));
    if (config.realm!==realm || !Number.isInteger(around.protocol) || !Number.isInteger(around.contentHash)) throw Error();
    version = around;
    for (const id of Object.keys(config.targets || {})) {
      if (!/^[123]$/.test(id) || id===realm) continue;
      target.append(new Option(names[id],id));
    }
    if (!target.options.length) throw Error();
    pending = JSON.parse(localStorage.getItem(storageKey)||'null');
    if (pending && (!/^[a-f0-9]{64}$/.test(pending.receipt)||!Object.hasOwn(config.targets,pending.realm))) throw Error();
    if (pending) showTransfer(); else login.hidden = false;
  } catch (_) {
    status.textContent = '转服入口暂未开放，请稍后刷新。';
    return;
  }

  login.addEventListener('submit',async event=>{
    event.preventDefault();
    const button=login.querySelector('button');
    button.disabled=true;
    try {
      const sourceUsername=login.elements.username.value.trim();
      const sourcePassword=login.elements.password.value;
      if (!sourceUsername || !sourcePassword ||
          login.elements.username.readOnly || login.elements.password.readOnly) {
        throw Error(messages.login_required);
      }
      token=await signIn(version,sourceUsername,sourcePassword);
      sourceCredentials={sourceUsername,sourcePassword};
      status.textContent='已登录原服。';
      showTransfer();
    } catch (e) { status.textContent=e.message; }
    finally { login.elements.password.value=''; button.disabled=false; }
  });

  transfer.addEventListener('submit',async event=>{
    event.preventDefault();
    const button=transfer.querySelector('button');
    if (button.disabled) return;
    const confirmation = transfer.elements.confirmPassword;
    if (!pending && (!confirmation.value || confirmation.value !== transfer.elements.password.value)) {
      status.textContent = '两次输入的目标服新密码不一致，请重新确认。';
      confirmation.focus();
      confirmation.select();
      return;
    }
    button.disabled=true;
    try {
      if (!pending) {
        const bytes=crypto.getRandomValues(new Uint8Array(32));
        const receipt=Array.from(bytes,n=>n.toString(16).padStart(2,'0')).join('');
        pending={realm:target.value,username:transfer.elements.username.value.trim(),receipt};
        localStorage.setItem(storageKey,JSON.stringify(pending));
        showTransfer();
      }
      status.textContent='正在办理转服。';
      const requestTransfer = async () => (await fetch(endpoint,{
        method:'POST',cache:'no-store',
        headers:{'Content-Type':'application/json',Authorization:'Bearer '+token},
        body:JSON.stringify({...pending,...sourceCredentials,password:transfer.elements.password.value}),
      })).json();
      let result = await requestTransfer();
      if (result.error === 'transfer_forge_review' && !pending.releaseForgeClaims) {
        let summary = '';
        if (Number.isSafeInteger(result.apexLoss) && Number.isSafeInteger(result.eternalLoss)) {
          const losses = [];
          if (result.apexLoss) losses.push(result.apexLoss+' 个 Apex 材料');
          if (result.eternalLoss) losses.push(result.eternalLoss+' 个永恒材料');
          summary = (losses.length ? '本次转服将损失 '+losses.join('、')+'。' : '当前没有可收回的锻造实物，材料损失为 0。')+'\n';
        } else if (loginQ>0) {
          summary = '登录时你有 '+loginQ+' 件唯一（Q），这部分预计损失 '+loginQ+' 个 Apex。\n仅估算唯一，按原服实际登记并收回的件数结算。\n\n';
        }
        if (window.confirm(summary+'转服成功后，原服独占锻造名额解除，对应成品不带走。普通花瓣照常随迁。\n\n每收回 1 件唯一（Q），只扣 1 个 Apex，其余实付材料退到目标服。\n举例：用 5 个 Apex 锻造的 1 件唯一，转服后该成品消失，目标服收到 4 个 Apex。\n\n其他独占锻造成品每件扣 1 个原材料。已兑换或不存在的成品不退料。请勿先手动放弃唯一，手动放弃不退材料。\n\n确定按此规则转服吗？')) {
          pending.releaseForgeClaims = true;
          localStorage.setItem(storageKey,JSON.stringify(pending));
          result = await requestTransfer();
        } else result = {error:'cancelled'};
      }
      const archiveReview = result.error === 'transfer_archive_review';
      if (result.ok || archiveReview) {
        const gameUrl = new URL(games[Number(pending.realm)]);
        done.href=gameUrl.href;
        if (!archiveReview) localStorage.removeItem(storageKey);
        pending=null;
        token='';
        sourceCredentials=undefined;
        transfer.hidden=true;
        done.hidden=false;
        status.textContent=archiveReview
          ? '目标服角色已激活，原服归档待复核。请使用新账号和密码登录目标服。'
          : '转服完成，正在打开目标服。请使用新账号和密码登录。';
        if (!archiveReview) location.assign(done.href);
      } else {
        if (['username_taken','invalid_username','invalid_password','cancelled','login_required','source_credentials_required','ineligible_account','no_character','transfer_cooldown','transfer_capacity','transfer_refund_full','transfer_forge_review'].includes(result.error)) {
          localStorage.removeItem(storageKey);
          pending=null;
          if (['login_required','source_credentials_required'].includes(result.error)) {
            token='';
            sourceCredentials=undefined;
          }
          if (!token) {transfer.hidden=true;login.hidden=false;} else showTransfer();
        }
        status.textContent=messages[result.error]||'该笔申请正在确认，请使用同一密码重试。';
      }
    } catch (_) {
      status.textContent='未收到结果，请使用首次设置的目标服密码重试。';
    } finally {
      transfer.elements.password.value='';
      confirmation.value='';
      button.disabled=false;
    }
  });
})();
