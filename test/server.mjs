// The page's web server for the tests, which can also fail.
import { createServer } from 'node:http';
import { spawnSync } from 'node:child_process';
import { readFile } from 'node:fs/promises';
import path from 'node:path';
import { gzipSync } from 'node:zlib';

const ROOT = path.resolve(import.meta.dirname, '..');
const TYPES = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.svg': 'image/svg+xml', '.wasm': 'application/wasm', '.png': 'image/png', '.webmanifest': 'application/manifest+json' };

const PLAIN = new Set(['.xz', '.png']);

// packs: as GitHub Pages for a browser that takes gzip, parts are of the packed file, but for the types in PLAIN; or the one path that
// is packed whatever its type. shifted: a path whose parts begin a byte too early.
// web: the folder. sentOf: { path: bytes }. noRange: it always sends all. spoiled: a path whose next answer has a wrong byte.
// serve: files that stand in for the ones in web/, by path ('/builds.json').
// asked: { path: what came after its last '?' }. held: a path that is answered (404) only after release(). down: no connection. cut: { path: bytes }, where the next answer for it breaks off.
export async function startServer(WEB = path.join(ROOT, 'web')) {
  const packed = {}, server = { web: WEB, packs: false, shifted: '', serve: {}, sentOf: {}, noRange: false, spoiled: '', down: false, cut: {}, requests: [], asked: {}, ranges: [], sent: 0, pageLoads: 0 };
  const http = createServer(async (q, r) => {
    if (server.down) { q.socket.destroy(); return; }
    const p = decodeURIComponent(new URL(q.url, 'http://x').pathname);
    server.asked[p] = new URL(q.url, 'http://x').search.slice(1);
    server.requests.push(p);
    if (p === '/sub/') server.pageLoads++;
    if (server.held && p.endsWith(server.held)) await new Promise(done => { server.release = done; });
    try {
      const name = p.replace(/^\/sub/, '').replace(/\/$/, '/index.html');
      const all = Buffer.from(server.serve[name] ?? await readFile(path.join(server.web, name)).catch(() => readFile(path.join(server.web, name + '.html'))));     // as GitHub Pages
      const pack = server.packs === name || server.packs === true && !PLAIN.has(path.extname(name));
      const sent = pack ? packed[path.join(server.web, name)] ??= gzipSync(all, { level: 1 }) : all;
      const range = /^bytes=(\d+)-$/.exec(!server.noRange && q.headers.range || ''), from = range ? +range[1] - (server.shifted === name) : 0;
      if (range) server.ranges.push(from);
      const body = sent.subarray(from), headers = { 'Content-Type': TYPES[path.extname(name)] || (path.extname(name) ? 'application/octet-stream' : 'text/html'), 'Content-Length': body.length };
      if (range) headers['Content-Range'] = `bytes ${from}-${sent.length - 1}/${sent.length}`;
      if (pack) headers['Content-Encoding'] = 'gzip';
      r.writeHead(range ? 206 : 200, headers);
      if (server.spoiled === name) { server.spoiled = ''; body[body.length - 1] ^= 1; }     // of this answer's own copy
      const cut = server.cut[name];
      server.sentOf[name] = (server.sentOf[name] ?? 0) + (cut ?? body.length);
      if (cut !== undefined) {
        delete server.cut[name];
        server.sent += cut;
        r.write(body.subarray(0, cut), () => setTimeout(() => q.socket.destroy(), 1000));     // a busy browser needs a while to read it
        return;
      }
      server.sent += body.length;
      r.end(body);
    } catch { r.writeHead(404, { 'Content-Type': 'text/html' }).end(await readFile(path.join(server.web, '404.html'))); }
  }).listen(0, '127.0.0.1');
  await new Promise(r => http.on('listening', r));
  server.http = http;
  server.base = `http://127.0.0.1:${http.address().port}/sub/`;     // under a folder, as a Pages project site could be
  server.stop = () => http.close();
  return server;
}

// web/version.js as it is published: the page starts without a connection.
export const version = () => spawnSync('python3', [path.join(ROOT, 'tools/version.py'), '--print'], { encoding: 'utf8' }).stdout;
