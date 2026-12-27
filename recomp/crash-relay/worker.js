// The crash report service: takes a report the player chose to send from the app and files it as a GitHub issue, so the
// app holds no GitHub key and the player needs no account. A Cloudflare Worker (setup: README.md).
//
// POST {game, title, signature, note, report} -> 200 {url} (the issue) | 4xx/5xx {error}
//
// It keeps nothing: no storage, no log lines. The sender's network address is used only by the rate limiter and never
// reaches GitHub. The app removes personal details before sending; the plain ones are removed here once more.
export const GAMES = {
  'dungeon-siege': { repo: 'Joshspeakman/dungeon-siege-macos', name: 'Dungeon Siege' },
};
const MAX_REPORT = 220000, MAX_BODY = 60000, MAX_COMMENTS = 3;   // GitHub takes 65,536 characters in an issue or comment
const MAX_PER_DAY = 40, MAX_REPEATS = 30;                         // new issues a day per game; reports added to one issue
const FENCE = '~~~~~~';

const answer = (status, body) => new Response(JSON.stringify(body), { status, headers: { 'content-type': 'application/json', 'cache-control': 'no-store' } });

export function scrub(s) {
  return s
    .replace(/\/(Users|home)\/(?!someone\b)[^/\s]+/g, '/$1/someone')
    .replace(/[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}/g, '(e-mail)')
    .replace(/(?<![0-9.])(?!(?:127\.0\.0\.1|0\.0\.0\.0)(?![0-9.]))(?:[0-9]{1,3}\.){3}[0-9]{1,3}(?![0-9.])/g, '(address)');
}
// Text inside a fence can't mention people, link or format anything; it can't close the fence either.
const fenced = (s) => `${FENCE}text\n${s.replace(/~{3,}/g, '~~').replace(/[\u0000-\u0008\u000b-\u001f\u007f\u200b-\u200f\u202a-\u202e\u2066-\u2069]/g, '')}\n${FENCE}`;
const oneLine = (s, n) => s.replace(/[\s\u0000-\u001f]+/g, ' ').replace(/[@#<>[\]`]/g, '').trim().slice(0, n);

export function pieces(text, first, rest) {                        // cut at line ends, so no line is split
  const out = [];
  for (let left = text, cap = first; left.length; cap = rest) {
    if (left.length <= cap) { out.push(left); break; }
    const nl = left.lastIndexOf('\n', cap), at = nl > cap / 2 ? nl : cap;
    out.push(left.slice(0, at)); left = left.slice(at).replace(/^\n/, '');
  }
  return out;
}
export function check(b) {                                         // is this one of the app's reports?
  if (!b || typeof b !== 'object') return null;
  const game = Object.hasOwn(GAMES, b.game) ? GAMES[b.game] : null;
  if (!game || typeof b.title !== 'string' || typeof b.report !== 'string' || typeof b.signature !== 'string' || typeof b.note !== 'string') return null;
  if (b.report.length < 100 || b.report.length > MAX_REPORT || b.note.length > 1000) return null;
  if (!b.report.startsWith(`${game.name}: crash report`)) return null;
  const signature = /^[A-Za-z_][A-Za-z0-9_]{0,80}(?: (?:read|write))?$/.test(b.signature) ? b.signature : '';
  const title = signature ? `${game.name}: crash in ${signature}` : oneLine(scrub(b.title), 130);
  return title ? { game, title, signature, note: scrub(b.note).trim(), report: scrub(b.report) } : null;
}

const b64url = (bytes) => btoa(String.fromCharCode(...new Uint8Array(bytes))).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
async function appToken(env, repo) {                              // a GitHub App's key, turned into a one-hour token for issues in this one repository
  const now = Math.floor(Date.now() / 1000), enc = new TextEncoder();
  const der = Uint8Array.from(atob(env.GITHUB_PRIVATE_KEY.replace(/-----[^-]+-----|\s/g, '')), (c) => c.charCodeAt(0));
  const key = await crypto.subtle.importKey('pkcs8', der, { name: 'RSASSA-PKCS1-v1_5', hash: 'SHA-256' }, false, ['sign']);
  const head = [{ alg: 'RS256', typ: 'JWT' }, { iat: now - 60, exp: now + 540, iss: env.GITHUB_APP_ID }].map((o) => b64url(enc.encode(JSON.stringify(o)))).join('.');
  const jwt = `${head}.${b64url(await crypto.subtle.sign('RSASSA-PKCS1-v1_5', key, enc.encode(head)))}`;
  const r = await github(env, jwt, 'POST', `/app/installations/${env.GITHUB_INSTALLATION_ID}/access_tokens`, { repositories: [repo.split('/')[1]], permissions: { issues: 'write' } });
  return r.token;
}
async function github(env, token, method, path, body) {
  const r = await fetch((env.GITHUB_API || 'https://api.github.com') + path, {
    method, body: body && JSON.stringify(body),
    headers: { authorization: `Bearer ${token}`, accept: 'application/vnd.github+json', 'x-github-api-version': '2022-11-28', 'user-agent': 'crash-report-service', 'content-type': 'application/json' },
  });
  if (!r.ok) throw new Error(`GitHub ${r.status}`);
  return r.json();
}

export async function file(env, c) {
  const token = await appToken(env, c.game.repo), base = `/repos/${c.game.repo}/issues`;
  const recent = await github(env, token, 'GET', `${base}?labels=crash&state=all&sort=created&direction=desc&per_page=100`);
  const note = c.note ? `What the player was doing:\n\n${fenced(c.note)}\n\n` : '';
  const [first, ...rest] = pieces(c.report, MAX_BODY - note.length - 400, MAX_BODY), cut = rest.length > MAX_COMMENTS;
  const body = `${note}Sent from the app. The report${rest.length ? ' (it goes on in the comments)' : ''}:\n\n${fenced(first)}`;
  const same = c.signature && recent.find((i) => !i.pull_request && i.state === 'open' && i.title === c.title);   // the same crash again: with the others
  let issue = same;
  if (same) {
    if (same.comments >= MAX_REPEATS) return same.html_url;
    await github(env, token, 'POST', `${base}/${same.number}/comments`, { body });
  } else {
    const day = Date.now() - 86400000;
    if (recent.filter((i) => i.user?.type === 'Bot' && Date.parse(i.created_at) > day).length >= MAX_PER_DAY) return null;
    issue = await github(env, token, 'POST', base, { title: c.title, body, labels: ['crash'] });
  }
  for (const [k, p] of rest.slice(0, MAX_COMMENTS).entries())
    await github(env, token, 'POST', `${base}/${issue.number}/comments`, { body: `The report, part ${k + 2}${cut && k === MAX_COMMENTS - 1 ? ' (the end is left out)' : ''}:\n\n${fenced(p)}` });
  return issue.html_url;
}

export default {
  async fetch(request, env) {
    if (request.method !== 'POST') return answer(405, { error: 'This address takes crash reports from the app.' });
    if (Number(request.headers.get('content-length') || 0) > 2 * MAX_REPORT) return answer(413, { error: 'too large' });
    const who = request.headers.get('cf-connecting-ip') || 'unknown';
    if (env.LIMIT && !(await env.LIMIT.limit({ key: who })).success) return answer(429, { error: 'too many reports' });
    let c = null;
    try { const t = await request.text(); if (t.length <= 2 * MAX_REPORT) c = check(JSON.parse(t)); } catch { /* not JSON */ }
    if (!c) return answer(400, { error: 'not a crash report' });
    try {
      const url = await file(env, c);
      return url ? answer(200, { url }) : answer(429, { error: 'too many reports today' });
    } catch { return answer(502, { error: 'GitHub did not take it' }); }
  },
};
