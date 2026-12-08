import test from 'node:test';
import assert from 'node:assert/strict';
import { request } from 'node:https';
import { carrier } from './https-fixture.mjs';

test('private HTTPS carrier preserves real host acknowledgement and explicit NAT address mapping', async () => {
  const events = [];
  const fixture = await carrier({ hostMap: { '10.77.2.2': '172.29.77.12' }, emit: event => events.push(event) });
  const { origin, caCertificate } = fixture.configuration;
  const call = (route, data = {}, device = {}, session = '') => new Promise((resolve, reject) => {
    const req = request(new URL('/v1/' + route, origin), { method: 'POST', ca: caCertificate,
      headers: { 'Content-Type': 'application/json', Authorization: 'Bearer ' + (device.credential ?? ''), 'X-Account-Session': session } }, res => {
      const chunks = [];
      res.on('data', chunk => chunks.push(chunk));
      res.on('end', () => resolve({ status: res.statusCode, value: JSON.parse(Buffer.concat(chunks)) }));
    });
    req.on('error', reject); req.end(JSON.stringify(data));
  });
  const sign = async device => {
    const login = await call('login', {}, device);
    assert.equal(login.value.url, undefined);
    const event = events.findLast(event => event.event === 'login_pending' && event.device === device.id);
    assert.equal((await call('login/poll', { poll: login.value.poll }, device)).value.pending, true);
    await fixture.command({ action: 'confirm', handle: event.handle, subject: 'synthetic-owner' });
    return (await call('login/poll', { poll: login.value.poll }, device)).value.session;
  };
  try {
    const host = (await call('register', { name: 'Synthetic Host' })).value;
    const client = (await call('register', { name: 'Synthetic Client' })).value;
    const session = await sign(host);
    const hostIdentity = { address: '10.77.2.2', uuid: '11223344-5566-7788-99aa-bbccddeeff00', pem: caCertificate };
    assert.equal((await call('presence', { host: hostIdentity, applied: [] }, host, session)).status, 200);
    const code = (await call('code', {}, host, session)).value.code;
    const grant = await call('connect', { target: host.id, password: code, pem: caCertificate }, client);
    assert.equal(grant.status, 200);
    assert.equal((await call('grant', { grant: grant.value.grant }, client)).value.pending, true);
    const batch = (await call('presence', { host: hostIdentity, applied: [] }, host, session)).value.grants;
    assert.equal(batch.length, 1);
    assert.equal(batch[0].id, grant.value.grant);
    assert.equal((await call('grant', { grant: grant.value.grant }, client)).value.pending, true);
    // Protocol-only test: a real Host must install the batch before this
    // acknowledgement in ordinary GUI acceptance; this is not that evidence.
    await call('presence', { host: hostIdentity, applied: [batch[0].id] }, host, session);
    const ready = (await call('grant', { grant: grant.value.grant }, client)).value;
    assert.equal(ready.host.address, '172.29.77.12');
    assert.equal(ready.host.uuid, hostIdentity.uuid);
    assert.equal(ready.host.pem.trim(), hostIdentity.pem.trim());
    assert.equal((await call('connect', { target: host.id, password: code, pem: caCertificate }, client)).status, 403);
    await call('disconnect', { grant: grant.value.grant }, client);
    assert.equal((await call('grant', { grant: grant.value.grant }, client)).status, 403);
    await assert.rejects(fixture.command({ action: 'confirm', handle: 'unknown', subject: 'synthetic-owner' }));
    const denied = await new Promise((resolve, reject) => {
      const req = request(new URL('/oauth/wechat/callback?code=synthetic-owner', origin), { ca: caCertificate }, res => { res.resume(); resolve(res.statusCode); });
      req.on('error', reject); req.end();
    });
    assert.equal(denied, 404);
  } finally { await fixture.close(); }
});
