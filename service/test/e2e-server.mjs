// Runs the sign-in service against a fake Zoom on this PC, for the app's end-to-end
// sign-in test (see .github/workflows/build.yml):
//   node service/test/e2e-server.mjs   -> service on http://127.0.0.1:8787
// The fake Zoom's "Allow" page sends the browser straight to the app's callback port.
import worker from '../worker.js';
import { startFakeZoom, serveWorker } from './fake-zoom.mjs';

const ID = 'E2eClientId', SECRET = 'e2e-secret-not-real';
const zoom = await startFakeZoom({ clientId: ID, clientSecret: SECRET, notInMeeting: 1 });
const env = {
  ZOOM_CLIENT_ID: ID,
  ZOOM_CLIENT_SECRET: SECRET,
  REDIRECT_URI: 'http://127.0.0.1:47123/callback',
  ZOOM_OAUTH_BASE: zoom.url,
  ZOOM_API_BASE: zoom.url,
};
const svc = await serveWorker(worker, env, 8787);
console.log('READY ' + svc.url + ' (fake Zoom ' + zoom.url + ')');
setInterval(() => console.log('fake Zoom: ' + JSON.stringify(zoom.state)), 5000);
