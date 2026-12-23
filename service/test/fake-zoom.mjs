// A tiny fake of the Zoom endpoints the sign-in service uses, for tests only.
//   GET  /oauth/authorize            -> straight back to redirect_uri with a code (no login page)
//   POST /oauth/token                -> checks Basic auth, the code, PKCE and the redirect; rotates refresh tokens
//   GET  /v2/users/me/token?type=onbehalf&meeting_id=N  -> an OBF token (after `notInMeeting` refusals)
import http from 'node:http';
import crypto from 'node:crypto';

export function startFakeZoom({ clientId, clientSecret, port = 0, notInMeeting = 0 }) {
  const codes = new Map();      // code -> { challenge, redirect }
  const refresh = new Set();
  const access = new Set();
  const state = { notInMeeting, obfIssued: 0, refreshes: 0 };
  let n = 0;

  const send = (res, status, obj, headers = {}) => {
    res.writeHead(status, { 'Content-Type': 'application/json', ...headers });
    res.end(obj === null ? '' : JSON.stringify(obj));
  };
  const b64 = (o) => Buffer.from(JSON.stringify(o)).toString('base64url');
  const issue = () => {
    // Shaped like Zoom's: a JWT whose "iss" names the app it was issued to.
    const a = b64({ alg: 'HS512', v: '2.0' }) + '.' + b64({ iss: 'zm:cid:' + clientId, n: ++n }) + '.' + crypto.randomBytes(8).toString('hex');
    const r = 'ref' + n + crypto.randomBytes(8).toString('hex');
    access.add(a);
    refresh.add(r);
    return { access_token: a, token_type: 'bearer', refresh_token: r, expires_in: 3599, scope: 'user:read:token' };
  };

  const server = http.createServer(async (req, res) => {
    const url = new URL(req.url, 'http://x');
    let body = '';
    for await (const c of req) body += c;

    if (req.method === 'GET' && url.pathname === '/oauth/authorize') {
      const q = url.searchParams;
      if (q.get('client_id') !== clientId || q.get('response_type') !== 'code' || q.get('code_challenge_method') !== 'S256')
        return send(res, 400, { reason: 'bad authorize request' });
      const code = 'code' + (++n);
      codes.set(code, { challenge: q.get('code_challenge'), redirect: q.get('redirect_uri') });
      const to = new URL(q.get('redirect_uri'));
      to.searchParams.set('code', code);
      to.searchParams.set('state', q.get('state'));
      return send(res, 302, null, { Location: to.toString() });
    }

    if (req.method === 'POST' && url.pathname === '/oauth/token') {
      const want = 'Basic ' + Buffer.from(clientId + ':' + clientSecret).toString('base64');
      if (req.headers.authorization !== want) return send(res, 401, { reason: 'Invalid client_id or client_secret', error: 'invalid_client' });
      const f = new URLSearchParams(body);
      if (f.get('grant_type') === 'authorization_code') {
        const c = codes.get(f.get('code'));
        codes.delete(f.get('code'));
        if (!c) return send(res, 400, { reason: 'Invalid authorization code', error: 'invalid_grant' });
        if (c.redirect !== f.get('redirect_uri')) return send(res, 400, { reason: 'Redirect URI mismatch', error: 'invalid_request' });
        const ch = crypto.createHash('sha256').update(f.get('code_verifier') || '').digest('base64url');
        if (ch !== c.challenge) return send(res, 400, { reason: 'Invalid code verifier', error: 'invalid_grant' });
        return send(res, 200, issue());
      }
      if (f.get('grant_type') === 'refresh_token') {
        const r = f.get('refresh_token');
        if (!refresh.has(r)) return send(res, 400, { reason: 'Invalid Token!', error: 'invalid_grant' });
        refresh.delete(r);
        state.refreshes++;
        return send(res, 200, issue());
      }
      return send(res, 400, { reason: 'Unsupported grant type', error: 'unsupported_grant_type' });
    }

    if (req.method === 'GET' && url.pathname === '/v2/users/me/token') {
      const a = (req.headers.authorization || '').replace(/^Bearer /, '');
      if (!access.has(a)) return send(res, 401, { code: 124, message: 'Invalid access token.' });
      if (url.searchParams.get('type') !== 'onbehalf' || !url.searchParams.get('meeting_id'))
        return send(res, 400, { code: 300, message: 'Bad request' });
      if (state.notInMeeting > 0) {
        state.notInMeeting--;
        return send(res, 400, { code: 3000, message: 'The user is not in the meeting.' });
      }
      state.obfIssued++;
      return send(res, 200, { token: 'obf' + (++n) + '.' + crypto.randomBytes(16).toString('hex') });
    }
    send(res, 404, { message: 'not found' });
  });

  return new Promise((resolve) => {
    server.listen(port, '127.0.0.1', () => {
      resolve({ url: 'http://127.0.0.1:' + server.address().port, state, close: () => server.close() });
    });
  });
}

// Serve a Worker module (export default { fetch(request, env) }) over plain HTTP.
export function serveWorker(worker, env, port = 0) {
  const server = http.createServer(async (req, res) => {
    const chunks = [];
    for await (const c of req) chunks.push(c);
    const init = { method: req.method, headers: req.headers };
    if (req.method !== 'GET' && req.method !== 'HEAD') init.body = Buffer.concat(chunks);
    const r = await worker.fetch(new Request('http://' + req.headers.host + req.url, init), env);
    res.writeHead(r.status, Object.fromEntries(r.headers));
    res.end(Buffer.from(await r.arrayBuffer()));
  });
  return new Promise((resolve) => {
    server.listen(port, '127.0.0.1', () => {
      resolve({ url: 'http://127.0.0.1:' + server.address().port, close: () => server.close() });
    });
  });
}
