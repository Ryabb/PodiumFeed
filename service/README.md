# Sign-in service

A Cloudflare Worker that lets SimpleSpeaker Feed users **Sign in with Zoom** without a Zoom app of
their own. It holds the Zoom app's Client Secret (which can't ship inside the exe), swaps sign-in
codes and refresh tokens for Zoom tokens, and hands out the short-lived Meeting SDK token plus
Zoom's on-behalf token for each join. It stores nothing.

| Endpoint | Does |
|---|---|
| `GET /v1/login` | Redirects the browser to Zoom's *Allow* page (PKCE) |
| `POST /v1/token` | Sign-in code → access + refresh token |
| `POST /v1/refresh` | Refresh token → new access + refresh token |
| `POST /v1/join` | Access token + meeting number → Meeting SDK JWT + on-behalf token |

## Deploy your own

1. A Zoom Marketplace **General App** (user-managed) with **Meeting SDK** on, scope
   `user:read:token`, and its OAuth redirect URL set to a page that forwards `code` and `state`
   to `http://127.0.0.1:47123/callback` (like the project site's `callback/` page).
2. `npx wrangler login`, set `ZOOM_CLIENT_ID` and `REDIRECT_URI` in `wrangler.toml`, then:
   ```sh
   npx wrangler secret put ZOOM_CLIENT_SECRET
   npx wrangler deploy
   ```
3. Build the app with `-DSIGN_IN_SERVICE_URL=https://<name>.<you>.workers.dev`, or put
   `SIGN_IN_SERVICE=https://...` in the app's `.env`.

Tests (fake Zoom, no account needed): `npm test`.
