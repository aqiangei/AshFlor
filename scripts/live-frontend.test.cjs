'use strict';
const assert = require('node:assert/strict');
const { test } = require('node:test');
const { renderLiveFrontend, readRetiringAssetAliases } = require('./live-frontend.cjs');

const thirdConfig = `server {
 listen 80 default_server;
 root /opt/florrclone-third/current;
 location = /api/server-status { proxy_pass http://127.0.0.1:38788; }
 location = /api/council { proxy_pass http://127.0.0.1:19571; }
 location = /index.html {
   if (-f /var/lib/florr-third/maintenance/enabled) { return 503; }
   sub_filter_once off;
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

test('a reused immutable asset can stay in its earlier release after verification', () => {
  const assets = Object.fromEntries(assetNames.map(name => [name, `/client-assets/sha256-${hashes[name]}/${name}`]));
  const route = Buffer.from(JSON.stringify({
    assetBase: '/client-assets/cpp-release-one/', assets,
    wasmMirror: 'http://103.91.210.16:6868' + assets['bundle.wasm.bin'],
  })).toString('base64url');
  const reused = '/opt/florrclone/releases/cpp-older/bundle.js';
  const home = ['/', '/index.html'].map(uri => [
    `    location = ${uri} {`, `        root ${first};`,
    '        if (-f /var/www/florrclone-maintenance/enabled) { return 503; }',
    `        sub_filter 'FLIX_CLIENT_ASSET_ROUTING' '${route}';`, '    }',
  ].join('\n'));
  const aliases = assetNames.map(name => [
    `    location = ${assets[name]} {`, `        alias ${name === 'bundle.js' ? reused : first + '/' + name};`, '    }',
  ].join('\n'));
  const before = ['/api/server-status /server-guide-live.js', ...home, ...aliases].join('\n');
  const found = readRetiringAssetAliases(before, 'first');
  assert.deepEqual(found['bundle.js'], {path: reused, digest: hashes['bundle.js']});
  const verified = Object.fromEntries(Object.entries(found).map(([name, info]) => [name, info.path]));
  const after = renderLiveFrontend(before, {role: 'first', old: first, release: second,
    assetHashes: {...hashes, 'bundle.js': 'a'.repeat(64)}, mirrorWasmSha256: hashes['bundle.wasm.bin'],
    verifiedRetiringAliases: verified});
  assert(after.includes('alias ' + reused + ';'));
  assert(after.includes('alias ' + second + '/bundle.js;'));
  assert.throws(() => readRetiringAssetAliases(before.replace(reused, '/var/lib/invalid/bundle.js'), 'first'),
    /Unexpected prior active alias/);
});

test('storefront URL is inserted only in the direct third homepage and replaced on later releases', () => {
  const options = {role:'third', old:legacy, release:first, assetHashes:hashes};
  const firstUrl = 'https://store.example/shop/first';
  const nextUrl = 'https://store.example/shop/next';
  const initial = renderLiveFrontend(thirdConfig, {...options, storefrontUrl:firstUrl});
  const updated = renderLiveFrontend(initial, {...options, old:first, release:second, storefrontUrl:nextUrl});
  assert.equal((updated.match(/sub_filter 'FLIX_STOREFRONT_URL'/g) || []).length, 1);
  assert(updated.includes(nextUrl));
  assert(!updated.includes(firstUrl));
  assert.throws(() => renderLiveFrontend(thirdConfig, {...options, storefrontUrl:nextUrl + "';"}), /Invalid storefront URL/);
});
