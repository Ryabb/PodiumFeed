// SimpleSpeaker Feed sign-in service: a Cloudflare Worker that holds the Zoom app's
// Client Secret, so the Windows app never needs it.
//
//   GET  /v1/login?state=..&code_challenge=..   -> redirect to Zoom's "Allow" page
//   POST /v1/token    code, code_verifier        -> Zoom access + refresh token
//   POST /v1/refresh  refresh_token              -> new access + refresh token
//   POST /v1/join     meeting_number             -> Meeting SDK JWT + OBF token for that meeting
//                     (header Authorization: Bearer <the user's Zoom access token>)
//
// Nothing is stored or logged: every request is handled and forgotten.
//
// Settings (Cloudflare dashboard -> the Worker -> Settings -> Variables and Secrets):
//   ZOOM_CLIENT_ID      text    the Zoom app's Client ID
//   ZOOM_CLIENT_SECRET  secret  the Zoom app's Client Secret
//   REDIRECT_URI        text    the app's OAuth redirect URL (as set in the Zoom app)
// Tests only: ZOOM_OAUTH_BASE / ZOOM_API_BASE point at a fake Zoom.

const SERVICE_VERSION = '1';
const JWT_TTL_SECONDS = 2 * 60 * 60;

const RE_STATE = /^[A-Za-z0-9._~-]{16,128}$/;
const RE_CHALLENGE = /^[A-Za-z0-9_-]{43}$/;          // base64url(sha256), no padding
const RE_VERIFIER = /^[A-Za-z0-9._~-]{43,128}$/;     // RFC 7636
const RE_CODE = /^[A-Za-z0-9._~-]{1,2048}$/;
const RE_TOKEN = /^[A-Za-z0-9._~+/=-]{1,4096}$/;
const RE_MEETING = /^[0-9]{9,12}$/;

export default {
  async fetch(request, env) {
    try {
      return await handle(request, env);
    } catch (e) {
      return json(500, { error: 'server_error', message: 'The sign-in service hit an internal error.' });
    }
  },
};

async function handle(request, env) {
  const url = new URL(request.url);
  const routes = {
    '/': { GET: () => text(200, 'SimpleSpeaker Feed sign-in service ' + SERVICE_VERSION + ' is running.\n') },
    '/v1/login': { GET: (cfg) => login(url, cfg) },
    '/v1/token': { POST: (cfg) => token(request, cfg) },
    '/v1/refresh': { POST: (cfg) => refresh(request, cfg) },
    '/v1/join': { POST: (cfg) => join(request, cfg) },
  };
  const route = routes[url.pathname];
  if (!route) return json(404, { error: 'not_found', message: 'No such endpoint.' });
  const fn = route[request.method];
  if (!fn) return json(405, { error: 'method_not_allowed', message: 'Wrong HTTP method.' });
  if (url.pathname === '/') return fn();
  const cfg = settings(env);
  if (!cfg) {
    return json(503, {
      error: 'not_configured',
      message: 'The sign-in service is missing ZOOM_CLIENT_ID, ZOOM_CLIENT_SECRET or REDIRECT_URI.',
    });
  }
  return fn(cfg);
}

function settings(env) {
  const id = (env.ZOOM_CLIENT_ID || '').trim();
  const secret = (env.ZOOM_CLIENT_SECRET || '').trim();
  const redirect = (env.REDIRECT_URI || '').trim();
  if (!id || !secret || !redirect) return null;
  return {
    id,
    secret,
    redirect,
    oauthBase: (env.ZOOM_OAUTH_BASE || 'https://zoom.us').replace(/\/+$/, ''),
    apiBase: (env.ZOOM_API_BASE || 'https://api.zoom.us').replace(/\/+$/, ''),
  };
}

// ---- endpoints ------------------------------------------------------------------

function login(url, cfg) {
  const state = url.searchParams.get('state') || '';
  const challenge = url.searchParams.get('code_challenge') || '';
  if (!RE_STATE.test(state) || !RE_CHALLENGE.test(challenge)) {
    return text(400, 'This link only works when started from SimpleSpeaker Feed ("Sign in with Zoom").\n');
  }
  const q = new URLSearchParams({
    response_type: 'code',
    client_id: cfg.id,
    redirect_uri: cfg.redirect,
    state,
    code_challenge: challenge,
    code_challenge_method: 'S256',
  });
  return new Response(null, {
    status: 302,
    headers: { Location: cfg.oauthBase + '/oauth/authorize?' + q.toString(), 'Cache-Control': 'no-store' },
  });
}

async function token(request, cfg) {
  const f = await form(request);
  if (!f) return bad('Send code and code_verifier as a form.');
  const code = f.get('code') || '', verifier = f.get('code_verifier') || '';
  if (!RE_CODE.test(code) || !RE_VERIFIER.test(verifier)) return bad('Bad code or code_verifier.');
  return zoomToken(cfg, {
    grant_type: 'authorization_code',
    code,
    redirect_uri: cfg.redirect,
    code_verifier: verifier,
  });
}

async function refresh(request, cfg) {
  const f = await form(request);
  if (!f) return bad('Send refresh_token as a form.');
  const rt = f.get('refresh_token') || '';
  if (!RE_TOKEN.test(rt)) return bad('Bad refresh_token.');
  return zoomToken(cfg, { grant_type: 'refresh_token', refresh_token: rt });
}

async function join(request, cfg) {
  const auth = request.headers.get('Authorization') || '';
  const access = auth.startsWith('Bearer ') ? auth.slice(7).trim() : '';
  if (!RE_TOKEN.test(access)) return json(401, { error: 'signed_out', message: 'Sign in with Zoom first.' });
  // Only tokens Zoom issued to THIS app: another app's token would otherwise get our JWT.
  if (!issuedToUs(access, cfg.id)) {
    return json(401, { error: 'signed_out', message: 'That Zoom sign-in belongs to another app. Sign in with Zoom again.' });
  }
  const f = await form(request);
  const mn = f ? (f.get('meeting_number') || '') : '';
  if (!RE_MEETING.test(mn)) return bad('Bad meeting_number.');

  // The OBF token proves the user is signed in to this app (and, for Zoom, ties the
  // bot to them). Only when Zoom hands one out do we sign a Meeting SDK JWT.
  const r = await fetch(cfg.apiBase + '/v2/users/me/token?type=onbehalf&meeting_id=' + mn, {
    headers: { Authorization: 'Bearer ' + access },
  });
  const body = await r.json().catch(() => ({}));
  if (r.status === 401) {
    return json(401, { error: 'signed_out', message: 'Your Zoom sign-in has expired. Sign in with Zoom again.' });
  }
  if (r.status === 429 || r.status >= 500) {
    return json(503, { error: 'zoom_busy', message: 'Zoom is busy or not answering. Trying again shortly.' });
  }
  if (r.status === 403) {
    return json(403, { error: 'not_allowed', message: zoomMessage(body, 'Zoom did not allow the join token.') });
  }
  if (!r.ok || typeof body.token !== 'string' || !body.token) {
    // Usually: the signed-in user isn't in the meeting yet. The app keeps trying for a while.
    return json(409, {
      error: 'obf_unavailable',
      message: zoomMessage(body, 'Zoom did not give out a join token yet.'),
      zoom_status: r.status,
      zoom_code: typeof body.code === 'number' ? body.code : 0,
    });
  }
  const iat = Math.floor(Date.now() / 1000) - 30;
  return json(200, {
    jwt: await sdkJwt(cfg, iat, JWT_TTL_SECONDS),
    jwt_expires_in: JWT_TTL_SECONDS - 30,
    obf_token: body.token,
  });
}

// ---- Zoom -----------------------------------------------------------------------

async function zoomToken(cfg, params) {
  const r = await fetch(cfg.oauthBase + '/oauth/token', {
    method: 'POST',
    headers: {
      Authorization: 'Basic ' + btoa(cfg.id + ':' + cfg.secret),
      'Content-Type': 'application/x-www-form-urlencoded',
    },
    body: new URLSearchParams(params).toString(),
  });
  const body = await r.json().catch(() => ({}));
  if (r.ok && typeof body.access_token === 'string' && typeof body.refresh_token === 'string') {
    return json(200, {
      access_token: body.access_token,
      refresh_token: body.refresh_token,
      expires_in: typeof body.expires_in === 'number' ? body.expires_in : 3600,
      scope: typeof body.scope === 'string' ? body.scope : '',
    });
  }
  if (r.status === 429 || r.status >= 500) {
    return json(503, { error: 'zoom_busy', message: 'Zoom is busy or not answering. Try again shortly.' });
  }
  if (body.error === 'invalid_client') {   // the Worker's Client ID / Secret don't match the Zoom app
    return json(503, { error: 'not_configured', message: 'The sign-in service is set up with the wrong Zoom Client ID or Secret.' });
  }
  if (body.error === 'invalid_grant') {
    // The code was used/expired, or the refresh token was revoked (app removed in Zoom,
    // or not used for 90 days). Either way: sign in again.
    return json(401, { error: 'signed_out', message: zoomMessage(body, 'Zoom refused the sign-in. Sign in with Zoom again.') });
  }
  return json(502, { error: 'zoom_rejected', message: zoomMessage(body, 'Zoom refused the request.') });
}

// Zoom's access tokens are JWTs whose "iss" is "zm:cid:<client id>". Zoom checks the
// signature when we use the token; here we only refuse tokens made for another app.
// (If the format ever changes, Zoom's own check still applies.)
function issuedToUs(token, clientId) {
  const parts = token.split('.');
  if (parts.length !== 3) return true;
  try {
    const b = parts[1].replace(/-/g, '+').replace(/_/g, '/');
    const p = JSON.parse(atob(b + '='.repeat((4 - (b.length % 4)) % 4)));
    return typeof p.iss !== 'string' || p.iss === 'zm:cid:' + clientId;
  } catch {
    return true;
  }
}

function zoomMessage(body, fallback) {
  const m = body && (body.reason || body.message || body.error_description || body.error);
  return typeof m === 'string' && m ? 'Zoom says: ' + m.slice(0, 200) : fallback;
}

// The same token the app makes itself when it has the secret (src/jwt.cpp make_sdk_jwt).
async function sdkJwt(cfg, iat, ttl) {
  const exp = iat + ttl;
  const enc = new TextEncoder();
  const head = b64url(enc.encode(JSON.stringify({ alg: 'HS256', typ: 'JWT' })));
  const body = b64url(enc.encode(JSON.stringify({ appKey: cfg.id, iat, exp, tokenExp: exp })));
  const key = await crypto.subtle.importKey('raw', enc.encode(cfg.secret), { name: 'HMAC', hash: 'SHA-256' }, false, ['sign']);
  const sig = await crypto.subtle.sign('HMAC', key, enc.encode(head + '.' + body));
  return head + '.' + body + '.' + b64url(new Uint8Array(sig));
}

// ---- helpers --------------------------------------------------------------------

async function form(request) {
  const type = request.headers.get('Content-Type') || '';
  if (!type.startsWith('application/x-www-form-urlencoded')) return null;
  const t = await request.text();
  if (t.length > 16384) return null;
  return new URLSearchParams(t);
}

function b64url(bytes) {
  let s = '';
  for (const b of bytes) s += String.fromCharCode(b);
  return btoa(s).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

function json(status, obj) {
  return new Response(JSON.stringify(obj), {
    status,
    headers: { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' },
  });
}

function text(status, s) {
  return new Response(s, { status, headers: { 'Content-Type': 'text/plain; charset=utf-8', 'Cache-Control': 'no-store' } });
}

function bad(message) {
  return json(400, { error: 'bad_request', message });
}
