import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { randomUUID } from 'node:crypto';
import { spawnSync } from 'node:child_process';
import { directory } from './directory.mjs';

test('unlogged devices register, authorize temporary/permanent leases, and reopen normally', async () => {
  const folder = mkdtempSync(join(tmpdir(), 'farloom-device-normal-'));
  const options = { path: join(folder, 'directory.sqlite'), loginProvider: 'device' };
  let api = directory(options);
  const leaf = () => {
    const result = spawnSync('openssl', ['req','-x509','-newkey','rsa:2048','-nodes','-keyout','/dev/null','-subj','/CN=Normal Device','-days','1'], { encoding:'utf8' });
    assert.equal(result.status, 0); return result.stdout;
  };
  try {
    const capability = await api.request('capabilities', {});
    assert.equal(capability.devicePairing, true);
    assert.equal(capability.wechatAvailable, false);
    const host = await api.request('register', { name:'Host' });
    const client = await api.request('register', { name:'Client' });
    const call = (device, route, data = {}) => api.request(route, data, device.credential);
    const identity = { uuid:randomUUID(), address:'192.0.2.15', pem:leaf() };
    assert.deepEqual((await call(host, 'presence', {host:identity,applied:[]})).devices, []);
    const initial = await call(host, 'code');
    const refreshed = await call(host, 'code');
    assert.notEqual(initial.code, refreshed.code);
    const connect = async (password, mode) => {
      const {grant} = await call(client, 'connect', {target:host.id, password, mode, pem:leaf()});
      assert.equal((await call(client, 'grant', {grant})).pending, true);
      assert.equal((await call(host, 'presence', {host:identity,applied:[]})).grants[0].id, grant);
      await call(host, 'presence', {host:identity,applied:[grant]});
      assert.equal((await call(client, 'grant', {grant})).host.uuid, identity.uuid);
      await call(client, 'disconnect', {grant});
    };
    await connect(refreshed.code, 'temporary');
    assert.equal((await call(host, 'presence', {host:identity,applied:[]})).temporaryCode, null);
    await call(host, 'password', {password:'ordinary-permanent-code'});
    await connect('ordinary-permanent-code', 'permanent');
    await call(host, 'offline'); await call(client, 'offline');
    api.close(); api = directory(options);
    assert.equal((await call(host, 'presence', {host:identity,applied:[]})).permanent, true);
    await connect('ordinary-permanent-code', 'permanent');
    await call(host, 'offline'); await call(client, 'offline');
  } finally { api.close(); rmSync(folder, {recursive:true,force:true}); }
});
