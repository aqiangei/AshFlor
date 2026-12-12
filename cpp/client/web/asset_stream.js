// Keep one stream for the decoder while replacing an interrupted HTTP reader.
function immutableAssetPath(response) {
  if (!response.url) return '';
  const path = new URL(response.url).pathname;
  return /^\/client-assets\/sha256-[a-f0-9]{64}\/bundle\.(?:js|wasm)(?:\.bin)?$/.test(path) ? path : '';
}

function resumableAssetBody(initial, {controller, reopen, progress, complete, reconnecting,
                                      idleMillis = 25000, wait, range}) {
  const encoding = initial.headers.get('content-encoding');
  const length = Number(initial.headers.get('content-length'));
  const total = (!encoding || encoding === 'identity') && Number.isSafeInteger(length) && length > 0
    ? length : 0;
  const etag = initial.headers.get('etag');
  const assetPath = immutableAssetPath(initial);
  const canResume = reopen && total > 0 && (assetPath || /^"[^"]*"$/.test(etag || ''));
  let reader = initial.body.getReader();
  let received = 0;
  let failures = 0;
  let cancelled = false;

  const timed = async (run) => {
    const timer = setTimeout(() => controller.abort(), idleMillis);
    try { return await run(); }
    finally { clearTimeout(timer); }
  };
  return new ReadableStream({
    async pull(out) {
      while (!cancelled) {
        try {
          if (!reader) {
            await wait(Math.min(failures * 600, 2400));
            if (cancelled) return;
            controller = new AbortController();
            const response = await timed(() => reopen(received, controller.signal, controller));
            if (cancelled) return;
            // A verified digest URL names the same bytes across mirror hosts.
            const sameAsset = assetPath ? immutableAssetPath(response) === assetPath :
              response.headers.get('etag') === etag;
            if (response.status !== 206 ||
                response.headers.get('content-range') !== (range
                  ? `bytes ${range.start + received}-${range.end}/${range.size}`
                  : `bytes ${received}-${total - 1}/${total}`) ||
                !sameAsset ||
                (response.headers.get('content-encoding') || 'identity') !== 'identity') {
              controller.abort();
              out.error(new Error('Resource changed or the server refused the requested byte range'));
              return;
            }
            reader = response.body.getReader();
          }
          const next = await timed(() => reader.read());
          if (cancelled) return;
          if (next.done) {
            if (total && received !== total) throw Error('Resource transfer ended early');
            complete();
            out.close();
            return;
          }
          received += next.value.byteLength;
          if (total && received > total) {
            controller.abort();
            out.error(new Error('Resource exceeded its expected size'));
            return;
          }
          if (next.value.byteLength) failures = 0;
          progress(received, total);
          out.enqueue(next.value);
          return;
        } catch (error) {
          if (cancelled) return;
          controller.abort();
          reader = null;
          if (!canResume || received === 0 || received >= total || ++failures > 4) {
            out.error(error);
            return;
          }
          reconnecting();
        }
      }
    },
    cancel() {
      cancelled = true;
      controller.abort();
      return reader?.cancel().catch(() => {});
    }
  });
}

// Only verified, content-addressed compressed WASM is split. Each range can
// finish on the origin without discarding the bytes already read from a mirror.
async function parallelMirrorAsset(fetchAsset, {mirror, origin, path, progress, wait, reconnecting}) {
  const controllers = new Set();
  let cancelled = false;
  const request = async (url, start, end, controller, headerMillis) => {
    if (cancelled) throw Error('Mirror download cancelled');
    controllers.add(controller);
    const timer = setTimeout(() => controller.abort(), headerMillis);
    try {
      // Keep concurrent 206 responses in separate HTTP cache entries. Chrome
      // otherwise tries to merge sparse writes for the same URL while in flight.
      const segmentUrl = url + '?part=' + start + '-' + end;
      const response = await fetchAsset(segmentUrl, {
        cache: 'force-cache', signal: controller.signal, headers: {Range: `bytes=${start}-${end}`},
      });
      if (response.status !== 206 || immutableAssetPath(response) !== path ||
          (response.headers.get('content-encoding') || 'identity') !== 'identity' ||
          Number(response.headers.get('content-length')) !== end - start + 1) {
        throw Error('Mirror did not return the requested asset range');
      }
      return response;
    } catch (error) {
      controller.abort();
      throw error;
    } finally {
      clearTimeout(timer);
    }
  };

  try {
    const probe = await request(mirror, 0, 0, new AbortController(), 6000);
    const size = Number(/^bytes 0-0\/(\d+)$/.exec(probe.headers.get('content-range') || '')?.[1]);
    await probe.body.cancel();
    // Bound memory on the normal startup path. Low-memory mode streams the
    // serial download and does not enter this function.
    if (!Number.isSafeInteger(size) || size < 4 || size > 16 * 1024 * 1024)
      throw Error('Invalid mirror asset size');

    const received = [0, 0, 0, 0];
    const parts = await Promise.all(received.map(async (_, index) => {
      const start = Math.floor(index * size / received.length);
      const end = Math.floor((index + 1) * size / received.length) - 1;
      const open = async (url, offset, controller, headerMillis) => {
        const response = await request(url, offset, end, controller, headerMillis);
        if (response.headers.get('content-range') !== `bytes ${offset}-${end}/${size}`) {
          controller.abort();
          throw Error('Incorrect mirror content range');
        }
        return response;
      };
      let controller = new AbortController();
      let response;
      try {
        response = await open(mirror, start, controller, 6000);
      } catch {
        reconnecting();
        controller = new AbortController();
        response = await open(origin, start, controller, 25000);
      }
      const stream = resumableAssetBody(response, {
        controller, wait, reconnecting, complete() {},
        range: {start, end, size},
        reopen: (offset, _signal, nextController) => open(origin, start + offset, nextController, 25000),
        progress: count => {
          received[index] = count;
          progress(received.reduce((sum, part) => sum + part, 0), size);
        },
      });
      return new Response(stream).blob();
    }));
    return new Blob(parts);
  } finally {
    cancelled = true;
    for (const controller of controllers) controller.abort();
  }
}
// IndexedDB also works on the HTTP game entrances. Keep one complete package
// per origin, so a release change cannot leave obsolete packages piling up.
async function packedWasmCache(path, bytes, previous=false) {
  if (!/^\/client-assets\/sha256-[a-f0-9]{64}\/bundle\.wasm\.bin$/.test(path)) return null;
  let db;
  try {
    db = await new Promise((resolve, reject) => {
      const request = indexedDB.open('ashflor-client-assets', 1);
      request.onupgradeneeded = () => request.result.createObjectStore('packages');
      request.onsuccess = () => resolve(request.result);
      request.onerror = request.onblocked = reject;
    });
    return await new Promise((resolve, reject) => {
      const tx = db.transaction('packages', bytes ? 'readwrite' : 'readonly');
      const store = tx.objectStore('packages');
      const request = bytes ? store.put({path, bytes}, 'wasm') : store.get('wasm');
      tx.oncomplete = () => resolve(previous ? request.result : (!bytes && request.result?.path === path ? request.result.bytes : null));
      tx.onabort = tx.onerror = reject;
    });
  } catch {
    return null;
  } finally {
    db?.close();
  }
}

// HTTP game entries lack SubtleCrypto. Verify the reconstructed module against
// the same SHA-256 used by its immutable URL before compiling or caching it.
function moduleDigest(bytes) {
  const h = new Uint32Array(8), k = new Uint32Array(64);
  for (let n=2,i=0; i<64; n++) {
    let prime=true;
    for(let d=2;d*d<=n;d++) if(n%d===0){ prime=false; break; }
    if(!prime) continue;
    if(i<8) h[i]=Math.sqrt(n)*4294967296;
    k[i++]=Math.cbrt(n)*4294967296;
  }
  const w=new Uint32Array(64);
  const rotate=(v,r)=>(v>>>r)|(v<<(32-r));
  const end=Math.ceil((bytes.length+9)/64)*64;
  const view=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength);
  for(let off=0;off<end;off+=64){
    if(off+64<=bytes.length){
      for(let j=0;j<16;j++) w[j]=view.getUint32(off+4*j);
    }else{
      w.fill(0,0,16);
      for(let j=0;j<64 && off+j<=bytes.length;j++)
        w[j>>2]|=(off+j===bytes.length?128:bytes[off+j])<<(24-(j%4)*8);
      if(off+64===end) w[15]=bytes.length*8;
    }
    for(let j=16;j<64;j++){
      const x=w[j-15],y=w[j-2];
      w[j]=w[j-16]+(rotate(x,7)^rotate(x,18)^(x>>>3))+w[j-7]+(rotate(y,17)^rotate(y,19)^(y>>>10));
    }
    let a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],z=h[7];
    for(let j=0;j<64;j++){
      const t=z+(rotate(e,6)^rotate(e,11)^rotate(e,25))+((e&f)^(~e&g))+k[j]+w[j];
      const u=(rotate(a,2)^rotate(a,13)^rotate(a,22))+((a&b)^(a&c)^(b&c));
      z=g;g=f;f=e;e=(d+t)|0;d=c;c=b;b=a;a=(t+u)|0;
    }
    h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=z;
  }
  return Array.from(h,x=>x.toString(16).padStart(8,'0')).join('');
}
function patchModule(base, commands, digest) {
  const view=new DataView(commands.buffer,commands.byteOffset,commands.byteLength);
  let pos=0, next=0;
  const word=()=>{const v=view.getUint32(pos,true);pos+=4;return v;};
  const size=word();
  if(!size || size>96*1024*1024) throw Error('Invalid module size');
  const out=new Uint8Array(size);
  while(pos<commands.length){
    const cmd=word(),len=cmd&0x7fffffff, copy=cmd>>>31;
    const input=copy?base:commands, at=copy?word():pos;
    if(!len || next+len>size || at+len>input.length) throw Error('Invalid delta');
    out.set(input.subarray(at,at+len),next);
    next+=len;
    if(!copy) pos+=len;
  }
  if(next!==size || moduleDigest(out)!==digest) throw Error('Wrong module digest');
  return out;
}
async function upgradeCachedModule(previous, assets, fetchAsset, phase) {
  const tag=path=>/^\/client-assets\/sha256-([a-f0-9]{64})\/bundle\.wasm\.bin$/.exec(path)?.[1];
  const from=tag(previous?.path), to=tag(assets['bundle.wasm.bin']);
  const digest=/^\/client-assets\/sha256-([a-f0-9]{64})\/bundle\.wasm$/.exec(assets['bundle.wasm'])?.[1];
  if(!from || !to || from===to || !digest || !previous.bytes) return null;
  const ctrl=new AbortController(),timer=setTimeout(()=>ctrl.abort(),15000);
  try {
    const url='/client-assets/delta-'+from+'-'+to+'.bin';
    const resp=await fetchAsset(url,{signal:ctrl.signal,redirect:'error'});
    if(resp.status!==200 || !(Number(resp.headers.get('content-length'))>0)) return null;
    phase();
    const decode=async body=>{
      const reader=body.pipeThrough(new DecompressionStream('deflate-raw')).getReader();
      const chunks=[];let size=0;
      for(;;){
        const {done,value}=await reader.read();
        if(done)break;
        if((size+=value.length)>96*1024*1024){await reader.cancel();throw Error('Oversize delta');}
        chunks.push(value);
      }
      return new Uint8Array(await new Blob(chunks).arrayBuffer());
    };
    const patch=await decode(resp.body);
    const base=await decode(new Response(previous.bytes).body);
    return patchModule(base,patch,digest);
  } finally {clearTimeout(timer);}
}
