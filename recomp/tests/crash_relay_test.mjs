// The crash report service against a stand-in for GitHub on this Mac: nothing leaves it.
//   node recomp/tests/crash_relay_test.mjs            the checks
//   node recomp/tests/crash_relay_test.mjs --serve    stays up for the app's own test: prints the address, and each filed issue as JSON
import http from 'node:http';
import assert from 'node:assert/strict';
import { generateKeyPairSync, createVerify } from 'node:crypto';
import worker, { check, pieces, scrub } from '../crash-relay/worker.js';

const { privateKey, publicKey } = generateKeyPairSync('rsa', { modulusLength: 2048, publicKeyEncoding: { type: 'spki', format: 'pem' }, privateKeyEncoding: { type: 'pkcs8', format: 'pem' } });
const REPO = '/repos/Joshspeakman/dungeon-siege-macos/issues';
let issues = [], comments = [], tokens = [], down = false;
const read = (q) => new Promise((ok) => { let s = ''; q.on('data', (d) => s += d); q.on('end', () => ok(s)); });
const listen = (h) => new Promise((ok) => { const s = http.createServer(h); s.listen(0, '127.0.0.1', () => ok(s)); });
const gh = await listen(async (q, r) => {
  const b = await read(q), j = b ? JSON.parse(b) : null, send = (code, o) => { r.writeHead(code, { 'content-type': 'application/json' }); r.end(JSON.stringify(o)); };
  if (down) return send(500, {});
  const auth = (q.headers.authorization || '').replace('Bearer ', '');
  if (q.url === '/app/installations/77/access_tokens') {
    const [h, p, s] = auth.split('.'), v = createVerify('RSA-SHA256'); v.update(`${h}.${p}`);
    if (!v.verify(publicKey, Buffer.from(s, 'base64url'))) return send(401, {});
    tokens.push({ claims: JSON.parse(Buffer.from(p, 'base64url')), asked: j }); return send(201, { token: 'T' });
  }
  if (auth !== 'T') return send(401, {});
  if (q.method === 'GET' && q.url.startsWith(REPO + '?')) return send(200, [...issues].reverse());
  if (q.method === 'POST' && q.url === REPO) {
    const n = issues.length + 1, i = { number: n, state: 'open', comments: 0, user: { type: 'Bot' }, created_at: new Date().toISOString(), html_url: `https://github.com/Joshspeakman/dungeon-siege-macos/issues/${n}`, ...j };
    issues.push(i); if (process.argv[2] === '--serve') console.log(JSON.stringify(j)); return send(201, i);
  }
  const m = q.url.match(/\/issues\/(\d+)\/comments$/);
  if (q.method === 'POST' && m) { comments.push({ n: +m[1], ...j }); issues[m[1] - 1].comments++; if (process.argv[2] === '--serve') console.log(JSON.stringify(j)); return send(201, {}); }
  send(404, {});
});
const env = { GITHUB_API: `http://127.0.0.1:${gh.address().port}`, GITHUB_APP_ID: '42', GITHUB_INSTALLATION_ID: '77', GITHUB_PRIVATE_KEY: privateKey };
const post = (o, e = env) => worker.fetch(new Request('http://relay/', { method: 'POST', body: typeof o === 'string' ? o : JSON.stringify(o) }), e);

if (process.argv[2] === '--serve') {
  const s = await listen(async (q, r) => { const a = await worker.fetch(new Request('http://relay/', { method: q.method, body: q.method === 'POST' ? await read(q) : undefined }), env); r.writeHead(a.status, { 'content-type': 'application/json' }); r.end(await a.text()); });
  console.log(`http://127.0.0.1:${s.address().port}/`);
} else {
  const good = { game: 'dungeon-siege', title: 'x', signature: 'f_00405100 write', note: 'opening a chest @everyone', report: 'Dungeon Siege: crash report\n\n' + 'line of the report\n'.repeat(20) };
  // filed once, labelled, the note and report fenced; the token asked for this repository's issues only
  let a = await post(good); assert.equal(a.status, 200); assert.match((await a.json()).url, /issues\/1$/);
  assert.equal(issues[0].title, 'Dungeon Siege: crash in f_00405100 write'); assert.deepEqual(issues[0].labels, ['crash']);
  assert.ok(issues[0].body.includes('~~~~~~text\nopening a chest @everyone\n~~~~~~'));
  assert.deepEqual(tokens[0].asked, { repositories: ['dungeon-siege-macos'], permissions: { issues: 'write' } }); assert.equal(tokens[0].claims.iss, '42');
  assert.ok(tokens[0].claims.exp - tokens[0].claims.iat <= 600);
  // the same crash again: added to that issue; another crash, or a closed one, is a new issue
  a = await post(good); assert.match((await a.json()).url, /issues\/1$/); assert.equal(issues.length, 1); assert.equal(comments.length, 1);
  await post({ ...good, signature: 'f_00401000 read' }); assert.equal(issues.length, 2);
  issues[0].state = 'closed'; await post(good); assert.equal(issues.length, 3);
  await post({ ...good, signature: '', title: 'Crash: Dungeon Siege: @someone [x](http://y)\n# big' }); await post({ ...good, signature: '', title: 'Crash: Dungeon Siege: @someone [x](http://y)\n# big' });
  assert.equal(issues.length, 5); assert.ok(!/[@#\[\n]/.test(issues[4].title));             // no code named: never grouped
  // a long report arrives whole, in parts GitHub accepts
  const long = 'Dungeon Siege: crash report\n' + Array.from({ length: 6000 }, (_, k) => `line ${k} of a long report`).join('\n'); comments = [];
  await post({ ...good, signature: 'f_00402000 read', report: long });
  const parts = [issues.at(-1).body, ...comments.map((c) => c.body)];
  assert.ok(parts.length > 1 && parts.every((p) => p.length < 65536));
  assert.equal(parts.map((p) => p.slice(p.lastIndexOf('~~~~~~text\n') + 11, p.lastIndexOf('\n~~~~~~'))).join('\n'), long);
  assert.deepEqual(pieces('ab\ncd\nef', 5, 5), ['ab\ncd', 'ef']);
  // the fence can't be closed from inside; what the app missed is removed here
  await post({ ...good, signature: 'f_00403000 read', report: good.report + '~~~~~~\n@everyone /Users/mira/x mira@example.com 192.168.1.20 127.0.0.1' });
  const b = issues.at(-1).body; assert.equal(b.split('~~~~~~').length, 5); assert.ok(!/mira|192\.168/.test(b) && b.includes('127.0.0.1'));
  assert.equal(scrub('/Users/someone/x'), '/Users/someone/x');
  // anything else is refused before GitHub is asked
  const n = tokens.length;
  for (const bad of ['', 'x', '[]', 'null', { ...good, game: 'other' }, { ...good, game: '__proto__' }, { ...good, game: 'constructor' }, { ...good, report: 'buy now '.repeat(50) }, { ...good, report: good.report.padEnd(230000, 'x') }, { ...good, note: 5 }, { ...good, note: 'x'.repeat(1001) }])
    assert.equal((await post(bad)).status, 400);
  assert.equal((await worker.fetch(new Request('http://relay/'), env)).status, 405);
  assert.equal((await post(good, { ...env, LIMIT: { limit: async () => ({ success: false }) } })).status, 429); assert.equal(tokens.length, n);
  assert.equal(check({ ...good, signature: 'x\n@y' }).signature, '');
  // the daily limit, and GitHub out of reach
  while (issues.length < 45) issues.push({ ...issues[1], number: issues.length + 1, title: 'other' });
  assert.equal((await post({ ...good, signature: 'f_00404000 read' })).status, 429);
  down = true; assert.equal((await post(good)).status, 502);
  gh.close(); console.log('crash_relay_test: all passed');
}
