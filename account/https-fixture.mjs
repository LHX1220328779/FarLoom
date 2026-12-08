// Development-only private identity carrier. Never deploy as an identity service.
// The real directory owns every authorization decision. Only the parent pipe
// can confirm a synthetic identity; no network login-confirmation endpoint exists.
import { createServer } from 'node:https';
import { randomUUID, X509Certificate } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { readlinkSync } from 'node:fs';
import { createInterface } from 'node:readline';
import { parseArgs } from 'node:util';
import { pathToFileURL } from 'node:url';
import { directory } from './directory.mjs';
import { handler } from './server.mjs';

const ipv4 = value => typeof value === 'string' && /^(?:\d{1,3}\.){3}\d{1,3}$/.test(value)
  && value.split('.').every(part => Number(part) <= 255 && String(Number(part)) === part);
const testAddress = value => ipv4(value) && /^(?:127\.|10\.|192\.168\.|172\.(?:1[6-9]|2\d|3[01])\.|198\.(?:18|19)\.)/.test(value);

export function ephemeralTls(address) {
  if (!testAddress(address)) throw new Error('Fixture requires a private IPv4 address');
  // An empty config has no default_keyfile: both PEM blocks go to captured
  // stdout. No private key, certificate or password is written to a file.
  const child = spawnSync('openssl', ['req', '-config', '/dev/null', '-new', '-x509',
    '-newkey', 'rsa:2048', '-nodes', '-subj', '/CN=FarLoom Synthetic Provider',
    '-days', '1', '-addext', `subjectAltName=IP:${address}`,
    '-addext', 'basicConstraints=critical,CA:TRUE'],
  { encoding: 'utf8', timeout: 20000, maxBuffer: 65536, stdio: ['ignore', 'pipe', 'pipe'] });
  if (child.status !== 0) throw new Error('Ephemeral TLS generation failed');
  const key = child.stdout.match(/-----BEGIN PRIVATE KEY-----[\s\S]+?-----END PRIVATE KEY-----/)?.[0];
  const cert = child.stdout.match(/-----BEGIN CERTIFICATE-----[\s\S]+?-----END CERTIFICATE-----/)?.[0];
  if (!key || !cert || !new X509Certificate(cert).checkIP(address)) throw new Error('Ephemeral TLS identity mismatch');
  return { key, cert };
}

export async function carrier({ address = '127.0.0.1', port = 0, hostMap = {}, outsideNetns = '', emit = () => {} } = {}) {
  if (!testAddress(address) || !Number.isInteger(port) || port < 0 || port > 65535)
    throw new Error('Fixture endpoint invalid');
  if (!address.startsWith('127.') && (!outsideNetns || readlinkSync('/proc/self/ns/net') === outsideNetns))
    throw new Error('Non-loopback fixture requires a separate private network namespace');
  for (const [local, advertised] of Object.entries(hostMap)) {
    if (!testAddress(local) || !testAddress(advertised)) throw new Error('Fixture address map invalid');
  }
  let clockOffset = 0;
  const now = () => Date.now() + clockOffset;
  const pending = new Map(), devices = new Map(), counters = {};
  const registry = directory({ path: ':memory:', appId: 'farloom-synthetic-https',
    callback: 'https://example.invalid/private-confirmation', loginProvider: 'private', now,
    onPrivateLogin: ({ device, state }) => {
      for (const [key, p] of pending) if (p.device === device) pending.delete(key);
      const handle = randomUUID();
      pending.set(handle, { handle, device, state, end: now() + 180000 });
      emit({ event: 'login_pending', handle, device });
    },
    exchange: async subject => ['synthetic-owner', 'synthetic-guest'].includes(subject) ? subject : null });
  const adapter = { async request(route, data, credential, session, source) {
    // This explicit test mapping models an already-configured media DNAT. It
    // neither creates routes nor changes the host UUID/certificate/applied list.
    if (route === 'presence' && data.host && hostMap[data.host.address])
      data = { ...data, host: { ...data.host, address: hostMap[data.host.address] } };
    try {
      const result = await registry.request(route, data, credential, session, source);
      counters[route + ':200'] = (counters[route + ':200'] ?? 0) + 1;
      if (route === 'register') devices.set(result.credential, result.id);
      if (route === 'login/cancel' || route === 'login/poll' && result.session)
        for (const [key, p] of pending) if (p.device === devices.get(credential)) pending.delete(key);
      return result;
    } catch (error) {
      const status = Number.isInteger(error.code) ? error.code : 503;
      counters[route + ':' + status] = (counters[route + ':' + status] ?? 0) + 1;
      throw error;
    }
  } };
  const tls = ephemeralTls(address);
  const serve = handler(adapter);
  const server = createServer({ ...tls, minVersion: 'TLSv1.2', requestTimeout: 10000,
    headersTimeout: 5000, maxHeaderSize: 16384 }, (req, res) => {
    // In particular, forbid the production WeChat callback on this carrier.
    if (req.method !== 'POST' || !req.url?.startsWith('/v1/')) {
      res.writeHead(404, { 'Content-Type': 'application/json', 'Cache-Control': 'no-store' });
      res.end('{"error":"Private fixture API only"}'); return;
    }
    void serve(req, res);
  });
  await new Promise((resolve, reject) => { server.once('error', reject); server.listen(port, address, resolve); });
  let closed = false;
  return {
    configuration: { origin: `https://${address}:${server.address().port}`, providerKind: 'private', caCertificate: tls.cert },
    async command(command) {
      if (!command || typeof command !== 'object') throw new Error('Invalid private pipe command');
      if (command.action === 'status') return { pending: [...pending.values()].filter(p => p.end > now()).map(({ handle, device }) => ({ handle, device })), counters: { ...counters } };
      if (command.action === 'confirm') {
        if (!['synthetic-owner', 'synthetic-guest'].includes(command.subject)) throw new Error('Synthetic subject only');
        const p = pending.get(command.handle);
        if (!p || p.end <= now()) throw new Error('Login request expired');
        pending.delete(command.handle);
        await registry.callbackCode(p.state, command.subject);
        return { confirmed: true, device: p.device };
      }
      if (command.action === 'advance') {
        if (!Number.isSafeInteger(command.milliseconds) || command.milliseconds < 0 || command.milliseconds > 3600000)
          throw new Error('Invalid test clock advance');
        clockOffset += command.milliseconds;
        return { advanced: command.milliseconds };
      }
      throw new Error('Unknown private pipe command');
    },
    async close() {
      if (closed) return;
      closed = true;
      server.closeAllConnections();
      await new Promise(resolve => server.close(resolve));
      registry.close();
      pending.clear(); devices.clear();
    },
  };
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const { values } = parseArgs({ options: { listen: { type: 'string', default: '127.0.0.1' },
    port: { type: 'string', default: '0' }, 'outside-netns': { type: 'string', default: '' },
    'host-map': { type: 'string', multiple: true, default: [] } } });
  const hostMap = {};
  for (const mapping of values['host-map']) {
    const [from, to, extra] = mapping.split('=');
    if (!from || !to || extra || hostMap[from]) throw new Error('Invalid explicit host mapping');
    hostMap[from] = to;
  }
  process.umask(0o077);
  const emit = event => process.stdout.write(JSON.stringify(event) + '\n');
  const fixture = await carrier({ address: values.listen, port: Number(values.port), hostMap,
    outsideNetns: values['outside-netns'], emit });
  emit({ event: 'ready', configuration: fixture.configuration, hostMap, officialWechat: false });
  const input = createInterface({ input: process.stdin });
  const stop = () => input.close();
  process.once('SIGTERM', stop); process.once('SIGINT', stop);
  try {
    for await (const line of input) {
      let command;
      try {
        if (line.length > 4096) throw new Error('Pipe command too large');
        command = JSON.parse(line);
        if (command.action === 'close') break;
        emit({ event: 'command', id: command.id ?? null, ok: true, result: await fixture.command(command) });
      } catch {
        emit({ event: 'command', id: command?.id ?? null, ok: false, error: 'Private command rejected' });
      }
    }
  } finally {
    await fixture.close();
    emit({ event: 'closed' });
  }
}
