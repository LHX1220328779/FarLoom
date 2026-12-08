// Private test-only provider. Parent process owns stdin/stdout pipes; there is
// no listening socket, public callback, user profile or persistent database.
import readline from 'node:readline';
import { directory } from './directory.mjs';
let clock = Date.now();
const pending = new Map(), devices = new Map();
const registry = directory({ path: ':memory:', appId: 'farloom-synthetic-bridge',
  callback: 'https://example.invalid/oauth/wechat/callback', loginProvider: 'private',
  exchange: async code => ['synthetic-owner','synthetic-guest'].includes(code) ? code : null,
  onPrivateLogin: ({ device, state }) => pending.set(device, state),
  now: () => clock });
for await (const line of readline.createInterface({ input: process.stdin })) {
  try {
    const command = JSON.parse(line);
    let value;
    if (command.route === 'fixture/confirm') {
      const state = pending.get(devices.get(command.credential));
      await registry.callbackCode(state, command.data.subject);
      value = {};
    } else if (command.route === 'fixture/advance') {
      clock += command.data.milliseconds; value = {};
    } else {
      value = await registry.request(command.route, command.data, command.credential, command.session, 'synthetic-pipe');
      if (command.route === 'register') devices.set(value.credential, value.id);
    }
    process.stdout.write(JSON.stringify({ ok: true, value }) + '\n');
  } catch (error) {
    process.stdout.write(JSON.stringify({ ok: false, status: error.code ?? 503 }) + '\n');
  }
}
registry.close();
