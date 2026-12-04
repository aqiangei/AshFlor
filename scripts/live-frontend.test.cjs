'use strict';
const assert = require('node:assert/strict');
const { test } = require('node:test');
const { renderLiveFrontend } = require('./live-frontend.cjs');

const thirdConfig = `server {
 listen 80 default_server;
 root /opt/florrclone-third/current;
 location = /server-guide-live.js { alias /var/lib/ashflor-server-guide/live.js; }
 location = /api/server-status { proxy_pass http://127.0.0.1:18793; }
 location = /api/council { proxy_pass http://127.0.0.1:19571; }
 location = /index.html {
   if (-f /var/lib/florr-third/maintenance/enabled) { return 503; }
   sub_filter_once off;
   sub_filter '</body>' '<script src="/server-guide-live.js"></script></body>';
 }
 location / {
   if (-f /var/lib/florr-third/maintenance/enabled) { return 503; }
   proxy_pass http://127.0.0.1:38788;
 }
}
`;
const assetNames = ['bundle.js', 'bundle.wasm', 'bundle.js.bin', 'bundle.wasm.bin'];
const hashes = Object.fromEntries(assetNames.map((name, i) => [name, String(i + 1).repeat(64)]));
const legacy = '/opt/florrclone-third/current';
const first = '/opt/florrclone/releases/cpp-release-one';
const second = '/opt/florrclone/releases/cpp-release-two';

test('a direct third vhost keeps its gate and routes while rolling forward asset digests', () => {
  const firstConfig = renderLiveFrontend(thirdConfig, {
    role: 'third', old: legacy, release: first, assetHashes: hashes,
  });
  const secondConfig = renderLiveFrontend(firstConfig, {
    role: 'third', old: first, release: second,
    assetHashes: { ...hashes, 'bundle.wasm.bin': '9'.repeat(64) },
  });
  for (const line of thirdConfig.split('\n').filter(line => line.trim())) {
    assert(secondConfig.includes(line));
  }
  assert.equal((secondConfig.match(/location = \/client-assets\/sha256-/g) || []).length, 5);
  assert.equal((secondConfig.match(/sub_filter 'FLIX_CLIENT_ASSET_ROUTING'/g) || []).length, 1);
  assert(secondConfig.includes(first + '/bundle.wasm.bin'));
  assert(secondConfig.includes(second + '/bundle.wasm.bin'));
  assert(secondConfig.includes('add_header Access-Control-Allow-Origin "*";'));
});

test('a direct third vhost fails preflight if its index maintenance gate is missing', () => {
  assert.throws(() => renderLiveFrontend(thirdConfig.replace('if (-f /var/lib/florr-third/maintenance/enabled)',
    'if (-f /missing/enabled)'), {
    role: 'third', old: legacy, release: first, assetHashes: hashes,
  }), /maintenance gate/);
});
