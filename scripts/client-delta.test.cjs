const test=require('node:test');
const assert=require('node:assert/strict');
const vm=require('node:vm'), fs=require('node:fs'), crypto=require('node:crypto'),zlib=require('node:zlib');
const delta=require('./client-delta.cjs');
const {moduleDigest,patchModule,upgradeCachedModule}=vm.runInNewContext(
  fs.readFileSync(__dirname+'/../cpp/client/web/asset_stream.js','utf8')+
  '\n({moduleDigest,patchModule,upgradeCachedModule})',
  {Response,Blob,DecompressionStream,AbortController,setTimeout,clearTimeout});
const sha=b=>crypto.createHash('sha256').update(b).digest('hex');
test('client update verifies SHA-256 on HTTP including padding boundaries',()=>{
  for(const n of [0,1,54,55,56,63,64,65,65536]){
    const b=crypto.randomBytes(n);
    assert.equal(moduleDigest(b),sha(b));
  }
});
test('reuse matching blocks and reject corruption or stale base',async()=>{
  const a=crypto.randomBytes(4096);
  const b=Buffer.concat([Buffer.from('abc'),a.subarray(0,1701),a.subarray(1723),Buffer.from('xyz')]);
  const packed=delta(a,b),commands=zlib.inflateRawSync(packed);
  assert.ok(packed.length<b.length/4);
  assert.deepEqual(Buffer.from(patchModule(a,commands,sha(b))),b);
  assert.throws(()=>patchModule(Buffer.alloc(a.length),commands,sha(b)));
  assert.throws(()=>patchModule(a,commands.subarray(0,-1),sha(b)));
  const prev={path:'/client-assets/sha256-'+sha(a)+'/bundle.wasm.bin',bytes:zlib.deflateRawSync(a)};
  const assets={'bundle.wasm.bin':'/client-assets/sha256-'+sha(packed)+'/bundle.wasm.bin','bundle.wasm':'/client-assets/sha256-'+sha(b)+'/bundle.wasm'};
  const apply=response=>upgradeCachedModule(prev,assets,async()=>response,()=>{});
  assert.equal(await apply(new Response('',{status:404})),null);
  const bytes=await apply(new Response(packed,{headers:{'content-length':String(packed.length)}}));
  assert.deepEqual(Buffer.from(bytes),b);
});
