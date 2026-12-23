// Unit tests for the sign-in service against a fake Zoom: node --test service/test/
import test from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import worker from '../worker.js';
import { startFakeZoom } from './fake-zoom.mjs';

const ID = 'TestClientId123', SECRET = 'test-secret-0123456789';
const REDIRECT = 'https://example.org/callback/';

async function setup(opts = {}) {
  const zoom = await startFakeZoom({ clientId: ID, clientSecret: SECRET, ...opts });
  const env = { ZOOM_CLIENT_ID: ID, ZOOM_CLIENT_SECRET: SECRET, REDIRECT_URI: REDIRECT, ZOOM_OAUTH_BASE: zoom.url, ZOOM_API_BASE: zoom.url };
  const call = (path, init = {}) => worker.fetch(new Request('https://svc.example' + path, init), env);
  const post = (path, fields, headers = {}) =>
    call(path, { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded', ...headers }, body: new URLSearchParams(fields).toString() });
  return { zoom, env, call, post };
}

function pkce() {
  const verifier = crypto.randomBytes(32).toString('base64url');
  return { verifier, challenge: crypto.createHash('sha256').update(verifier).digest('base64url') };
}

// Walk the browser part: /v1/login -> Zoom authorize -> redirect with code.
async function signIn(t) {
  const p = pkce(), state = crypto.randomBytes(16).toString('hex');
  const r = await t.call('/v1/login?state=' + state + '&code_challenge=' + p.challenge);
  assert.equal(r.status, 302);
  const auth = new URL(r.headers.get('Location'));
  assert.equal(auth.searchParams.get('redirect_uri'), REDIRECT);
  assert.equal(auth.searchParams.get('client_id'), ID);
  const z = await fetch(auth, { redirect: 'manual' });
  const back = new URL(z.headers.get('Location'));
  assert.equal(back.searchParams.get('state'), state);
  const tr = await t.post('/v1/token', { code: back.searchParams.get('code'), code_verifier: p.verifier });
  assert.equal(tr.status, 200);
  return tr.json();
}

function verifyJwt(jwt) {
  const [h, b, s] = jwt.split('.');
  const want = crypto.createHmac('sha256', SECRET).update(h + '.' + b).digest('base64url');
  assert.equal(s, want, 'JWT signature');
  return JSON.parse(Buffer.from(b, 'base64url').toString());
}

test('health check', async () => {
  const t = await setup();
  const r = await t.call('/');
  assert.equal(r.status, 200);
  assert.match(await r.text(), /running/);
  t.zoom.close();
});

test('not configured', async () => {
  const r = await worker.fetch(new Request('https://svc.example/v1/login?state=x'), {});
  assert.equal(r.status, 503);
  assert.equal((await r.json()).error, 'not_configured');
});

test('unknown path and wrong method', async () => {
  const t = await setup();
  assert.equal((await t.call('/nope')).status, 404);
  assert.equal((await t.call('/v1/token')).status, 405);
  t.zoom.close();
});

test('login rejects bad state / challenge', async () => {
  const t = await setup();
  assert.equal((await t.call('/v1/login?state=short&code_challenge=' + pkce().challenge)).status, 400);
  assert.equal((await t.call('/v1/login?state=' + 'a'.repeat(32) + '&code_challenge=abc')).status, 400);
  t.zoom.close();
});

test('full sign-in, refresh rotation, join', async () => {
  const t = await setup({ notInMeeting: 1 });
  const tok = await signIn(t);
  assert.ok(tok.access_token && tok.refresh_token);
  assert.equal(tok.expires_in, 3599);

  // Refresh: new pair, old refresh token no longer works.
  const r1 = await t.post('/v1/refresh', { refresh_token: tok.refresh_token });
  assert.equal(r1.status, 200);
  const tok2 = await r1.json();
  assert.notEqual(tok2.refresh_token, tok.refresh_token);
  const again = await t.post('/v1/refresh', { refresh_token: tok.refresh_token });
  assert.equal(again.status, 401);
  assert.equal((await again.json()).error, 'signed_out');

  // Join: first the user isn't in the meeting yet (409), then a JWT + OBF token.
  const auth = { Authorization: 'Bearer ' + tok2.access_token };
  const j1 = await t.post('/v1/join', { meeting_number: '12345678901' }, auth);
  assert.equal(j1.status, 409);
  const e1 = await j1.json();
  assert.equal(e1.error, 'obf_unavailable');
  assert.match(e1.message, /not in the meeting/);

  const j2 = await t.post('/v1/join', { meeting_number: '12345678901' }, auth);
  assert.equal(j2.status, 200);
  const c = await j2.json();
  assert.match(c.obf_token, /^obf/);
  const p = verifyJwt(c.jwt);
  assert.equal(p.appKey, ID);
  assert.equal(p.exp - p.iat, 7200);
  assert.equal(p.tokenExp, p.exp);
  assert.ok(Math.abs(p.iat + 30 - Date.now() / 1000) < 5);
  t.zoom.close();
});

test('code is single use and PKCE is checked', async () => {
  const t = await setup();
  const p = pkce(), state = 's'.repeat(20);
  const r = await t.call('/v1/login?state=' + state + '&code_challenge=' + p.challenge);
  const z = await fetch(r.headers.get('Location'), { redirect: 'manual' });
  const code = new URL(z.headers.get('Location')).searchParams.get('code');
  const wrong = await t.post('/v1/token', { code, code_verifier: pkce().verifier });
  assert.equal(wrong.status, 401);
  const reuse = await t.post('/v1/token', { code, code_verifier: p.verifier });
  assert.equal(reuse.status, 401, 'code was consumed by the failed attempt');
  t.zoom.close();
});

test('join needs a valid access token and meeting number', async () => {
  const t = await setup();
  assert.equal((await t.post('/v1/join', { meeting_number: '12345678901' })).status, 401);
  const bad = await t.post('/v1/join', { meeting_number: '12345678901' }, { Authorization: 'Bearer nope' });
  assert.equal(bad.status, 401);
  const tok = await signIn(t);
  const r = await t.post('/v1/join', { meeting_number: '12ab' }, { Authorization: 'Bearer ' + tok.access_token });
  assert.equal(r.status, 400);
  t.zoom.close();
});

test('wrong client secret is a service problem, not a sign-out, and never leaks the secret', async () => {
  const t = await setup();
  const env = { ...t.env, ZOOM_CLIENT_SECRET: 'wrong' };
  const r = await worker.fetch(new Request('https://svc.example/v1/refresh', {
    method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: 'refresh_token=abc',
  }), env);
  assert.equal(r.status, 503);
  const txt = await r.text();
  assert.match(txt, /not_configured/);
  assert.ok(!txt.includes('"wrong"') && !txt.includes(SECRET));
  t.zoom.close();
});

test('join refuses an access token issued to another Zoom app', async () => {
  const t = await setup();
  const b64 = (o) => Buffer.from(JSON.stringify(o)).toString('base64url');
  const other = b64({ alg: 'HS512' }) + '.' + b64({ iss: 'zm:cid:SomeOtherApp', uid: 'u' }) + '.sig';
  const r = await t.post('/v1/join', { meeting_number: '12345678901' }, { Authorization: 'Bearer ' + other });
  assert.equal(r.status, 401);
  assert.match((await r.json()).message, /another app/);
  assert.equal(t.zoom.state.obfIssued, 0);
  // Ours (same iss) gets through to Zoom (which then rejects this fake token).
  const ours = b64({ alg: 'HS512' }) + '.' + b64({ iss: 'zm:cid:' + ID }) + '.sig';
  const r2 = await t.post('/v1/join', { meeting_number: '12345678901' }, { Authorization: 'Bearer ' + ours });
  assert.equal(r2.status, 401);
  assert.match((await r2.json()).message, /expired/);
  t.zoom.close();
});

test('form body required', async () => {
  const t = await setup();
  const r = await t.call('/v1/token', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{}' });
  assert.equal(r.status, 400);
  t.zoom.close();
});
