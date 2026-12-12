'use strict';
// Copy unchanged spans of the uncompressed module. Compressed offsets shift
// even for small edits. Store literal runs and compress the instructions once.
const fs = require('node:fs');
const zlib = require('node:zlib');
const crypto = require('node:crypto');
function delta(base, next) {
  const index = new Map();
  const stride = 64;
  const key = (b,i) => Math.imul(b.readUInt32LE(i), 16777619) ^ b.readUInt32LE(i+12);
  for (let i=0; i+stride<=base.length; i+=stride) index.set(key(base,i),i);
  const buf = Buffer.alloc(next.length*2+128);
  let at = 0;
  function word(n) { buf.writeUInt32LE(n,at); at+=4; }
  word(next.length);
  let start=0;
  function literal(end) {
    if (start===end) return;
    word(end-start); next.copy(buf,at,start,end); at+=end-start;
  }
  for (let i=0; i+stride<=next.length;) {
    let src=index.get(key(next,i));
    if (src===undefined || !next.subarray(i,i+stride).equals(base.subarray(src,src+stride))) { i++; continue; }
    let end=i+stride;
    while (end<next.length && next[end]===base[src+end-i]) end++;
    while (i>start && src>0 && next[i-1]===base[src-1]) { i--; src--; }
    literal(i);
    word(0x80000000 + end-i); word(src);
    start=i=end;
  }
  literal(next.length);
  return zlib.deflateRawSync(buf.subarray(0,at),{level:9});
}
if (require.main === module) {
  const [prior, current, output] = process.argv.slice(2);
  const old=fs.readFileSync(prior), next=fs.readFileSync(current);
  const patch=delta(old,next);
  fs.writeFileSync(output,patch);
  console.log('Delta bytes',patch.length,'target',crypto.createHash('sha256').update(next).digest('hex'));
}
module.exports=delta;
