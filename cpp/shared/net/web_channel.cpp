#include "shared/net/web_channel.h"

namespace flix::net::web {
static CouncilHandler councilHandler;
void setCouncilHandler(CouncilHandler handler) { councilHandler=std::move(handler); }
}

#ifdef __EMSCRIPTEN__

#include <emscripten.h>
extern "C" EMSCRIPTEN_KEEPALIVE char* flix_transfer_buffer() {
    static char buffer[1024 + 1048577];
    return buffer;
}
extern "C" EMSCRIPTEN_KEEPALIVE char* flix_council_buffer() { static char buffer[8192]; return buffer; }
extern "C" EMSCRIPTEN_KEEPALIVE const char* flix_council_request(const char* token,const char* body) {
 static std::string result;
 result=flix::net::web::councilHandler?flix::net::web::councilHandler(token,body):"{}";
 return result.c_str();
}

// The JavaScript half lives here rather than in a .js library for the same
// reason canvas.cpp's does: it is the implementation of the C++ declarations
// directly above it, and splitting the two across files is how they drift.
//
// Everything hangs off one registry, Module.flixNet, whose slots hold either a
// channel or a listener. Slot indices are the handles C++ passes around, so a
// closed channel's slot is nulled rather than spliced out -- reusing an index
// for something else while C++ still holds it would be the one bug this design
// can have.
//
// A listener is one of two things, decided by what the runtime is. Under Node
// it is a real HTTP(S) server with a WebSocket upgrade path -- the deployed
// game server. In a page it is an in-page listener: a port number that
// connect() calls from the SAME page resolve to directly, handing the two ends
// a pair of queues instead of a socket. That is what lets one wasm carry both
// halves of the game and play them against each other with no network at all
// (offline/main.cpp); the Listener and Dialer above cannot tell the difference,
// and neither can the protocol.

EM_JS(void, flix_net_init, (), {
  if (Module.flixNet) return;

  const net = {
    slots: [],
    isNode: typeof process !== "undefined" && process.versions && process.versions.node,
    // port -> slot id of an in-page listener. Only a page has these; Node
    // listens on real ports.
    local: {},
    // The names an in-page listener answers to. What a native Listener would
    // be reachable at from its own machine, and nothing else: any other host
    // is a real server somewhere and goes over the network as before.
    isLoopbackHost(host) {
      return host === "127.0.0.1" || host === "localhost" || host === "::1" || host === "[::1]";
    },

    // How long the transport picker waits for /transport-info, and for a
    // WebTransport handshake, before giving up and using WebSocket. Both are
    // one-off costs on the first connection of a page session: a handshake
    // that fails is remembered (see flix_ch_connect) and not tried again.
    infoTimeoutMs: 1500,
    webTransportTimeoutMs: 2500,

    // Called after bytes land in any channel's queue, when set. The Node
    // server sets it (server/main.cpp, flix_wake_on_arrival) to handle them
    // without waiting for its next timer; nothing else does. It may run with
    // the module mid-call -- an in-page pair delivers inside send() -- so
    // whatever it does to reach the module has to happen later.
    onDelivered: null,

    alloc(slot) {
      const reuse = this.slots.indexOf(null);
      if (reuse >= 0) { this.slots[reuse] = slot; return reuse; }
      this.slots.push(slot);
      return this.slots.length - 1;
    },
    get(id) { return (id >= 0 && id < this.slots.length) ? this.slots[id] : null; },
    release(id) { if (id >= 0 && id < this.slots.length) this.slots[id] = null; },

    channel() {
      return {
        listener: false,
        state: 0,
        peer: "",
        forwardedFor: "",
        realIp: "",
        cfConnectingIp: "",
        error: "",
        chunks: [],
        // When each of `chunks` landed, on performance.now(): what lets the
        // C++ side tell how long a message sat here before it was read.
        arrivals: [],
        head: null,
        headAt: 0,
        queued: 0,
        sender: null,
        bufferedFn: null,
        unacknowledgedFn: null,
        closer: null,
        outstanding: 0,
      };
    },

    // Received bytes, appended whole. The reader never re-slices: recv() walks
    // the chunk list with an offset, so a large message is handed out across
    // as many calls as the caller's buffer needs without copying twice. Each
    // is stamped with when it landed.
    deliver(channel, bytes) {
      if (!channel || channel.state === 2 || !bytes || bytes.length === 0) return;
      channel.chunks.push(bytes);
      channel.arrivals.push(performance.now());
      channel.queued += bytes.length;
      if (this.onDelivered) this.onDelivered();
    },

    fail(channel, reason) {
      if (!channel) return;
      if (!channel.error) channel.error = String(reason || "closed");
      channel.state = 2;
    },
  };

  Module.flixNet = net;
});

// --- client ----------------------------------------------------------------

EM_JS(int, flix_ch_connect, (const char* hostPtr, int port), {
  const net = Module.flixNet;
  const host = UTF8ToString(hostPtr);

  // A listener in this very page takes precedence over the network, exactly
  // as a native connect() to 127.0.0.1 reaches whatever is bound on that port
  // locally. The two ends are made together, the sender of each feeding the
  // receive queue of the other, and both are open at once: there is no
  // handshake to wait for when the peer is a function call away. The Dialer
  // still sees Connecting on this call and Open on its next poll, which is
  // the same sequence the network path gives it, only faster.
  if (net.local[port] !== undefined && net.isLoopbackHost(host)) {
    const listener = net.get(net.local[port]);
    if (!listener || !listener.listener) return -1;
    const client = net.channel();
    const server = net.channel();
    const wire = (from, to, peer) => {
      from.peer = peer;
      from.state = 1;
      // Handed over whole and unshared: send() already sliced the bytes out of
      // the heap, so the receiving queue may keep them as they are.
      from.sender = (bytes) => net.deliver(to, bytes);
      // Nothing is ever in flight between two queues in one thread.
      from.bufferedFn = () => 0;
      from.closer = () => net.fail(to, "peer closed");
    };
    // The peer string of the server end is what the account limiter keys on.
    // A page has exactly one player, so the name only has to be stable and
    // not collide with a real address.
    wire(client, server, "loopback:" + port);
    wire(server, client, "loopback");
    const clientId = net.alloc(client);
    listener.pending.push(net.alloc(server));
    return clientId;
  }

  // A page dials its own scheme: a document served over https may not open a
  // ws:// socket, and https is also the only context WebTransport exists in.
  // Node has no page, so it asks for the plain one.
  const secure = typeof location !== "undefined" && location.protocol === "https:";
  const origin = (secure ? "https://" : "http://") + host + ":" + port;
  const channel = net.channel();
  const id = net.alloc(channel);


  const withTimeout = (promise, ms, what) => Promise.race([
    promise,
    new Promise((_, reject) => setTimeout(() => reject(new Error(what + " timed out")), ms)),
  ]);

  const openWebSocket = () => {
    const url = origin.replace(/^http/, "ws") + "/ws";
    // The page has always had WebSocket; Node has had it as a global since
    // 22, which is the floor the deployment already sets for other reasons.
    // There is deliberately no npm fallback -- see the server half below.
    const socket = new WebSocket(url, "binary");
    socket.binaryType = "arraybuffer";
    channel.sender = (bytes) => socket.send(bytes);
    channel.bufferedFn = () => socket.bufferedAmount || 0;
    channel.closer = () => { try { socket.close(); } catch (e) { } };
    socket.onopen = () => { channel.peer = origin; channel.state = 1; };
    socket.onmessage = (event) => {
      const data = event.data;
      if (data instanceof ArrayBuffer) net.deliver(channel, new Uint8Array(data));
      else if (data && data.byteLength !== undefined) net.deliver(channel, new Uint8Array(data.buffer || data));
    };
    socket.onerror = () => { if (!channel.error) channel.error = "websocket error"; };
    socket.onclose = () => net.fail(channel, channel.error || "connection closed");
  };

  const openWebTransport = async (info) => {
    const base = new URL(origin);
    const host = info.host || base.hostname;
    const port = info.port || base.port;
    const path = info.path || "/wt";
    const options = {};
    if (Array.isArray(info.certHashes) && info.certHashes.length > 0) {
      // A development certificate no public CA vouches for is pinned by
      // digest, which is the only way a self-signed localhost setup works
      // without launching the browser with special flags.
      options.serverCertificateHashes = info.certHashes.map((hash) => ({
        algorithm: "sha-256",
        value: Uint8Array.from(atob(hash), (c) => c.charCodeAt(0)),
      }));
    }
    const session = new WebTransport("https://" + host + ":" + port + path, options);
    await withTimeout(session.ready, net.webTransportTimeoutMs, "webtransport handshake");
    const stream = await session.createBidirectionalStream();
    const writer = stream.writable.getWriter();
    const reader = stream.readable.getReader();

    channel.sender = (bytes) => {
      // Tracked by hand because a stream writer has no bufferedAmount: the
      // count goes up when the write is handed over and down when the
      // transport says it took it, which is the same signal.
      channel.outstanding += bytes.length;
      writer.write(bytes).then(
        () => { channel.outstanding -= bytes.length; },
        (e) => { channel.outstanding -= bytes.length; net.fail(channel, e); });
    };
    channel.bufferedFn = () => channel.outstanding;
    channel.closer = () => { try { session.close(); } catch (e) { } };
    channel.peer = origin;
    channel.state = 1;

    (async () => {
      try {
        for (;;) {
          const result = await reader.read();
          if (result.done) break;
          net.deliver(channel, result.value);
        }
      } catch (e) {
        net.fail(channel, e);
        return;
      }
      net.fail(channel, "stream ended");
    })();
  };

  // A WebTransport handshake that failed earlier in this page session is not
  // tried again, and neither is the /transport-info round trip that led to
  // it. Behind a proxy that carries only TCP -- Cloudflare's, for one -- the
  // server still advertises WebTransport on its own port, the handshake can
  // never succeed, and its timeout would otherwise be paid on every
  // reconnect. Per origin, for the life of the tab: the same memo the
  // TypeScript client kept. Storage may be missing (Node) or refuse (a
  // page with site data blocked); either just means trying every time.
  const memoKey = "flix.webtransport.unavailable:" + origin;
  const webTransportRemembered = () => {
    try {
      return typeof sessionStorage !== "undefined" && sessionStorage.getItem(memoKey) !== null;
    } catch (e) { return false; }
  };
  const rememberWebTransportFailure = (why) => {
    try {
      if (typeof sessionStorage !== "undefined") sessionStorage.setItem(memoKey, String(why));
    } catch (e) { }
  };

  (async () => {
    let info = null;
    if (!webTransportRemembered()) {
      try {
        const controller = new AbortController();
        const timer = setTimeout(() => controller.abort(), net.infoTimeoutMs);
        const response = await fetch(origin + "/transport-info",
                                    { signal: controller.signal, cache: "no-store" });
        clearTimeout(timer);
        if (response.ok) info = await response.json();
      } catch (e) {
        // No answer means WebSocket only, which is the safe assumption anyway.
      }
    }

    // Secure context only, because that is what the API requires -- an http
    // origin can never use it however willing the server is.
    const eligible = info && info.webtransport && typeof WebTransport !== "undefined" &&
                     origin.startsWith("https://");
    if (eligible) {
      try {
        await openWebTransport(info);
        return;
      } catch (e) {
        // Anything at all: no UDP path, an untrusted certificate, a timeout.
        // One wasted round trip is the whole cost of trying -- once.
        rememberWebTransportFailure(e);
        if (typeof console !== "undefined") {
          console.warn("[net] webtransport unavailable (" + e + "); using websocket");
        }
      }
    }
    try {
      openWebSocket();
    } catch (e) {
      net.fail(channel, e);
    }
  })();

  return id;
});

// --- server ----------------------------------------------------------------

EM_JS(int, flix_ch_listen,
      (int port, const char* certPtr, const char* keyPtr, const char* rootPtr), {
  const net = Module.flixNet;

  if (!net.isNode) {
    // A page cannot bind a socket, but it can be the other end of its own
    // connect() calls -- see flix_ch_connect. One listener per port, as with
    // a real bind; the certificate and the web root mean nothing here, since
    // there is no HTTP to serve and nobody outside the page to serve it to.
    if (net.local[port] !== undefined) return -1;
    const listener = { listener: true, state: 1, pending: [], closer: null, error: "", port: port };
    const id = net.alloc(listener);
    net.local[port] = id;
    listener.closer = () => { if (net.local[port] === id) delete net.local[port]; };
    return id;
  }

  const fs = require("fs");

  const path = require("path");
  const crypto = require("crypto");

  // Where the client build sits, unless told otherwise: the emitted server
  // module and the client's page land in the same build directory, so the
  // default needs no argument and no guessing.
  const webRoot = path.resolve(UTF8ToString(rootPtr) || __dirname);

  const readPair = (certPath, keyPath) => {
    try {
      const pair = {
        cert: fs.readFileSync(certPath),
        key: fs.readFileSync(keyPath),
        name: path.basename(certPath),
        validTo: null,
        expired: false,
      };
      try {
        const parsed = new crypto.X509Certificate(pair.cert);
        pair.validTo = parsed.validTo;
        pair.expired = new Date(parsed.validTo) < new Date();
        // Only a short-lived certificate may be pinned by digest, which is
        // what lets a self-signed one work with no trust-store setup.
        const days = (new Date(parsed.validTo) - new Date(parsed.validFrom)) / 86400000;
        pair.digest = days <= 14
          ? crypto.createHash("sha256").update(parsed.raw).digest("base64") : null;
      } catch (e) {
        // Unparseable is still servable; TLS will say so if it is not.
      }
      return pair;
    } catch (e) {
      return null;
    }
  };

  const certPath = UTF8ToString(certPtr);
  const keyPath = UTF8ToString(keyPtr);
  let credentials = null;
  if (certPath && keyPath) {
    credentials = readPair(certPath, keyPath);
    if (!credentials) {
      console.warn("[net] cannot read " + certPath + "/" + keyPath + "; http only");
    }
  } else {
    // The named pairs, in the working directory: cert.crt/cert.key, a real
    // certificate put there by hand, and dev-cert.crt/dev-cert.key, the
    // localhost pair `npm run dev:cert` writes. VALIDITY decides, not order --
    // the rule the TypeScript server followed -- because either one can be
    // left lying there past its dates while the other is current. Serving the
    // dead one would cost every browser the connection and cost WebTransport
    // its pinnable digest.
    const found = [readPair("cert.crt", "cert.key"),
                   readPair("dev-cert.crt", "dev-cert.key")].filter(Boolean);
    credentials = found.find((pair) => !pair.expired) || found[0] || null;
  }

  if (credentials && credentials.expired) {
    // Reported, not repaired: scripts/gen-dev-cert.js (`npm run dev:cert`) is
    // the one writer of the dev pair, and a real certificate is renewed by
    // whoever installed it. Two writers is how these files come to disagree.
    console.warn("[net] " + credentials.name + " expired on " + credentials.validTo +
                 "; browsers will refuse it. Run `npm run dev:cert` for a fresh " +
                 "localhost certificate.");
  }
  console.log("[net] serving " + (credentials ? "https" : "http") + " from " + webRoot +
              (credentials ? " (" + credentials.name + ")" : ""));

  const listener = { listener: true, state: 1, pending: [], closer: null, error: "" };
  const id = net.alloc(listener);

  // Published at /transport-info, and the only thing a client needs to decide
  // between the two transports. Absent hashes mean ordinary CA validation.
  const advertisement = { webtransport: false, port: port, path: "/wt" };
  // A digest is published only for a certificate short-lived enough to be
  // pinned. A long-lived one is either publicly trusted already or will not be
  // accepted pinned, and ordinary CA validation is what applies to it.
  if (credentials && credentials.digest) advertisement.certHashes = [credentials.digest];

  // The extensions this actually serves. `application/wasm` is the one that
  // matters: without it the browser will not stream-compile the module and
  // falls back to buffering the whole thing, or refuses it outright.
  const mimeTypes = {
    ".html": "text/html; charset=utf-8",
    ".js": "application/javascript",
    ".mjs": "application/javascript",
    ".wasm": "application/wasm",
    ".json": "application/json",
    ".css": "text/css",
    ".svg": "image/svg+xml",
    ".png": "image/png",
    ".ico": "image/x-icon",
    ".ttf": "font/ttf",
    ".woff2": "font/woff2",
    ".map": "application/json",
    ".data": "application/octet-stream",
    ".txt": "text/plain; charset=utf-8",
  };

  // What this serves, by name: the web build's own files, at the top of the
  // root and nowhere below it. The root is NOT a directory of web content. On
  // every deployed box it is dist/, which is also the server's working
  // directory, so beside the page sit the live database (inventory.json, and
  // inventory.json.tmp while a save is landing) and the certificate pair read
  // at start-up (cert.crt, cert.key). Serving whatever file a path named
  // handed all of them to anyone who asked: every account's password hash,
  // the salt that keeps the address hashes anonymous, and the TLS private
  // key. The list is what the emscripten link emits for the page, the
  // deflated copies build-web.js stages beside them, and the page's icon.
  // The game's content is --embed-file'd into the wasm, so the page needs
  // nothing else from here, and any other path is answered exactly as a
  // missing file is.
  const servedFiles = new Set([
    // The page: bundle.html as the link names it, index.html as it is staged.
    "index.html", "bundle.html", "council.html",
    "workshop.html", "workshop.js", "workshop-model.js", "workshop-mobs.json", "workshop-preview.html",
    // The glue and the module, and the deflated copies the page prefers.
    "bundle.js", "bundle.js.bin", "bundle.wasm", "bundle.wasm.bin",
    // The icon the shell links to (client/web/shell.html).
    "favicon.ico",
    // The single-file pages, where they have been built.
    "offline.html", "offline-asmjs.html",
  ]);

  // Whether a conditional request's validators say the browser already holds
  // this exact file. If-None-Match first, and If-Modified-Since only when it
  // is absent (RFC 9110 13.2.2): an entity tag is the stronger statement, and
  // a client that sent one is asking that question. A GET or HEAD compares
  // tags weakly, so a W/ prefix is ignored, and "*" matches any file that
  // exists. A date is compared in whole seconds, which is all an HTTP date
  // carries, so a file is "not modified" when its mtime, cut to the second,
  // is no later than the date the browser was given.
  const notModified = (request, etag, mtime) => {
    const ifNoneMatch = request.headers["if-none-match"];
    if (typeof ifNoneMatch === "string") {
      return ifNoneMatch.split(",").some((candidate) => {
        const trimmed = candidate.trim();
        const tag = trimmed.startsWith("W/") ? trimmed.slice(2) : trimmed;
        return tag === "*" || tag === etag;
      });
    }
    const ifModifiedSince = request.headers["if-modified-since"];
    if (typeof ifModifiedSince === "string") {
      const since = Date.parse(ifModifiedSince);
      return !Number.isNaN(since) && Math.floor(mtime.getTime() / 1000) * 1000 <= since;
    }
    return false;
  };

  const sendFile = (request, response, file, head) => {
    let body;
    try {
      // BigInt stats for the validator: size and mtime to the nanosecond, so
      // a rebuild that lands within the same millisecond as the file it
      // replaces still changes the tag.
      const stat = fs.statSync(file, { bigint: true });
      if (!stat.isFile()) return false;
      // Strong: these bytes and only these. A wasm that validated as the one
      // before the last rebuild is the exact failure the no-cache below is
      // there to prevent, so the tag changes whenever the file does. (The
      // quote is a character rather than an escaped string: this is the body
      // of an EM_JS, stringified by the preprocessor, and the whole of it is
      // kept free of backslashes.)
      const quote = '"';
      const etag = quote + stat.size.toString(16) + "-" + stat.mtimeNs.toString(16) + quote;
      const headers = {
        // Revalidate every time. This serves a build directory, and the one
        // failure worth designing against is a page still running the wasm
        // from before the last rebuild. The validators are what make that
        // cheap: the shell fetches with cache: 'no-cache'
        // (client/web/shell.html), and an unchanged file is answered 304
        // with no body instead of a megabyte of the same wasm again.
        "Cache-Control": "no-cache",
        "ETag": etag,
        "Last-Modified": stat.mtime.toUTCString(),
      };
      if (notModified(request, etag, stat.mtime)) {
        // Before any read: the browser has these bytes, so neither the disk
        // nor the event loop pays for them.
        response.writeHead(304, headers);
        response.end();
        return true;
      }
      body = head ? null : fs.readFileSync(file);
      headers["Content-Type"] =
          mimeTypes[path.extname(file).toLowerCase()] || "application/octet-stream";
      headers["Content-Length"] = head ? Number(stat.size) : body.length;
      response.writeHead(200, headers);
      response.end(body === null ? undefined : body);
      return true;
    } catch (e) {
      return false;
    }
  };

  const transferConfig = (() => {
    try {
      const realm = process.env.FLIX_TRANSFER_REALM;
      const origin = new URL(process.env.FLIX_TRANSFER_ORIGIN);
      const peers = JSON.parse(process.env.FLIX_TRANSFER_PEERS || "{}");
      const entries = JSON.parse(process.env.FLIX_TRANSFER_ENTRIES || "{}");
      const key = process.env.FLIX_TRANSFER_KEY || "";
      if (!/^[123]$/.test(realm) || !/^[a-f0-9]{64}$/.test(key) ||
          !(origin.protocol === "https:" || origin.hostname === "127.0.0.1")) return null;
      for (const [id, address] of Object.entries(peers)) {
        if (!/^[123]$/.test(id) || id === realm) return null;
        const peer = new URL(address);
        if (!(peer.protocol === "https:" || peer.hostname === "127.0.0.1") ||
            peer.username || peer.password) return null;
        peers[id] = peer.origin;
        const entry = new URL(entries[id]);
        if (!(entry.protocol === "https:" || entry.hostname === "127.0.0.1") ||
            entry.username || entry.password) return null;
        if (entry.pathname !== "/" && entry.pathname !== "/transfer/" + id + "/") return null;
        if (entry.search || entry.hash) return null;
        entries[id] = entry.pathname === "/" ? entry.origin : entry.href;
      }
      return {realm, origin:origin.origin, peers, entries, key};
    } catch (_) { return null; }
  })();
  const transferJobs = new Set();
  const transferReply = (response, status, value) => {
    if (response.destroyed) return;
    response.writeHead(status, {"Content-Type":"application/json; charset=utf-8",
      "Cache-Control":"no-store", "Referrer-Policy":"no-referrer"});
    response.end(JSON.stringify(value));
  };
  const transferLoopback = request => ["127.0.0.1", "::1", "::ffff:127.0.0.1"]
    .includes(request.socket.remoteAddress);
  const transferSecure = request => request.socket.encrypted ||
    (transferLoopback(request) && request.headers["x-forwarded-proto"] === "https");
  const transferInput = async (request, max) => {
    if (request.method !== "POST" || request.headers["content-type"] !== "application/json")
      throw Error("invalid_request");
    let size = 0;
    const chunks = [];
    for await (const chunk of request) {
      size += chunk.length;
      if (size > max) throw Error("invalid_request");
      chunks.push(chunk);
    }
    const parsed = JSON.parse(Buffer.concat(chunks).toString("utf8"));
    if (!parsed || Array.isArray(parsed) || typeof parsed !== "object") throw Error("invalid_request");
    return parsed;
  };
  const transferLocal = (token, action, input) => {
    const payload = JSON.stringify({...input, action:"account-transfer-" + action});
    if (Buffer.byteLength(payload) > 1048576 || token.length > 512) return {error:"invalid_request"};
    const ptr = _flix_transfer_buffer();
    stringToUTF8(token,ptr,1024);
    stringToUTF8(payload,ptr+1024,1048577);
    return JSON.parse(UTF8ToString(_flix_council_request(ptr,ptr+1024)));
  };
  const finishTransferredSource = operation => {
    const snapshot = transferLocal("","source-archive",operation);
    if (!snapshot.ok || snapshot.alreadyDeleted) return snapshot;
    if (snapshot.operation !== operation.operation || !snapshot.account?.id) return {error:"save_pending"};
    const fs = require("node:fs");
    const files = require("node:path");
    const crypto = require("node:crypto");
    const dbOption = process.argv.lastIndexOf("--db");
    const database = files.resolve(dbOption >= 0 ? process.argv[dbOption+1] : "inventory.json");
    const parent = files.dirname(database);
    const archiveDir = files.join(parent,"transfer-archives");
    const archivePath = files.join(archiveDir,operation.operation+".json");
    const syncDirectory = directory => {
      const fd = fs.openSync(directory,"r");
      try { fs.fsyncSync(fd); } finally { fs.closeSync(fd); }
    };
    try {
      try {fs.mkdirSync(archiveDir,{mode:0o700});}
      catch (error) {if (error.code !== "EEXIST") throw error;}
      const dirStat = fs.lstatSync(archiveDir);
      if (!dirStat.isDirectory() || (dirStat.mode & 0o077)) return {error:"save_pending"};
      if (!fs.existsSync(archivePath)) {
        const temp = archivePath+"."+crypto.randomBytes(12).toString("hex")+".tmp";
        try {
          const fd = fs.openSync(temp,"wx",0o600);
          try {fs.writeFileSync(fd,JSON.stringify(snapshot));fs.fsyncSync(fd);}
          finally {fs.closeSync(fd);}
          try {fs.linkSync(temp,archivePath);}
          catch (error) {if(error.code !== "EEXIST") throw error;}
        } finally {
          try {fs.unlinkSync(temp);} catch (error) {if(error.code !== "ENOENT") throw error;}
        }
      }
      const fd = fs.openSync(archivePath,fs.constants.O_RDONLY | fs.constants.O_NOFOLLOW);
      let bytes;
      try {
        const file = fs.fstatSync(fd);
        if (!file.isFile() || (file.mode & 0o077)) return {error:"save_pending"};
        bytes = fs.readFileSync(fd);
        fs.fsyncSync(fd);
      } finally {fs.closeSync(fd);}
      const saved = JSON.parse(bytes);
      if (saved.operation !== operation.operation || saved.account?.id !== snapshot.account.id ||
          !saved.progress || !saved.migration) return {error:"save_pending"};
      syncDirectory(archiveDir);
      syncDirectory(parent);
      const archiveSha256 = crypto.createHash("sha256").update(bytes).digest("hex");
      return transferLocal("","erase-source",{...operation,archiveSha256});
    } catch (_) {
      return {error:"save_pending"};
    }
  };
  const transferRemote = async (origin, action, input) => {
    const response = await fetch(origin + "/internal/account-transfer", {
      method:"POST", headers:{"Content-Type":"application/json",
        "X-Flix-Transfer-Key":transferConfig.key},
      body:JSON.stringify({...input, action}), signal:AbortSignal.timeout(12000), redirect:"error"
    });
    if (!response.ok) throw Error("save_pending");
    return response.json();
  };
  const serveTransfer = async (request, response, internal) => {
    const reply = (status,value) => transferReply(response,status,value);
    if (!transferConfig) return reply(404,{error:"unavailable"});
    if (internal) {
      const supplied = request.headers["x-flix-transfer-key"];
      if (!(transferSecure(request) || transferLoopback(request)) ||
          typeof supplied !== "string" || !/^[a-f0-9]{64}$/.test(supplied) ||
          !require("node:crypto").timingSafeEqual(Buffer.from(supplied), Buffer.from(transferConfig.key)))
        return reply(403,{error:"forbidden"});
      const input = await transferInput(request,1048576);
      if (input.action==="rank-read" || input.action==="rank-award")
        return reply(200,transferLocal("",input.action,input));
      if (!["stage","activate","status"].includes(input.action) ||
          typeof input.operation !== "string" || !/^[a-f0-9]{64}$/.test(input.operation))
        return reply(400,{error:"invalid_request"});
      return reply(200,transferLocal("",input.action,input));
    }
    if (!(transferSecure(request) || transferConfig.origin.startsWith("http://127.0.0.1:") && transferLoopback(request)))
      return reply(403,{error:"secure_connection_required"});
    if (request.method === "GET") {
      return reply(200,{realm:transferConfig.realm,
        targets:Object.fromEntries(Object.keys(transferConfig.peers).map(id => [id,transferConfig.entries[id]]))});
    }
    if (request.headers.origin !== transferConfig.origin) return reply(403,{error:"forbidden"});
    const input = await transferInput(request,4096);
    const {receipt, realm, username, password, sourceUsername, sourcePassword} = input;
    const remote = typeof realm === "string" && /^[123]$/.test(realm) && transferConfig.peers[realm];
    if (!remote || typeof receipt !== "string" || !/^[a-f0-9]{64}$/.test(receipt) ||
        typeof username !== "string" || Buffer.byteLength(username)>64 ||
        typeof password !== "string" || !password || Buffer.byteLength(password)>72)
      return reply(400,{error:"invalid_request"});
    const operationId = require("node:crypto").createHash("sha256").update(receipt).digest("hex");
    if (transferJobs.has(operationId) || transferJobs.size >= 4) return reply(409,{error:"busy"});
    transferJobs.add(operationId);
    try {
      const token = String(request.headers.authorization || "").replace(/^Bearer /,"");
      const operation = {operation:operationId,realm,username};
      const prepared = transferLocal(token,"prepare",{
        ...operation,sourceUsername,sourcePassword,releaseForgeClaims:input.releaseForgeClaims === true
      });
      if (prepared.error) return reply(200,prepared);
      if (prepared.delivered) {
        const finished = finishTransferredSource(operation);
        return reply(200,finished.ok ? {ok:true} : finished);
      }
      if (prepared.state === "frozen") {
        const staged = await transferRemote(remote,"stage",{
          operation:operationId,username,password,expiresAt:prepared.expiresAt,
          progress:prepared.progress,codes:prepared.codes
        });
        if (["username_taken","invalid_username","invalid_password"].includes(staged.error)) {
          const cancelled = transferLocal("","cancel",operation);
          return reply(200,cancelled.ok ? staged : cancelled);
        }
        if (!staged.ok) return reply(200,{error:staged.error === "password_mismatch" ?
          "password_mismatch" : "save_pending"});
        const final = transferLocal("","finalize",operation);
        if (!final.ok) return reply(200,final);
      } else if (prepared.state !== "transferred") {
        return reply(200,{error:"save_pending"});
      }
      const active = await transferRemote(remote,"activate",operation);
      if (!active.ok) return reply(200,{error:"save_pending"});
      const delivered = transferLocal("","delivered",operation);
      if (!delivered.ok) return reply(200,delivered);
      const finished = finishTransferredSource(operation);
      return reply(200,finished.ok ? {ok:true} : finished);
    } catch (_) {
      return reply(503,{error:"save_pending"});
    } finally {
      transferJobs.delete(operationId);
    }
  };

  let transferCursor = "";
  let transferRecoveryRunning = false;
  const recoverTransfers = async () => {
    if (transferRecoveryRunning) return;
    transferRecoveryRunning = true;
    try {
      const result = transferLocal("","pending",{after:transferCursor});
      if (!Array.isArray(result.jobs)) return;
      const jobs = result.jobs;
      transferCursor = jobs.length === 4 ? jobs.at(-1).operation : "";
      await Promise.all(jobs.map(async job => {
        const remote = transferConfig.peers[job.realm];
        if (!remote || transferJobs.size >= 8 || transferJobs.has(job.operation)) return;
        transferJobs.add(job.operation);
        try {
          if (job.delivered) {
            finishTransferredSource(job);
            return;
          }
          if (job.state === "frozen") {
            const status = await transferRemote(remote,"status",job);
            if (!status.ok || typeof status.present !== "boolean") return;
            if (!status.present) {
              transferLocal("","cancel",job);
              return;
            }
            if (!transferLocal("","finalize",job).ok) return;
          }
          const active = await transferRemote(remote,"activate",job);
          if (active.ok && transferLocal("","delivered",job).ok)
            finishTransferredSource(job);
        } catch (_) {
          // A missing reply is inconclusive. Keep the saved state for a
          // later bounded pass, and let other jobs proceed independently.
        } finally {
          transferJobs.delete(job.operation);
        }
      }));
    } finally { transferRecoveryRunning = false; }
  };

  const councilLimits = new Map();
  const onRequest = (request, response) => {
    const url = (request.url || "/").split("?")[0];
    if (url === "/api/account-transfer" || url === "/internal/account-transfer") {
      request.setTimeout(18000,() => request.destroy());
      serveTransfer(request,response,url.startsWith("/internal/")).catch(() =>
        transferReply(response,400,{error:"invalid_request"}));
      return;
    }
    if (url === "/api/council" || url === "/api/workshop-access") {
      // Production Nginx connects from loopback and overwrites X-Real-IP.
      // Rate-limit the visitor, not the shared proxy; never trust this header
      // from a public peer that can choose it themselves.
      const peer=request.socket.remoteAddress || "unknown";
      const realIp=request.headers["x-real-ip"];
      const trustedProxy=peer==="127.0.0.1" || peer==="::1" || peer==="::ffff:127.0.0.1";
      const address=trustedProxy && typeof realIp==="string" && require("node:net").isIP(realIp)
        ? realIp : peer;
      const now=Date.now();
      if(councilLimits.size>=4096) {for(const [key,value] of councilLimits) if(now-value.start>60000)councilLimits.delete(key);}
      if(!councilLimits.has(address)&&councilLimits.size>=4096){response.writeHead(429);response.end();return;}
      let limit=councilLimits.get(address);
      if(!limit || now-limit.start>10000){limit={start:now,count:0};councilLimits.set(address,limit);}
      if(++limit.count>10){response.writeHead(429);response.end();return;}
      if(request.method !== "POST" || request.headers["content-type"] !== "application/json") {
        response.writeHead(405); response.end(); return;
      }
      // JSON + bearer authentication: cross-origin forms cannot submit votes.
      if(request.headers["sec-fetch-site"] === "cross-site") { response.writeHead(403); response.end(); return; }
      const token = String(request.headers.authorization || "").replace("Bearer ", "");
      if(token.length>512) {response.writeHead(400);response.end();return;}
      let data="",size=0;
      request.setEncoding("utf8");
      request.setTimeout(5000,()=>request.destroy());
      request.on("data",chunk=>{size+=Buffer.byteLength(chunk);if(size>4096){request.destroy();return;}data+=chunk;});
      request.on("end",async()=>{
        if(size>4096)return;
        let a=0,b=0;
        try {
          const parsed=JSON.parse(data);
          if (url === "/api/workshop-access" && parsed?.action !== "workshop-access") {
            response.writeHead(400); response.end(); return;
          }
          if(!parsed || Array.isArray(parsed) || typeof parsed!=="object" ||
             Object.keys(parsed).some(key=>!["action","title","id","choice"].includes(key) || typeof parsed[key]!=="string")) {
            response.writeHead(400);response.end();return;
          }
          if (parsed.action?.startsWith("account-transfer-")) {
            response.writeHead(400);response.end();return;
          }
          if (parsed.action === "feedback-binding" && url === "/api/council") {
            const realm = process.env.FLIX_FEEDBACK_REALM;
            const key = process.env.FLIX_FEEDBACK_BINDING_KEY;
            const reply = (code, value) => {
              if (response.destroyed) return;
              response.writeHead(code, {"Content-Type":"application/json; charset=utf-8","Cache-Control":"no-store"});
              response.end(JSON.stringify(value));
            };
            if (!/^[123]$/.test(realm || "") || !/^[a-f0-9]{64}$/.test(key || "")) {
              reply(503, {error:"binding_unavailable"});
              return;
            }
            if (!token) { reply(401, {error:"login_required"}); return; }
            let identity;
            if (Module.flixAuthority) {
              if (typeof Module.flixAuthority.council !== "function") {
                reply(503, {error:"binding_unavailable"});
                return;
              }
              identity = await Module.flixAuthority.council(token, {action:"identity"});
            } else {
              a=_flix_council_buffer();b=a+1024;
              stringToUTF8(token,a,1024);
              stringToUTF8('{"action":"identity"}',b,4097);
              identity=JSON.parse(UTF8ToString(_flix_council_request(a,b)));
            }
            const accountId = identity && identity.me;
            const name = identity && identity.accountName;
            if (typeof accountId !== "string" || !/^[A-Za-z0-9_-]{1,128}$/.test(accountId) ||
                typeof name !== "string" || !name || Buffer.byteLength(name) > 128 ||
                [...name].some(c => c.charCodeAt(0) < 32 || c.charCodeAt(0) === 127)) {
              reply(401, {error:"login_required"});
              return;
            }
            const crypto = require("node:crypto");
            const mac = value => crypto.createHmac("sha256", Buffer.from(key, "hex")).update(value).digest("hex");
            const encode = value => Buffer.from(value, "utf8").toString("hex");
            const value = ["fb1", realm, String(Date.now()), encode(accountId), encode(name)].join(".");
            const signature = mac(value);
            reply(200, {ticket:value + "." + signature});
            return;
          }
          if(Module.flixAuthority && !parsed.action?.startsWith("skin-review-")) {
            if(typeof Module.flixAuthority.council!=="function") {
              response.writeHead(503);response.end();return;
            }
            const shared=await Module.flixAuthority.council(token,parsed);
            if(!response.destroyed) {
              response.writeHead(200,{"Content-Type":"application/json; charset=utf-8","Cache-Control":"no-store"});
              response.end(JSON.stringify(shared));
            }
            return;
          }
          a=_flix_council_buffer();b=a+1024;
          stringToUTF8(token,a,1024);stringToUTF8(data,b,4097);
          const result=UTF8ToString(_flix_council_request(a,b));
          response.writeHead(200,{"Content-Type":"application/json; charset=utf-8","Cache-Control":"no-store"});response.end(result);
        } catch(e) {response.writeHead(400);response.end();}

      });
      return;
    }
    const head = request.method === "HEAD";
    if (request.method !== "GET" && !head) {
      response.writeHead(405, { "Content-Type": "text/plain", "Allow": "GET, HEAD" });
      response.end("method not allowed\n");
      return;
    }

    if(url==="/api/shards") {
      const directory=Module.flixAuthority && typeof Module.flixAuthority.directory==="function"
        ? Module.flixAuthority.directory() : null;
      const body=JSON.stringify(directory);
      response.writeHead(200,{"Content-Type":"application/json","Cache-Control":"no-store"});
      response.end(head?undefined:body);return;
    }
    if (url === "/transport-info") {
      const body = JSON.stringify(advertisement);
      response.writeHead(200, {
        "Content-Type": "application/json",
        "Content-Length": Buffer.byteLength(body),
        "Cache-Control": "no-store",
        // The page is normally served from this very origin, so this is only
        // for a split setup -- a client build served from somewhere else.
        "Access-Control-Allow-Origin": "*",
      });
      response.end(head ? undefined : body);
      return;
    }

    // Decoded, normalised, and required to stay under the root: `..` and an
    // encoded `%2e%2e` are the same request, and neither may leave.
    let decoded;
    try {
      decoded = decodeURIComponent(url);
    } catch (e) {
      response.writeHead(400, { "Content-Type": "text/plain" });
      response.end("bad request\n");
      return;
    }
    const target = path.resolve(webRoot, "." + path.posix.normalize(decoded));
    if (target !== webRoot && !target.startsWith(webRoot + path.sep)) {
      response.writeHead(403, { "Content-Type": "text/plain" });
      response.end("forbidden\n");
      return;
    }

    // The root means its index. In cpp/build-web the client's page is named
    // after its output (bundle.html) rather than index.html, which is the
    // name it is staged into dist/ under, so both are tried. Only the root:
    // no directory below it holds anything of the web build's.
    //
    // Anything off the list is a 404, never a 403, and the same 404 whether
    // or not the file is there: a refusal that differed would tell a probe
    // which of the names it guessed exist.
    const name = path.relative(webRoot, target);
    const candidates = name === "" ? ["index.html", "bundle.html"]
                                   : servedFiles.has(name) ? [name] : [];
    for (const candidate of candidates) {
      if (sendFile(request, response, path.join(webRoot, candidate), head)) return;
    }

    response.writeHead(404, { "Content-Type": "text/plain" });
    response.end(head ? undefined : "not found\n");
  };

  const http = credentials ? require("https") : require("http");
  const server = credentials ? http.createServer(credentials, onRequest) : http.createServer(onRequest);
  if (transferConfig) {
    const recoveryTimer = setInterval(() => recoverTransfers().catch(() => {}),15000);
    recoveryTimer.unref();
    // Realm 1 is the sole election coordinator. No names or inventories leave
    // the realm. Leases end at a common minute boundary even on a lost reply.
    if (transferConfig.realm==="1" && transferConfig.peers["2"] && transferConfig.peers["3"]) {
      let lastMinute=-1;
      const elect=async () => {
        const now=Date.now(), minute=Math.floor(now/60000);
        if (minute===lastMinute || now%60000>30000) return;
        lastMinute=minute;
        const call=(id,action,data) => id==="1" ? transferLocal("",action,data)
          : transferRemote(transferConfig.peers[id],action,data);
        const rows=await Promise.all(["1","2","3"].map(async id => {
          const r=await call(id,"rank-read",{});
          if (!r.ok || !Number.isFinite(r.xp) || r.xp<=0 || !Number.isSafeInteger(r.captured) ||
              Math.abs(Date.now()-r.captured)>90000 || !/^[a-f0-9]{64}$/.test(r.key))
            throw Error("rank_unavailable");
          return {id,xp:r.xp,key:r.key};
        }));
        rows.sort((a,b)=>b.xp-a.xp || Number(a.id)-Number(b.id));
        const winner=rows[0];
        await call(winner.id,"rank-award",{key:winner.key,until:(minute+1)*60000});
      };
      const election=setInterval(()=>elect().catch(()=>{}),5000);
      election.unref();
      server.once("close",()=>clearInterval(election));
    }
    server.once("close",() => clearInterval(recoveryTimer));
  }

  // --- the WebSocket server --------------------------------------------------
  // Written out rather than required from npm, because a dependency here is a
  // dependency no deployed box has. The update ships dist/ and preserves
  // node_modules -- which is the right call, since node_modules holds native
  // builds for that host -- so an npm package this file reaches for is missing
  // on every box until somebody ssh`s in and installs it, and the failure lands
  // as a server that will not start. RFC 6455`s server half is a sha1 in the
  // handshake and a header of at most fourteen bytes per frame; owning that is
  // smaller than living with that failure mode. dist/ now needs nothing
  // installed beside it at all.
  //
  // Optional transport compression keeps the game protocol and old clients intact.
  const wsDeflate = process.env.FLIX_WS_DEFLATE === "1" ? require("zlib") : null;
  const deflateTail = Buffer.from([0, 0, 255, 255]);

  // The RFC`s constant. Hashed with the client`s key, it is the whole of the
  // handshake`s proof that a WebSocket server -- rather than something that
  // echoes headers -- read the request.
  const kAcceptGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  // The ceiling on one message, so that a corrupt or hostile length prefix
  // costs a dropped connection rather than the heap. protocol.h caps an
  // application frame at 1 MiB and transport.cpp hands the transport at most
  // 16 KiB at a time, so nothing legitimate comes close.
  const kMaxMessageBytes = 1 << 20;

  // A frame this side sends: FIN always set, never masked (the RFC forbids a
  // server masking), and header and payload in one allocation so they leave as
  // one write -- two would be two segments on a NODELAY socket.
  const encode = (opcode, payload, compressed = false) => {
    const length = payload.length;
    const headerBytes = length < 126 ? 2 : length < 65536 ? 4 : 10;
    const out = Buffer.allocUnsafe(headerBytes + length);
    out[0] = 0x80 | (compressed ? 0x40 : 0) | opcode;
    if (length < 126) {
      out[1] = length;
    } else if (length < 65536) {
      out[1] = 126;
      out.writeUInt16BE(length, 2);
    } else {
      out[1] = 127;
      // The high half of a 64-bit length. Zero for anything this sends, and
      // kMaxMessageBytes is what keeps that true.
      out.writeUInt32BE(0, 2);
      out.writeUInt32BE(length, 6);
    }
    out.set(payload, headerBytes);
    return out;
  };

  // Every upgraded socket, so that closing the listener closes them too rather
  // than leaving a process alive on sockets nobody will read again.
  const open = new Set();
  let compressionWindow = 0, compressionSpent = 0;
  const wsDeflateOptions = wsDeflate && {
    level: 1, finishFlush: wsDeflate.constants.Z_SYNC_FLUSH
  };

  server.on("upgrade", (request, socket, head) => {
    const refuse = (status, reason, extra) => {
      socket.write("HTTP/1.1 " + status + " " + reason + "\r\n" +
                   (extra || "") + "Connection: close\r\n\r\n");
      socket.destroy();
    };

    const headers = request.headers;
    if (String(headers["upgrade"] || "").toLowerCase() !== "websocket") {
      return refuse(400, "Bad Request");
    }
    // 13 is the only version there has ever been, and the RFC`s answer to any
    // other is to say so rather than to guess.
    if (headers["sec-websocket-version"] !== "13") {
      return refuse(426, "Upgrade Required", "Sec-WebSocket-Version: 13\r\n");
    }
    const key = headers["sec-websocket-key"];
    if (!key) return refuse(400, "Bad Request");

    const response = [
      "HTTP/1.1 101 Switching Protocols",
      "Upgrade: websocket",
      "Connection: Upgrade",
      "Sec-WebSocket-Accept: " +
          crypto.createHash("sha1").update(key + kAcceptGuid).digest("base64"),
    ];
    // Echo the subprotocol when one is offered. Saying nothing means "no
    // subprotocol", which is a valid answer rather than a refusal.
    const offered = String(headers["sec-websocket-protocol"] || "")
                        .split(",").map((name) => name.trim());
    if (offered.indexOf("binary") >= 0) response.push("Sec-WebSocket-Protocol: binary");
    const compress = wsDeflate && String(headers["sec-websocket-extensions"] || "")
      .split(",").some(offer => {
        const params = offer.split(";").map(part => part.trim());
        return params[0] === "permessage-deflate" &&
          (params.length === 1 || (params.length === 2 && params[1] === "client_max_window_bits"));
      });
    if (compress) response.push("Sec-WebSocket-Extensions: permessage-deflate; server_no_context_takeover; client_no_context_takeover");
    socket.write(response.join("\r\n") + "\r\n\r\n");
    // A tick`s worth of state is a few hundred bytes; waiting 40ms for a
    // fuller segment is the whole latency budget.
    socket.setNoDelay(true);

    const channel = net.channel();
    channel.peer = (socket.remoteAddress || "") + ":" + (socket.remotePort || 0);
    // Verbatim, and believed by nobody here: the server decides which of these
    // a proxy in front of it vouches for, from who the peer is (clientAddress
    // in server/account_limits.h). Only the right-hand end of the hop list is
    // kept -- the entries a proxy appended are always the last ones, and the
    // rest is whatever the client chose to write.
    const header = (name) => {
      const value = headers[name];
      return typeof value === "string" ? value.slice(0, 200) : "";
    };
    const hops = typeof headers["x-forwarded-for"] === "string"
        ? headers["x-forwarded-for"].split(",") : [];
    channel.forwardedFor = hops.slice(-8).join(",").slice(-400);
    channel.realIp = header("x-real-ip");
    channel.cfConnectingIp = header("cf-connecting-ip");
    channel.state = 1;
    // An upgraded reverse proxy can empty Node's socket while the browser
    // is still behind. A WebSocket control Pong confirms receipt of every
    // frame ahead of its Ping, through the proxy, without game messages.
    const markerInterval = 16 * 1024;
    let sent = 0;
    let acknowledged = 0;
    let marker = null;
    let markedBytes = 0;
    const mark = (keepAlive = false) => {
      if (!socket.writable) return;
      if (keepAlive) {
        // Do not add more frames to a stalled socket. Retry the same marker
        // so a late Pong can still release the acknowledged snapshot bytes.
        if (socket.writableLength !== 0) return;
      } else if (marker || sent - acknowledged < markerInterval) {
        return;
      }
      if (!marker) {
        marker = crypto.randomBytes(8);
        markedBytes = sent;
      }
      socket.write(encode(0x9, marker));
    };
    // Keep an idle upgraded path alive without requiring game input or a
    // timely Pong. A suspended tab may take arbitrarily long to respond.
    const keepAliveTimer = setInterval(() => {
      if (channel.state === 1) mark(true);
    }, 20_000);
    keepAliveTimer.unref();
    channel.sender = (bytes) => {
      let packed = null;
      // Compression runs inline, so skip small packets and keep a shared
      // time budget across connections. Uncompressed messages remain legal.
      if (compress && bytes.length >= 512) {
        const now = performance.now();
        if (now - compressionWindow >= 50) {
          compressionWindow = now;
          compressionSpent = 0;
        }
        if (compressionSpent < 3) {
          const result = wsDeflate.deflateRawSync(bytes, wsDeflateOptions);
          compressionSpent += performance.now() - now;
          if (result.length - 4 + 32 < bytes.length) packed = result.subarray(0, -4);
        }
      }
      const frame = encode(0x2, packed || bytes, packed !== null);
      socket.write(frame);
      sent += frame.length;
      mark();
    };
    // What Node is holding and has not handed to the kernel: the same question
    // bufferedAmount answers in the page, and the backpressure signal
    // writeAvailable() stops feeding.
    channel.bufferedFn = () => socket.writableLength || 0;
    channel.unacknowledgedFn = () => sent - acknowledged;
    channel.closer = () => { try { socket.end(encode(0x8, Buffer.alloc(0))); } catch (e) { } };
    open.add(socket);

    // A close this side starts: say why in the frame, then stop reading. The
    // socket is ended rather than destroyed so the close frame is actually
    // flushed, and paused so a peer that keeps talking cannot keep this
    // connection`s buffer growing after it has been given up on.
    const drop = (reason, code) => {
      const payload = Buffer.allocUnsafe(2);
      payload.writeUInt16BE(code, 0);
      try { socket.pause(); socket.end(encode(0x8, payload)); } catch (e) { }
      net.fail(channel, reason);
    };

    // `held` is what has arrived and has not parsed into a whole frame yet.
    // `fragments` is a message still being delivered across continuation
    // frames -- which no browser sends, and which the protocol allows.
    let held = head && head.length ? Buffer.from(head) : Buffer.alloc(0);
    let fragments = null;
    let fragmentBytes = 0;
    let fragmentCompressed = false;
    const deliver = (payload, compressed) => {
      if (!compressed) { net.deliver(channel, payload); return; }
      let plain;
      try {
        plain = wsDeflate.inflateRawSync(Buffer.concat([payload, deflateTail]), {
          finishFlush: wsDeflate.constants.Z_SYNC_FLUSH, maxOutputLength: kMaxMessageBytes
        });
      } catch (error) {
        drop("invalid compressed message", error.code === "ERR_BUFFER_TOO_LARGE" ? 1009 : 1002);
        return;
      }
      net.deliver(channel, plain);
    };

    const consume = (chunk) => {
      if (channel.state === 2) return;
      if (chunk && chunk.length) {
        held = held.length === 0 ? chunk : Buffer.concat([held, chunk]);
      }
      for (;;) {
        if (held.length < 2) return;
        const first = held[0];
        const second = held[1];
        const fin = (first & 0x80) !== 0;
        const opcode = first & 0x0f;
        const control = opcode >= 0x8;
        const compressed = (first & 0x40) !== 0;
        if ((first & 0x30) || (compressed && (!compress || control || opcode === 0)))
          return drop("reserved bits set", 1002);
        let length = second & 0x7f;
        let at = 2;
        if (length === 126) {
          if (held.length < 4) return;
          length = held.readUInt16BE(2);
          at = 4;
        } else if (length === 127) {
          if (held.length < 10) return;
          // The high half of the 64-bit length: refused rather than read,
          // since anything in it is orders of magnitude past the cap.
          if (held.readUInt32BE(2) !== 0) return drop("frame too large", 1009);
          length = held.readUInt32BE(6);
          at = 10;
        }
        // Three of the RFC`s rules, and the three a corrupt stream breaks
        // first: a client frame is always masked, a control frame is short and
        // never fragmented, and nothing may claim more than the cap.
        if ((second & 0x80) === 0) return drop("client frame is not masked", 1002);
        if (control && (length > 125 || !fin)) return drop("bad control frame", 1002);
        if (length > kMaxMessageBytes) return drop("frame too large", 1009);
        if (held.length < at + 4 + length) return;

        // Unmasked into a buffer of its own. What is left of `held` is a view
        // onto the same memory the next frame will be read from, so the
        // payload cannot be one.
        const mask = held.subarray(at, at + 4);
        at += 4;
        const payload = Buffer.allocUnsafe(length);
        for (let i = 0; i < length; ++i) payload[i] = held[at + i] ^ mask[i & 3];
        held = held.subarray(at + length);

        if (opcode === 0x8) {                  // close: echo the status back
          try { socket.end(encode(0x8, payload.subarray(0, 2))); } catch (e) { }
          net.fail(channel, "peer closed");
          return;
        }
        if (opcode === 0x9) {                  // ping: the pong carries it back
          try { socket.write(encode(0xa, payload)); } catch (e) { }
          continue;
        }
        if (opcode === 0xa) {
          if (marker && marker.equals(payload)) {
            acknowledged = markedBytes;
            marker = null;
            mark();
          }
          continue;
        }

        if (opcode === 0x0) {                  // continuation
          if (!fragments) return drop("continuation without a start", 1002);
          fragmentBytes += length;
          if (fragmentBytes > kMaxMessageBytes) return drop("message too large", 1009);
          fragments.push(payload);
          if (fin) {
            deliver(Buffer.concat(fragments, fragmentBytes), fragmentCompressed);
            if (channel.state === 2) return;
            fragments = null;
            fragmentBytes = 0;
          }
          continue;
        }
        if (opcode !== 0x1 && opcode !== 0x2) return drop("unknown opcode", 1002);
        if (fragments) return drop("message inside a message", 1002);
        // Text and binary arrive the same way: transport.cpp`s own length
        // prefix is what finds message boundaries, not the opcode.
        if (fin) { deliver(payload, compressed); if (channel.state === 2) return; continue; }
        fragmentCompressed = compressed;
        fragments = [payload];
        fragmentBytes = length;
      }
    };

    socket.on("data", (chunk) => {
      // A throw in here would be an uncaught exception on an event handler,
      // which takes the whole server down over one peer`s bytes.
      try { consume(chunk); } catch (e) { drop(e, 1011); }
    });
    socket.on("error", () => net.fail(channel, "websocket error"));
    // Upgraded HTTP sockets may be half-open after a proxy forwards FIN.
    // Waiting for close while continuing snapshots kept the old account lease
    // forever. EOF ends this WebSocket: notify C++ and close the writable half.
    socket.on("end", () => { open.delete(socket); net.fail(channel, "peer ended"); socket.destroy(); });
    socket.on("close", () => {
      clearInterval(keepAliveTimer);
      open.delete(socket);
      net.fail(channel, "peer closed");
    });

    listener.pending.push(net.alloc(channel));
    // The HTTP parser may have read past the handshake into the first frame.
    if (held.length) { try { consume(null); } catch (e) { drop(e, 1011); } }
  });

  server.listen(port);
  listener.closer = () => {
    for (const socket of open) { try { socket.destroy(); } catch (e) { } }
    open.clear();
    try { server.close(); } catch (e) { }
  };

  // WebTransport is best-effort and entirely optional: the QUIC stack is a
  // native dependency that may not be installed or may not match this host,
  // and it needs the certificate the plain listener can do without. Failing
  // any of that costs the deployment WebTransport and nothing else.
  if (credentials) {
    const esmImport = new Function("specifier", "return import(specifier)");
    esmImport("@fails-components/webtransport").then((module) => {
      const quic = new module.Http3Server({
        port: port,
        host: "::",
        // Signs the QUIC stack's address-validation tokens, which is what
        // stops a spoofed source address from getting a session. It never
        // leaves the process, so a fresh value per boot is right.
        secret: crypto.randomBytes(32).toString("hex"),
        cert: credentials.cert.toString(),
        privKey: credentials.key.toString(),
      });
      quic.startServer();
      return quic.ready.then(() => quic);
    }).then((quic) => {
      advertisement.webtransport = true;
      const previous = listener.closer;
      listener.closer = () => { previous(); try { quic.stopServer(); } catch (e) { } };
      console.log("[net] webtransport listening on udp/" + port);

      (async () => {
        const sessions = quic.sessionStream("/wt").getReader();
        for (;;) {
          const next = await sessions.read();
          if (next.done) break;
          const session = next.value;
          (async () => {
            const channel = net.channel();
            let slot = -1;
            try {
              await session.ready;
              const streams = session.incomingBidirectionalStreams.getReader();
              const first = await streams.read();
              if (first.done || !first.value) throw new Error("no stream");
              const writer = first.value.writable.getWriter();
              const reader = first.value.readable.getReader();
              channel.peer = String(session.peerAddress || "");
              channel.state = 1;
              channel.sender = (bytes) => {
                channel.outstanding += bytes.length;
                writer.write(bytes).then(
                  () => { channel.outstanding -= bytes.length; },
                  (e) => { channel.outstanding -= bytes.length; net.fail(channel, e); });
              };
              channel.bufferedFn = () => channel.outstanding;
              channel.closer = () => { try { session.close(); } catch (e) { } };
              slot = net.alloc(channel);
              listener.pending.push(slot);
              for (;;) {
                const result = await reader.read();
                if (result.done) break;
                net.deliver(channel, result.value);
              }
              net.fail(channel, "stream ended");
            } catch (e) {
              net.fail(channel, e);
              try { session.close(); } catch (ignored) { }
            }
          })();
        }
      })();
    }).catch((e) => {
      console.log("[net] webtransport unavailable (" + e + "); websocket only");
    });
  }

  return id;
});

EM_JS(int, flix_ch_accept, (int listenerId), {
  const listener = Module.flixNet.get(listenerId);
  if (!listener || !listener.listener || listener.pending.length === 0) return -1;
  return listener.pending.shift();
});

// --- both ------------------------------------------------------------------

EM_JS(int, flix_ch_state, (int id), {
  const slot = Module.flixNet.get(id);
  return slot ? slot.state : 2;
});

EM_JS(int, flix_ch_recv, (int id, char* out, int capacity, double* agePtr), {
  const channel = Module.flixNet.get(id);
  if (!channel || channel.listener) return -1;
  // Closed AND drained is the only end-of-stream: bytes that arrived before
  // the close still belong to the caller.
  if (channel.chunks.length === 0) return channel.state === 2 ? -1 : 0;
  // From the oldest chunk only, never across two, so the one age written
  // back is true of every byte handed out.
  const chunk = channel.chunks[0];
  const take = Math.min(capacity, chunk.length - channel.headAt);
  HEAPU8.set(chunk.subarray(channel.headAt, channel.headAt + take), out);
  HEAPF64[agePtr >> 3] = Math.max(0, performance.now() - channel.arrivals[0]);
  channel.headAt += take;
  channel.queued -= take;
  if (channel.headAt >= chunk.length) {
    channel.chunks.shift();
    channel.arrivals.shift();
    channel.headAt = 0;
  }
  return take;
});

EM_JS(int, flix_ch_send, (int id, const char* data, int size), {
  const channel = Module.flixNet.get(id);
  if (!channel || channel.listener || channel.state !== 1 || !channel.sender) return 0;
  try {
    // Copied out of the heap, not a view into it: the transport keeps the
    // bytes past this call and the heap can move under it when memory grows.
    const start = data >>> 0;
    channel.sender(HEAPU8.slice(start, start + size));
    return 1;
  } catch (e) {
    Module.flixNet.fail(channel, e);
    return 0;
  }
});

EM_JS(double, flix_ch_buffered, (int id), {
  const channel = Module.flixNet.get(id);
  if (!channel || channel.listener || !channel.bufferedFn) return 0;
  try { return channel.bufferedFn(); } catch (e) { return 0; }
});

EM_JS(double, flix_ch_unacknowledged, (int id), {
  const channel = Module.flixNet.get(id);
  return channel && channel.unacknowledgedFn ? channel.unacknowledgedFn() : 0;
});

EM_JS(void, flix_ch_close, (int id), {
  const net = Module.flixNet;
  const slot = net.get(id);
  if (!slot) return;
  if (slot.listener) {
    // Anything accepted but never handed to C++ is closed too, rather than
    // left holding a socket nobody will ever read.
    for (const pending of slot.pending) {
      const channel = net.get(pending);
      if (channel && channel.closer) { try { channel.closer(); } catch (e) { } }
      net.release(pending);
    }
    slot.pending.length = 0;
  }
  if (slot.closer) { try { slot.closer(); } catch (e) { } }
  slot.state = 2;
  net.release(id);
});

// The caller owns the buffer. The obvious shape -- return a malloc'd string --
// needs _malloc exported to JavaScript, which is a link setting a caller of
// this header would have no reason to expect it imposes.
EM_JS(void, flix_ch_text, (int id, int which, char* out, int capacity), {
  const slot = Module.flixNet.get(id);
  const fields = ["peer", "error", "forwardedFor", "realIp", "cfConnectingIp"];
  const value = !slot || !fields[which] ? "" : String(slot[fields[which]] || "");
  stringToUTF8(value, out, capacity);
});

namespace flix::net::web {

namespace {

/// One init, lazily, so nothing has to be sequenced against startup order.
void ensureInit() {
    static bool done = false;
    if (done) return;
    flix_net_init();
    done = true;
}

/// Peers, close reasons and forwarding headers are all short -- the upgrade
/// handler caps the headers -- and a caller that wanted more would be logging
/// a JavaScript exception, which is worth truncating rather than allocating
/// for. `which` indexes flix_ch_text's field list: 0 the peer, 1 the close
/// reason, 2-4 the forwarding headers.
std::string text(int channel, int which) {
    char buffer[512] = {0};
    flix_ch_text(channel, which, buffer, static_cast<int>(sizeof buffer));
    return std::string(buffer);
}

} // namespace

int connect(const std::string& host, std::uint16_t port) {
    ensureInit();
    return flix_ch_connect(host.c_str(), static_cast<int>(port));
}

int listen(std::uint16_t port, const std::string& certPath, const std::string& keyPath,
           const std::string& webRoot) {
    ensureInit();
    return flix_ch_listen(static_cast<int>(port), certPath.c_str(), keyPath.c_str(),
                         webRoot.c_str());
}

int accept(int listener) { return flix_ch_accept(listener); }

State state(int channel) { return static_cast<State>(flix_ch_state(channel)); }

int recv(int channel, void* buffer, int capacity, double& ageMillis) {
    return flix_ch_recv(channel, static_cast<char*>(buffer), capacity, &ageMillis);
}

bool send(int channel, const void* data, int size) {
    return flix_ch_send(channel, static_cast<const char*>(data), size) != 0;
}

std::size_t buffered(int channel) {
    const double bytes = flix_ch_buffered(channel);
    return bytes > 0 ? static_cast<std::size_t>(bytes) : 0;
}

std::size_t unacknowledged(int channel) {
    return static_cast<std::size_t>(flix_ch_unacknowledged(channel));
}

void close(int channel) { flix_ch_close(channel); }

std::string peer(int channel) { return text(channel, 0); }
std::string error(int channel) { return text(channel, 1); }

ForwardedHeaders forwarded(int channel) {
    ForwardedHeaders headers;
    headers.forwardedFor = text(channel, 2);
    headers.realIp = text(channel, 3);
    headers.cfConnectingIp = text(channel, 4);
    return headers;
}

} // namespace flix::net::web

#else   // !__EMSCRIPTEN__

namespace flix::net::web {

// Natively there is no JavaScript runtime and transport.cpp uses real sockets;
// these exist so the API links on both builds and a caller can use it without
// an #ifdef of its own. Every one of them fails.
int connect(const std::string&, std::uint16_t) { return kInvalid; }
int listen(std::uint16_t, const std::string&, const std::string&, const std::string&) {
    return kInvalid;
}
int accept(int) { return kInvalid; }
State state(int) { return State::Closed; }
int recv(int, void*, int) { return -1; }
bool send(int, const void*, int) { return false; }
std::size_t buffered(int) { return 0; }
void close(int) {}
std::string peer(int) { return {}; }
std::string error(int) { return {}; }
ForwardedHeaders forwarded(int) { return {}; }

} // namespace flix::net::web

#endif
