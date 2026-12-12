'use strict';
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const src = fs.readFileSync(require.resolve('../cpp/client/web/transfer/portal.js'), 'utf8');
const loginScript = src.slice(src.indexOf('  const encode ='), src.indexOf('  function showTransfer()'));

function packet(bytes) {
  const frame = Buffer.alloc(4 + bytes.length);
  frame.writeUInt32LE(bytes.length);
  frame.set(bytes,4);
  return frame;
}

async function login(mode) {
  class Socket {
    addEventListener(name, fn) {
      this[name] = fn;
      if (name === 'open') queueMicrotask(fn);
    }
    close() {}
    send(request) {
      const receive = bytes => this.message({data:Uint8Array.from(bytes).buffer});
      if (request[4] === 1) {
        const hello = packet([1,0,0,1]);
        receive(hello.subarray(0,2));
        receive(hello.subarray(2));
        return;
      }
      assert.equal(request[4],3);
      if (mode === 'invalid') return receive(packet([2,1,0,0]));
      if (mode === 'oversize') return receive([1,0,16,0]);
      const auth = packet([2,0,2,0,79,75]);
      if (mode === 'no-profile') return receive(auth);
      if (mode === 'invalid-profile') return receive(Buffer.concat([auth,packet([3])]));
      // 4-byte username, 3200 inventory stacks and one equipped Unique.
      const profile = Buffer.alloc(36 + 3200*11 + 4);
      profile[0] = 3;
      profile.writeUInt16LE(4,5);
      profile.writeUInt16LE(3200,34);
      const last = 36 + 3199*11;
      profile[last+2] = 14;
      profile.writeUInt32LE(2,last+3);
      profile[last+11] = 1;
      profile[last+14] = 14;
      const stream = Buffer.concat([auth,packet(profile)]);
      for (let i=0; i<stream.length; i+=mode) receive(stream.subarray(i,i+mode));
    }
  }
  return vm.runInNewContext(loginScript + `
    signIn({protocol:170,contentHash:633257208},'user','test').then(token=>[token,loginQ])
  `, {TextEncoder,TextDecoder,WebSocket:Socket,location:{host:'localhost'},path:'/transfer/1',setTimeout,clearTimeout});
}

for (const chunk of [1, 11, 16384, 65536]) {
  test('profile and authentication at chunk size '+chunk,async () => {
    const [token,count] = await login(chunk);
    assert.equal(token,'OK');
    assert.equal(count,3);
  });
}
for (const mode of ['no-profile','invalid-profile']) {
  test('optional profile: '+mode,async () => {
    const [token,count] = await login(mode);
    assert.equal(token,'OK');
    assert.equal(count,undefined);
  });
}
test('failed authentication and invalid framing cannot log in',async () => {
  await assert.rejects(login('invalid'), /登录失败/);
  await assert.rejects(login('oversize'), /响应格式异常/);
});
