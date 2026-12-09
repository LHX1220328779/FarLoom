import test from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { randomUUID } from 'node:crypto';
import { directory } from './directory.mjs';

async function withDirectory(verify) {
  const dir = mkdtempSync(join(tmpdir(),'farloom-directory-')); let clock = Date.now();
  const options = { path:join(dir,'test.db'), appId:'test-app',callback:'https://example.invalid/oauth/wechat/callback',
    exchange:async code=>({owner:'wx-owner', guest:'wx-guest'})[code],now:()=>clock };
  let api=directory(options);
  try {
    function leaf() {
      const r=spawnSync('openssl',['req','-x509','-newkey','rsa:2048','-nodes','-keyout','/dev/null','-subj','/CN=QA','-days','1'],{encoding:'utf8'});
      assert.equal(r.status,0);return r.stdout;
    }
    const register=()=>api.request('register',{name:'同名电脑'});
    const call=(d,route,data={})=>api.request(route,data,d.credential,d.session);
    async function sign(d,subject,other) {
      const {url,poll}=await call(d,'login'),state=new URL(url).searchParams.get('state');
      assert.notEqual(state,poll);
      if (other) await assert.rejects(call(other,'login/poll',{poll}),{code:410});
      await api.callbackCode(state,subject); await assert.rejects(api.callbackCode(state,subject),{code:410});
      d.session=(await call(d,'login/poll',{poll})).session;assert.ok(d.session);
    }
    const beat=(d,h,applied=[])=>call(d,'presence',{host:h,applied});
    const host={uuid:randomUUID(),address:'192.0.2.15',pem:leaf()};
    const reopen=()=>{api.close();api=directory(options);};
    const advance=ms=>{clock+=ms;};
    await verify({register,call,sign,beat,host,leaf,reopen,advance});
  } finally { api.close();rmSync(dir,{recursive:true,force:true}); }
}

test('同账号设备目录保留设备 ID 与离线记录，其他账号不可临时跨入目录', () =>
  withDirectory(async ({register,call,sign,beat,host,leaf,reopen,advance}) => {
    const home=await register(), pc=await register(), guest=await register();
    assert.equal(new Set([home.id,pc.id,guest.id]).size,3);
    assert.match(home.id,/^\d{9}$/);
    const request={target:home.id,pem:leaf()};
    await sign(home,'owner',guest);await sign(pc,'owner',guest);await sign(guest,'guest',pc);
    await beat(home,host);
    assert.deepEqual((await beat(pc,null)).devices.map(d=>d.id).sort(),[home.id,pc.id].sort());
    assert.equal((await beat(pc,null)).devices.find(d=>d.id===home.id).access,true);
    assert.deepEqual((await beat(guest,null)).devices.map(d=>d.id),[guest.id]);
    await assert.rejects(call(guest,'connect',request),{code:403});
    let g=(await call(pc,'connect',request)).grant;
    assert.equal((await call(pc,'grant',{grant:g})).pending,true);
    assert.deepEqual((await beat(home,host)).grants.map(x=>x.id),[g]);
    await beat(home,host,[g]);assert.deepEqual((await call(pc,'grant',{grant:g})).host,{...host,name:'同名电脑'});
    await assert.rejects(call(guest,'grant',{grant:g}),{code:403});
    await beat(home,null);await assert.rejects(call(pc,'grant',{grant:g}),{code:403});
    advance(25000);
    assert.equal((await beat(pc,null)).devices.find(d=>d.id===home.id).online,false);
    reopen();
    assert.equal((await beat(pc,null)).devices.find(d=>d.id===home.id).online,false);
    await beat(home,host);g=(await call(pc,'connect',request)).grant;
    await call(home,'forget',{target:pc.id});
    await assert.rejects(call(pc,'grant',{grant:g}),{code:403});await assert.rejects(beat(pc,null),{code:401});
    assert.equal((await beat(home,host)).devices.some(d=>d.id===pc.id),false);
    await sign(pc,'owner');await call(pc,'logout');reopen();
    assert.equal((await beat(home,host)).devices.find(d=>d.id===pc.id).online,false);
    await assert.rejects(beat(pc,null),{code:401});
  }));

test('临时授权码在成功受理时单次消耗，未就绪或冲突时可重试，十分钟到期', () =>
  withDirectory(async ({register,call,sign,beat,host,leaf,advance}) => {
    const home=await register(), pc=await register(), guest=await register();
    await sign(home,'owner');await sign(pc,'owner');
    await assert.rejects(call(home,'code'),{code:409});
    await beat(home,host);
    const request={target:home.id,pem:leaf()};
    const old=await call(home,'code');
    const {code,seconds,generation,expiresAt}=await call(home,'code');
    assert.match(code,/^\d{6}$/);
    assert.equal(seconds,600);
    assert.notEqual(old.code,code);
    assert.notEqual(old.generation,generation);
    assert.deepEqual((await beat(home,host)).temporaryCode,{generation,expiresAt});
    assert.equal((await beat(pc,null)).temporaryCode,null);
    assert.deepEqual((await call(guest,'presence',{host:null,applied:[]})).devices, []);
    await assert.rejects(call(guest,'connect',{...request,password:old.code}),{code:403});

    await beat(home,null);
    const attempt=()=>call(guest,'connect',{...request,password:code});
    await assert.rejects(attempt(),{code:409});
    await beat(home,host);
    const existing=(await call(pc,'connect',request)).grant;
    await assert.rejects(attempt(),{code:409});
    assert.deepEqual((await beat(home,host)).temporaryCode,{generation,expiresAt});
    await call(pc,'disconnect',{grant:existing});
    const [accepted,replay]=await Promise.allSettled([attempt(),attempt()]);
    assert.equal(accepted.status,'fulfilled');
    assert.equal(replay.status,'rejected');assert.equal(replay.reason.code,403);
    const grant=accepted.value.grant;
    assert.equal((await beat(home,host,[grant])).temporaryCode,null);
    assert.equal((await call(guest,'grant',{grant})).host.uuid,host.uuid);
    await call(guest,'disconnect',{grant});
    await assert.rejects(attempt(),{code:403});

    const expiring=await call(home,'code');
    advance(expiring.seconds * 1000);
    assert.equal((await beat(home,host)).temporaryCode,null);
    await assert.rejects(call(guest,'connect',{...request,password:expiring.code}),{code:403});
  }));

test('永久授权码可重复使用并跨重启，更换或删除仅撤销该授权来源', () =>
  withDirectory(async ({register,call,sign,beat,host,leaf,reopen,advance}) => {
    const home=await register(), pc=await register(), guest=await register();
    await sign(home,'owner');await sign(pc,'owner');
    const original='fixture-permanent-original';
    const updated='fixture-permanent-updated';
    const hostRequest={target:home.id,pem:leaf()};
    const connect=password=>call(guest,'connect',{...hostRequest,password});
    await call(home,'password',{password:original});
    await beat(home,host);
    const first=(await connect(original)).grant;
    await call(guest,'disconnect',{grant:first});
    advance(601000);reopen();
    assert.equal((await beat(home,host)).permanent,true);
    const permanent=(await connect(original)).grant;
    const code=(await call(home,'code')).code;
    const temporary=(await call(guest,'connect',{target:home.id,pem:leaf(),password:code})).grant;
    const account=(await call(pc,'connect',{target:home.id,pem:leaf()})).grant;
    await beat(home,host,[permanent,temporary,account]);
    assert.equal((await call(guest,'grant',{grant:permanent})).host.uuid,host.uuid);

    await call(home,'password',{password:updated});
    await assert.rejects(call(guest,'grant',{grant:permanent}),{code:403});
    await assert.rejects(connect(original),{code:403});
    const replacement=(await connect(updated)).grant;
    const stale=assert.rejects(call(home,'password',{password:original}),{code:409});
    await call(home,'password',{password:''});
    await stale;
    await assert.rejects(call(guest,'grant',{grant:replacement}),{code:403});
    await assert.rejects(connect(updated),{code:403});
    const state=await beat(home,host,[temporary,account]);
    assert.equal(state.permanent,false);
    assert.deepEqual(state.grants.map(g=>g.id).sort(),[temporary,account].sort());
    assert.equal((await call(guest,'grant',{grant:temporary})).host.uuid,host.uuid);
    assert.equal((await call(pc,'grant',{grant:account})).host.uuid,host.uuid);
  }));
