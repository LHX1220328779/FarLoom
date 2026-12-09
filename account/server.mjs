import { createServer } from 'node:http';
import { pathToFileURL } from 'node:url';
import { directory } from './directory.mjs';

export function handler(registry) {
  return async (req, res) => {
    res.setHeader('Cache-Control', 'no-store');
    res.setHeader('Referrer-Policy', 'no-referrer');
    res.setHeader('X-Content-Type-Options', 'nosniff');
    try {
      const url = new URL(req.url, 'http://localhost');
      if (req.method === 'GET' && url.pathname === '/oauth/wechat/callback') {
        await registry.callbackCode(url.searchParams.get('state'), url.searchParams.get('code'));
        res.writeHead(200, { 'Content-Type': 'text/plain; charset=utf-8' }); res.end('登录成功，请返回远岚。'); return;
      }
      if (req.method !== 'POST' || !url.pathname.startsWith('/v1/') || req.headers['content-type']?.split(';')[0] !== 'application/json')
        throw Object.assign(new Error('无效的请求'), { code: 400 });
      const chunks = []; let size = 0;
      for await (const chunk of req) {
        size += chunk.length; if (size > 32768) throw Object.assign(new Error('请求过大'), { code: 413 });
        chunks.push(chunk);
      }
      let data;
      try { data = JSON.parse(Buffer.concat(chunks)); } catch {}
      if (!data || Array.isArray(data) || typeof data !== 'object') throw Object.assign(new Error('数据格式无效'), { code: 400 });
      const value = await registry.request(url.pathname.slice(4), data,
        req.headers.authorization?.replace(/^Bearer /, ''), req.headers['x-account-session'], req.socket.remoteAddress);
      res.writeHead(200, { 'Content-Type': 'application/json' }); res.end(JSON.stringify(value));
    } catch (e) {
      const code = Number.isInteger(e.code) && e.code >= 400 && e.code < 500 ? e.code : 503;
      res.writeHead(code, { 'Content-Type': 'application/json' });
      res.end(JSON.stringify({ error: code === 503 ? '账号服务暂不可用' : e.message }));
    }
  };
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  process.umask(0o077);
  const { WECHAT_APP_ID: appId, WECHAT_APP_SECRET: secret, FARLOOM_ACCOUNT_ORIGIN: origin,
    FARLOOM_ACCOUNT_DB: path, PORT = '8789' } = process.env;
  if (!path || !origin || new URL(origin).protocol !== 'https:' || new URL(origin).origin !== origin)
    throw new Error('Configure FARLOOM_ACCOUNT_DB and an HTTPS FARLOOM_ACCOUNT_ORIGIN');
  if (!!appId !== !!secret) throw new Error('WeChat requires both WECHAT_APP_ID and WECHAT_APP_SECRET');
  const registry = directory({ path, appId, loginProvider: appId ? 'wechat' : 'device', callback: origin + '/oauth/wechat/callback', exchange: appId ? async code => {
    const url = new URL('https://api.weixin.qq.com/sns/oauth2/access_token');
    url.search = new URLSearchParams({ appid: appId, secret, code, grant_type: 'authorization_code' });
    const reply = await fetch(url, { signal: AbortSignal.timeout(8000), redirect: 'error' });
    if (!reply.ok) return null;
    const data = await reply.json();
    return !data.errcode && data.access_token && data.scope?.split(',').includes('snsapi_login') ? data.openid : null;
  } : undefined });
  const server = createServer(handler(registry));
  server.listen(Number(PORT), '127.0.0.1');
  function close() { server.close(() => registry.close()); server.closeIdleConnections(); }
  process.once('SIGTERM', close); process.once('SIGINT', close);
}
