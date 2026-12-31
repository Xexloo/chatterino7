// Chat bridge: setup page + message feed for the Chatterino plugin.
const http = require('http');
const { Innertube } = require('youtubei.js');
const { TikTokLiveConnection, WebcastEvent } = require('tiktok-live-connector');

const fs = require('fs');
const { execFile, exec } = require('child_process');
const { randomUUID } = require('crypto');
const WebSocket = require('ws');
const FILE = process.env.CHATTERBOX_CONFIG || __dirname + '/config.json';
const FIELDS = {
  youtube: 'YouTube @handle', tiktok: 'TikTok username (no @)', fbPage: 'Facebook Page ID', fbToken: 'Facebook Page access token',
  igUser: 'Instagram account ID', igToken: 'Instagram access token',
  kick: 'Kick username',
  kickIds: 'Kick IDs, only if Kick fails: channelId,chatroomId',
  rumble: 'Rumble Live Stream API URL (rumble.com/account/livestream-api)'
};
let cfg = { youtube: '@imxuo', tiktok: 'xuozahl' };
try { cfg = JSON.parse(fs.readFileSync(FILE, 'utf8')); } catch {}
const log = [];
let id = 0;
function push(src, user, text) {
  const line = `[${src}] ${user}: ${text}`.replace(/[\r\n]+/g, ' ');
  log.push({ id: ++id, line });
  if (log.length > 500) log.shift();
  console.log(line);
}
const retry = (name, fn, why) => {
  console.log(`${name}: ${why}. Retrying in 30s`);
  setTimeout(fn, 30000);
};

async function youtube(target) {
  try {
    const yt = await Innertube.create();
    let videoId = target.match(/(?:v=|youtu\.be\/|\/live\/)([\w-]{11})/)?.[1];
    if (!videoId) {
      const handle = target.replace(/^@/, '');
      const page = await yt.resolveURL(`https://www.youtube.com/@${handle}/live`);
      videoId = page.payload.videoId;
    }
    if (!videoId) throw new Error('not live');
    const chat = (await yt.getInfo(videoId)).getLiveChat();
    chat.on('chat-update', a => {
      const m = a.item;
      if (a.type === 'AddChatItemAction' && m?.message && m.author)
        push('YT', m.author.name, m.message.toString());
    });
    chat.once('end', () => retry('YouTube', () => youtube(target), 'chat ended'));
    chat.on('error', e => console.log('YouTube:', e.message));
    chat.start();
    console.log('YouTube connected');
  } catch (e) { retry('YouTube', () => youtube(target), e.message); }
}

async function tiktok(user) {
  const c = new TikTokLiveConnection(user);
  c.on(WebcastEvent.CHAT, d => push('TT', d.user.uniqueId, d.comment));
  c.once('disconnected', () => retry('TikTok', () => tiktok(user), 'disconnected'));
  try { await c.connect(); console.log('TikTok connected'); }
  catch (e) { c.removeAllListeners('disconnected'); retry('TikTok', () => tiktok(user), e.message); }
}

async function kickIds(slug) {
  if (cfg.kickIds) return cfg.kickIds.split(',').map(x => +x.trim());
  const body = await new Promise((ok, no) => execFile('curl', ['-s', '-A', 'Mozilla/5.0',
    'https://kick.com/api/v2/channels/' + encodeURIComponent(slug)], (e, out) => e ? no(e) : ok(out)));
  try { const j = JSON.parse(body); return [j.id, j.chatroom.id]; }
  catch { throw new Error('lookup blocked; fill in Kick IDs on the setup page'); }
}

async function kickPost(path, body) {
  const r = await fetch('https://web.kick.com/api/v1/realtime' + path, {
    method: 'POST', body: JSON.stringify(body),
    headers: { 'content-type': 'application/json', origin: 'https://kick.com', referer: 'https://kick.com/' }
  });
  if (!r.ok) throw new Error('Kick returned ' + r.status);
  return (await r.json()).data;
}

async function kick(slug) {
  try {
    const [channel, chatroom] = await kickIds(slug);
    const client = randomUUID();
    const conn = await kickPost(`/channels/${channel}/chat/connection`,
      { client: { id: client, type: 'web' }, capabilities: { accepted_providers: [{ provider: 'centrifugo' }] } });
    const { token } = await kickPost('/auth/connection', { client_id: client });
    const ws = new WebSocket(conn.connections[0].credentials.url, { origin: 'https://kick.com' });
    let quiet;
    const alive = () => { clearTimeout(quiet); quiet = setTimeout(() => ws.terminate(), 60000); };
    alive();
    ws.on('open', () => ws.send(JSON.stringify({ id: 1, connect: { token, name: 'js' } })));
    ws.on('message', frame => {
      alive();
      for (const line of String(frame).split('\n').filter(Boolean)) {
        const m = JSON.parse(line);
        if (line === '{}') ws.send('{}');
        else if (m.error) { console.log('Kick:', m.error.message); ws.close(); }
        else if (m.id === 1) ws.send(JSON.stringify({ id: 2, subscribe: { channel: `chatrooms.${chatroom}.v2` } }));
        else if (m.id === 2) console.log('Kick connected');
        else if (m.push?.pub?.data?.event?.endsWith('ChatMessageEvent')) {
          const d = JSON.parse(m.push.pub.data.data);
          push('KICK', d.sender.username, d.content);
        }
      }
    });
    ws.on('error', e => console.log('Kick:', e.message));
    // Reconnecting also gets a fresh token before the old one (45 min) expires.
    ws.on('close', () => { clearTimeout(quiet); retry('Kick', () => kick(slug), 'disconnected'); });
  } catch (e) { retry('Kick', () => kick(slug), e.message); }
}

// Official Graph API: your own Page / professional account only.
function meta(tag, name, fetchComments) {
  const seen = new Set();
  let first = true, lastError = '';
  const tick = async () => {
    try {
      for (const c of (await fetchComments()).reverse()) {
        if (!seen.has(c.id) && !first) push(tag, c.user || 'viewer', c.text || '');
        seen.add(c.id);
      }
      if (first) console.log(name + ' connected');
      first = false; lastError = '';
    } catch (e) {
      if (e.message !== lastError) console.log(name + ':', (lastError = e.message));
    }
    setTimeout(tick, 5000);
  };
  tick();
}

async function graph(path, params) {
  const r = await (await fetch(`https://graph.facebook.com/v26.0/${path}?${new URLSearchParams(params)}`)).json();
  if (r.error) throw new Error(r.error.message);
  return r.data || [];
}

const facebook = page => meta('FB', 'Facebook', async () => {
  const access_token = cfg.fbToken;
  const [live] = await graph(`${page}/live_videos`, { broadcast_status: '["LIVE"]', access_token });
  if (!live) return [];
  const list = await graph(`${live.id}/comments`,
    { fields: 'id,from{name},message', order: 'reverse_chronological', limit: 50, access_token });
  return list.map(c => ({ id: c.id, user: c.from?.name, text: c.message }));
});

const instagram = user => meta('IG', 'Instagram', async () => {
  const [live] = await graph(`${user}/live_media`,
    { fields: 'id,comments{id,username,text}', access_token: cfg.igToken });
  return (live?.comments?.data || []).map(c => ({ id: c.id, user: c.username, text: c.text }));
});

function rumble(url) {
  const seen = new Set();
  let first = true;
  const tick = async () => {
    try {
      const j = await (await fetch(url)).json();
      for (const s of j.livestreams || [])
        for (const m of s.chat?.recent_messages || []) {
          const key = m.created_on + m.username + m.text;
          if (!seen.has(key) && !first) push('RUMBLE', m.username, m.text);
          seen.add(key);
        }
      if (first) console.log('Rumble connected');
      first = false;
    } catch (e) { console.log('Rumble:', e.message); }
    setTimeout(tick, 5000);
  };
  tick();
}

const esc = v => String(v || '').replace(/[&<>"]/g, c => `&#${c.charCodeAt(0)};`);
const page = () => `<!doctype html><meta charset="utf-8"><title>Multichat setup</title>
<style>:root{color-scheme:light dark}body{font:16px system-ui;max-width:30em;margin:2em auto;padding:0 1em}
input{width:100%;box-sizing:border-box;padding:8px;margin:4px 0 14px}button{padding:10px 20px}</style>
<h1>Multichat setup</h1><p>Leave a box empty to skip that site. Twitch is already built into Chatterino.</p>
<form method="post" action="/save">${Object.entries(FIELDS).map(([k, label]) =>
  `<label>${label}<input name="${k}" value="${esc(cfg[k])}"></label>`).join('')}<button>Save and connect</button></form>`;

const titles = require('./titles')(require('path').join(require('path').dirname(FILE), 'accounts.json'));
const HOSTS = ['127.0.0.1:8787', 'localhost:8787'];
http.createServer((req, res) => {
  const url = new URL(req.url, 'http://localhost');
  const origin = req.headers.origin;
  // Only this computer's own setup page may talk to the bridge from a browser.
  if (!HOSTS.includes(req.headers.host) || (origin && origin !== 'http://' + req.headers.host))
    return res.writeHead(403).end();
  if (titles(req, res, url)) return;
  if (process.env.CHATTERBOX_CONFIG && url.pathname !== '/') return res.writeHead(404).end();
  if (url.pathname === '/setup') return res.writeHead(200, { 'content-type': 'text/html' }).end(page());
  if (url.pathname === '/save' && req.method === 'POST') {
    let body = '';
    req.on('data', d => { body += d; if (body.length > 5000) req.destroy(); });
    return req.on('end', () => {
      const form = new URLSearchParams(body);
      const next = Object.fromEntries(Object.keys(FIELDS).map(k => [k, (form.get(k) || '').trim()]));
      fs.writeFileSync(FILE, JSON.stringify(next, null, 2));
      res.end('Saved. Reconnecting now. You can close this tab.', () => process.exit(42)); // start.bat restarts us
    });
  }
  const q = url.searchParams.get('after');
  const after = q === null || +q > id ? id : +q;
  res.end([id, ...log.filter(m => m.id > after).map(m => m.line)].join('\n'));
}).listen(8787, '127.0.0.1', () => {
  console.log('Setup page: http://127.0.0.1:8787/setup');
  if (!process.env.CHATTERBOX_CONFIG && !fs.existsSync(FILE) && process.platform === 'win32') exec('start http://127.0.0.1:8787/setup');
  for (const [name, run] of Object.entries({ youtube, tiktok, kick, rumble, fbPage: facebook, igUser: instagram }))
    if (cfg[name]) run(cfg[name]);
});
