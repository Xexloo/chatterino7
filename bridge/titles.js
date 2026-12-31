// One page that sets the stream title on Twitch, Kick and YouTube.
const fs = require('fs');
const crypto = require('crypto');

const REDIRECT = 'http://localhost:8787/callback';
const SITES = {
  twitch: { name: 'Twitch', auth: 'https://id.twitch.tv/oauth2/authorize',
    token: 'https://id.twitch.tv/oauth2/token', scope: 'channel:manage:broadcast',
    console: 'https://dev.twitch.tv/console/apps' },
  kick: { name: 'Kick', auth: 'https://id.kick.com/oauth/authorize',
    token: 'https://id.kick.com/oauth/token', scope: 'channel:read channel:write',
    console: 'https://kick.com/settings/developer' },
  youtube: { name: 'YouTube', auth: 'https://accounts.google.com/o/oauth2/v2/auth',
    token: 'https://oauth2.googleapis.com/token', scope: 'https://www.googleapis.com/auth/youtube.force-ssl',
    console: 'https://console.cloud.google.com/apis/credentials' }
};

module.exports = file => {
  let data = {};
  try { data = JSON.parse(fs.readFileSync(file, 'utf8')); } catch {}
  const save = () => fs.writeFileSync(file, JSON.stringify(data, null, 2));
  const pending = {};
  let message = '';

  async function call(url, options) {
    const r = await fetch(url, options);
    const text = await r.text();
    const body = text ? JSON.parse(text) : {};
    if (!r.ok) throw new Error(body.error?.message || body.message || body.error_description || 'error ' + r.status);
    return body;
  }

  async function getToken(key, params) {
    const a = data[key];
    const t = await call(SITES[key].token, { method: 'POST', body: new URLSearchParams(
      { client_id: a.id, client_secret: a.secret, ...params }) });
    a.access = t.access_token;
    a.refresh = t.refresh_token || a.refresh;
    save();
  }

  const update = {
    async twitch(title, headers, a) {
      headers['client-id'] = a.id;
      const me = (await call('https://api.twitch.tv/helix/users', { headers })).data[0];
      await call('https://api.twitch.tv/helix/channels?broadcaster_id=' + me.id,
        { method: 'PATCH', headers, body: JSON.stringify({ title }) });
    },
    async kick(title, headers) {
      await call('https://api.kick.com/public/v1/channels',
        { method: 'PATCH', headers, body: JSON.stringify({ stream_title: title }) });
    },
    async youtube(title, headers) {
      const api = 'https://www.googleapis.com/youtube/v3/liveBroadcasts';
      let found;
      for (const status of ['active', 'upcoming']) {
        found = (await call(`${api}?part=snippet&broadcastType=all&broadcastStatus=${status}`, { headers })).items?.[0];
        if (found) break;
      }
      if (!found) throw new Error('no live or upcoming broadcast. Create one in YouTube Studio first');
      const { description, scheduledStartTime } = found.snippet;
      await call(api + '?part=snippet', { method: 'PUT', headers, body: JSON.stringify(
        { id: found.id, snippet: { title, description, scheduledStartTime } }) });
    }
  };

  async function updateAll(title) {
    const results = [];
    for (const [key, site] of Object.entries(SITES)) {
      if (!data[key]?.refresh) continue;
      try {
        await getToken(key, { grant_type: 'refresh_token', refresh_token: data[key].refresh });
        await update[key](title, { authorization: 'Bearer ' + data[key].access, 'content-type': 'application/json' }, data[key]);
        results.push(site.name + ': updated');
      } catch (e) { results.push(`${site.name}: failed (${e.message})`); }
    }
    return results.join(' | ') || 'Connect an account first.';
  }

  const esc = v => String(v || '').replace(/[&<>"]/g, c => `&#${c.charCodeAt(0)};`);
  const page = () => `<!doctype html><meta charset="utf-8"><title>Stream title</title>
<style>:root{color-scheme:light dark}body{font:16px system-ui;max-width:34em;margin:2em auto;padding:0 1em}
input{width:100%;box-sizing:border-box;padding:8px;margin:4px 0}button{padding:8px 18px;margin:6px 0}</style>
<h1>Stream title</h1><p><b>${esc(message)}</b></p>
<form method="post" action="/titles"><input name="title" maxlength="100" required value="${esc(data.title)}" placeholder="Title">
<button>Update all</button></form>
<h2>Accounts</h2><p>Redirect URL for each developer app: <code>${REDIRECT}</code></p>` +
    Object.entries(SITES).map(([key, s]) => `<details><summary>${s.name}: ${data[key]?.refresh ? 'connected' : 'not connected'}</summary>
<form method="post" action="/connect"><input type="hidden" name="site" value="${key}">
<p><a href="${s.console}" target="_blank">Create the developer app</a></p>
<input name="id" placeholder="Client ID" required><input name="secret" type="password" placeholder="Client secret" required>
<button>Connect</button></form></details>`).join('');

  const back = res => res.writeHead(303, { location: '/titles' }).end();

  // Returns true when the request was one of ours.
  return (req, res, url) => {
    if (!['/titles', '/connect', '/callback'].includes(url.pathname)) return false;
    if (url.pathname === '/callback') {
      const state = url.searchParams.get('state'), p = pending[state];
      delete pending[state];
      if (!p || !url.searchParams.get('code')) { message = 'Sign-in was cancelled or expired.'; back(res); return true; }
      getToken(p.key, { grant_type: 'authorization_code', code: url.searchParams.get('code'),
        redirect_uri: REDIRECT, code_verifier: p.verifier })
        .then(() => message = SITES[p.key].name + ' connected.', e => message = 'Sign-in failed: ' + e.message)
        .then(() => back(res));
    } else if (req.method === 'POST') {
      if (req.headers.origin !== 'http://' + req.headers.host) { res.writeHead(403).end(); return true; }
      let body = '';
      req.on('data', d => { body += d; if (body.length > 5000) req.destroy(); });
      req.on('end', async () => {
        const form = new URLSearchParams(body);
        if (url.pathname === '/titles') {
          data.title = (form.get('title') || '').trim();
          save();
          message = await updateAll(data.title);
          return back(res);
        }
        const key = form.get('site');
        if (!Object.hasOwn(SITES, key)) return back(res);
        data[key] = { id: form.get('id').trim(), secret: form.get('secret').trim() };
        save();
        const state = crypto.randomBytes(16).toString('hex');
        const verifier = crypto.randomBytes(32).toString('base64url');
        pending[state] = { key, verifier };
        const query = new URLSearchParams({ client_id: data[key].id, redirect_uri: REDIRECT, response_type: 'code',
          scope: SITES[key].scope, state, code_challenge_method: 'S256',
          code_challenge: crypto.createHash('sha256').update(verifier).digest('base64url'),
          ...(key === 'youtube' && { access_type: 'offline', prompt: 'consent' }) });
        res.writeHead(303, { location: SITES[key].auth + '?' + query }).end();
      });
    } else res.writeHead(200, { 'content-type': 'text/html' }).end(page());
    return true;
  };
};
