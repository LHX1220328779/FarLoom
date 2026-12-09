import { createHash, randomBytes, randomInt, randomUUID, X509Certificate, scrypt, timingSafeEqual } from 'node:crypto';
import { DatabaseSync } from 'node:sqlite';
import { promisify } from 'node:util';

const derive = promisify(scrypt);
const secret = () => randomBytes(32).toString('base64url');
const hash = s => createHash('sha256').update(s).digest('hex');
const reject = (code, message) => { throw Object.assign(new Error(message), { code }); };
const clean = s => typeof s === 'string' && s.trim().length > 0 && s.length <= 64 && !/[\x00-\x1f\x7f]/.test(s);
const valid = s => typeof s === 'string' && /^[\w-]{43}$/.test(s);
const cert = pem => {
  if (typeof pem !== 'string' || pem.length > 4096) reject(400, '无效的证书');
  try { return new X509Certificate(pem).toString(); } catch { reject(400, '无效的证书'); }
};
const uuid = s => typeof s === 'string' && /^[a-f\d]{8}(?:-[a-f\d]{4}){3}-[a-f\d]{12}$/i.test(s);
const invalidCode = () => reject(403, '设备或授权码不可用');

// The HTTP adapter supplies a fixed WeChat code exchange. Clients never submit an account ID.
export function directory({ path, appId, callback, exchange, now = Date.now, loginProvider = 'wechat', onPrivateLogin }) {
  if (!['device', 'wechat', 'private'].includes(loginProvider) || loginProvider === 'private' && typeof onPrivateLogin !== 'function')
    throw new Error('Configure the actual identity provider');
  const db = new DatabaseSync(path);
  db.exec(`PRAGMA journal_mode=WAL;
    CREATE TABLE IF NOT EXISTS device(id TEXT PRIMARY KEY, credential TEXT UNIQUE NOT NULL,
      account TEXT, session TEXT, name TEXT NOT NULL, password TEXT);
    CREATE TABLE IF NOT EXISTS history(account TEXT, id TEXT, name TEXT NOT NULL,
      last INTEGER NOT NULL, PRIMARY KEY(account,id));`);
  const sql = text => db.prepare(text);
  const live = new Map(), logins = new Map(), grants = new Map(), codes = new Map(), limits = new Map();
  function limit(key, max, interval) {
    const x = limits.get(key);
    if (!x || x.end <= now()) limits.set(key, { n: 1, end: now() + interval });
    else if (++x.n > max) reject(429, '尝试过于频繁，请稍后再试');
  }
  function expire() {
    for (const map of [logins, grants, codes, limits, live])
      for (const [key, v] of map) if (v.end <= now()) map.delete(key);
  }
  const timer = setInterval(expire, 30000); timer.unref();
  function drop(id) {
    live.delete(id); codes.delete(id);
    for (const [key, g] of grants) if (g.target === id || g.from === id) grants.delete(key);
    for (const [key, l] of logins) if (l.id === id) logins.delete(key);
  }
  function authorized(d, token) { return d.account && valid(token) && hash(token) === d.session; }
  function listed(d) {
    return sql('SELECT id,name,last FROM history WHERE account=? ORDER BY last DESC,id').all(d.account).map(h => {
      const p = live.get(h.id), online = p?.account === d.account && p.end > now();
      return { ...h, self: h.id === d.id, online: !!online, access: !!(online && p.host) };
    });
  }
  function allowed(g) {
    const p = live.get(g.target);
    if (!p?.host || p.end <= now() || g.end <= now() || (g.method === 'account' && p.account !== g.owner) ||
        p.host.uuid !== g.uuid || p.host.pem !== g.hostPem) return false;
    const from = sql('SELECT account,session FROM device WHERE id=?').get(g.from);
    return from && (g.method !== 'account' || (from.account === g.owner && from.session === g.session));
  }
  async function request(route, data, credential = '', token = '', source = '') {
    expire();
    if (route === 'capabilities') return { protocol: 'farloom-account-v1', loginProvider,
      devicePairing: true, wechatAvailable: loginProvider === 'wechat' && !!appId && typeof exchange === 'function' };
    if (route === 'register') {
      limit('register:' + source, 30, 3600000);
      if (!clean(data.name)) reject(400, '设备名称无效');
      let id;
      do { id = String(randomInt(100000000, 1000000000)); } while (sql('SELECT 1 FROM device WHERE id=?').get(id));
      const key = secret();
      sql('INSERT INTO device(id,credential,name) VALUES(?,?,?)').run(id, hash(key), data.name.trim());
      return { id, credential: key };
    }
    if (!valid(credential)) reject(401, '设备身份无效');
    const d = sql('SELECT * FROM device WHERE credential=?').get(hash(credential));
    if (!d) reject(401, '设备身份无效');
    if (route === 'login') {
      if (loginProvider === 'device') reject(409, '微信登录尚未配置，设备授权码连接仍可使用');
      limit('login:' + d.id, 12, 600000);
      for (const [key, l] of logins) if (l.id === d.id) logins.delete(key);
      const state = secret(), poll = secret();
      logins.set(state, { id: d.id, poll: hash(poll), end: now() + 180000 });
      if (loginProvider === 'private') {
        onPrivateLogin({ device: d.id, state });
        return { poll };
      }
      const url = new URL('https://open.weixin.qq.com/connect/qrconnect');
      url.search = new URLSearchParams({ appid: appId, redirect_uri: callback, scope: 'snsapi_login',
        response_type: 'code', state, login_type: 'jssdk', self_redirect: 'true', stylelite: '1', fast_login: '0' });
      return { url: url.href, poll };
    }
    if (route === 'login/poll' || route === 'login/cancel') {
      const pair = valid(data.poll) && [...logins].find(([, l]) => l.id === d.id && l.poll === hash(data.poll));
      if (!pair) reject(410, '二维码已过期');
      const [state, l] = pair;
      if (route.endsWith('cancel')) { logins.delete(state); return {}; }
      if (l.denied) { logins.delete(state); reject(403, '微信登录未获授权'); }
      if (!l.owner) return { pending: true };
      logins.delete(state);
      for (const [key, g] of grants) if (g.method === 'account' && (g.from === d.id || g.target === d.id)) grants.delete(key);
      const session = secret();
      db.exec('BEGIN');
      try {
        sql('UPDATE device SET account=?, session=? WHERE id=?')
          .run(l.owner, hash(session), d.id);
        sql('INSERT OR REPLACE INTO history VALUES(?,?,?,?)').run(l.owner, d.id, d.name, now());
        db.exec('COMMIT');
      } catch (e) { db.exec('ROLLBACK'); throw e; }
      return { session };
    }
    const signed = authorized(d, token);
    // A supplied expired account session must be cleared by its owner. A device
    // with no account session can still use registration and code assistance.
    if (token && !signed && !['disconnect', 'offline'].includes(route)) reject(401, '账号登录已失效，请重新登录');
    if (route === 'connect') {
      if (typeof data.target !== 'string' || !/^\d{9}$/.test(data.target) || data.target === d.id)
        reject(400, '设备号无效');
      const pem = cert(data.pem), target = sql('SELECT * FROM device WHERE id=?').get(data.target);
      let method = 'account';
      if (Object.hasOwn(data, 'mode') && !['temporary', 'permanent'].includes(data.mode)) reject(400, '授权码类型无效');
      if (data.mode && !Object.hasOwn(data, 'password')) invalidCode();
      if (Object.hasOwn(data, 'password')) {
        limit('guess:' + data.target, 8, 600000); limit('source:' + source, 24, 600000);
        if (typeof data.password !== 'string' || !data.password.length || data.password.length > 128) invalidCode();
        const pass = data.password, temp = codes.get(data.target);
        if (data.mode !== 'permanent' && temp?.digest === hash(pass) && temp.end > now()) {
          method = 'temporary';
        } else if (data.mode !== 'temporary' && target?.password) {
          const [salt, digest] = target.password.split(':');
          if (!timingSafeEqual(await derive(pass, salt, 32), Buffer.from(digest, 'hex')) ||
              sql('SELECT password FROM device WHERE id=?').get(data.target)?.password !== target.password)
            invalidCode();
          method = 'permanent';
        } else invalidCode();
      } else if (!signed || !target || d.account !== target.account) reject(403, '此设备不属于当前账号');
      const p = live.get(data.target);
      if (!p?.host || (method === 'account' && p.account !== target?.account) || p.end <= now()) reject(409, '设备离线或未开启远控');
      const active = [...grants.values()].filter(g => g.end > now());
      if (active.some(g => g.pem === pem) || active.filter(g => g.target === data.target).length >= 8)
        reject(409, '连接请求正在处理');
      const id = secret();
      grants.set(id, { target: data.target, from: d.id, session: d.session, owner: p.account,
        method, uuid: p.host.uuid, hostPem: p.host.pem,
        pem, end: now() + 24000, ready: false });
      if (method === 'temporary') codes.delete(data.target);
      return { grant: id };
    }
    if (route === 'grant' || route === 'disconnect') {
      const g = grants.get(data.grant);
      if (!g || g.from !== d.id || (g.method === 'account' && !signed)) reject(403, '连接授权已失效');
      if (route === 'disconnect') { grants.delete(data.grant); return {}; }
      if (!allowed(g)) { grants.delete(data.grant); reject(403, '连接授权已失效'); }
      g.end = now() + 24000;
      return g.ready ? { host: live.get(g.target).host } : { pending: true };
    }
    if (route === 'offline') { drop(d.id); return {}; }
    if (route === 'presence') {
      let host = null;
      if (data.host) {
        const h = data.host;
        if (!uuid(h.uuid) || typeof h.address !== 'string' || !/^[a-zA-Z0-9.:\-[\]]{1,253}$/.test(h.address))
          reject(400, '无效的被控设备');
        host = { uuid: h.uuid, address: h.address, pem: cert(h.pem), name: d.name };
      }
      live.set(d.id, { account: signed ? d.account : null, host, end: now() + 20000 });
      if (!host) codes.delete(d.id);
      const active = [];
      for (const [id, g] of grants) if (g.target === d.id) {
        if (!allowed(g)) { grants.delete(id); continue; }
        g.ready = Array.isArray(data.applied) && data.applied.includes(id);
        active.push({ id, pem: g.pem });
      }
      const temporary = codes.get(d.id);
      const temporaryCode = temporary && temporary.end > now()
        ? { generation: temporary.generation, expiresAt: temporary.end } : null;
      return { devices: signed ? listed(d) : [], grants: active, permanent: !!d.password, temporaryCode };
    }
    if (route === 'logout' || route === 'forget') {
      if (!signed) reject(401, '请重新登录微信');
      const id = route === 'logout' ? d.id : data.target;
      if (typeof id !== 'string' || !sql('SELECT 1 FROM history WHERE account=? AND id=?').get(d.account, id))
        reject(404, '未找到此设备');
      if (sql('SELECT account FROM device WHERE id=?').get(id)?.account === d.account) {
        for (const [key, g] of grants) if (g.method === 'account' && (g.from === id || g.target === id)) grants.delete(key);
        const online = live.get(id);
        if (online) online.account = null;
        sql('UPDATE device SET session=NULL WHERE id=?').run(id);
      }
      if (route === 'forget') sql('DELETE FROM history WHERE account=? AND id=?').run(d.account, id);
      return {};
    }
    if (route === 'code') {
      if (!live.get(d.id)?.host) reject(409, '请先开启本机远控');
      const previous = codes.get(d.id);
      let code;
      do { code = String(randomInt(100000, 1000000)); } while (hash(code) === previous?.digest);
      const generation = randomUUID();
      const expiresAt = now() + 600000;
      codes.set(d.id, { digest: hash(code), generation, end: expiresAt });
      return { code, seconds: 600, generation, expiresAt };
    }
    if (route === 'password') {
      const p = data.password;
      if (typeof p !== 'string' || (p !== '' && (p.length < 8 || p.length > 128))) reject(400, '永久授权码需为 8 至 128 个字符');
      const salt = secret(), digest = p ? salt + ':' + (await derive(p, salt, 32)).toString('hex') : null;
      if (!sql('UPDATE device SET password=? WHERE id=? AND credential=? AND password IS ?').run(digest,d.id,d.credential,d.password).changes) {
        reject(409, '永久授权码已更改，请重新操作');
      }
      for (const [key,g] of grants) if (g.target === d.id && g.method === 'permanent') grants.delete(key);
      return {};
    }
    reject(404, '未知请求');
  }
  async function callbackCode(state, code) {
    const l = valid(state) && logins.get(state);
    if (!l || l.used || l.end <= now()) reject(410, '登录请求已失效');
    l.used = true;
    try {
      const subject = typeof code === 'string' && /^[\w-]{1,256}$/.test(code) && await exchange(code);
      if (typeof subject !== 'string' || !/^[\w-]{1,128}$/.test(subject)) reject(403, '微信未确认登录');
      if (logins.get(state) !== l || l.end <= now()) reject(410, '登录请求已失效');
      l.owner = hash(`${appId}:${subject}`);
    } catch (e) { l.denied = true; throw e; }
  }
  return { request, callbackCode, close() { clearInterval(timer); db.close(); } };
}
