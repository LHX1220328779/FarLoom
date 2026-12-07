import { useEffect, useRef, useState } from 'react';
import { ArrowLeft, Check, Copy, KeyRound, Laptop, Monitor, Users } from 'lucide-react';
import { IconButton, Row, Sheet } from './controls';
import { send } from './host';
import type { AuthorizedDevice, Command, LocalHost } from './host';
import { HostFileAccess } from './FileTransfer';

export function HostSheet({ host, close, reduced }: { host: LocalHost; close: () => void; reduced: boolean }) {
  const [network, setNetwork] = useState('');
  const [request, setRequest] = useState('');
  const [pin, setPin] = useState('');
  const [alias, setAlias] = useState('');
  const [copied, setCopied] = useState(false);
  const [failure, setFailure] = useState('');
  const [selected, setSelected] = useState<AuthorizedDevice | null>(null);
  const [confirm, setConfirm] = useState<'stop' | 'revoke' | 'access' | null>(null);
  const [showAlias, setShowAlias] = useState(false);
  const input = useRef<HTMLInputElement>(null);
  const target = host.requests.length === 1 ? host.requests[0] : host.requests.find(r => r.id === request);
  const live = host.clients.find(d => d.uuid === selected?.uuid);
  const chosen = !!target && !target.ambiguous_name;
  useEffect(() => { setPin(''); setAlias(''); setShowAlias(false); if (chosen) input.current?.focus(); }, [target?.id, chosen, host.page]);
  useEffect(() => {
    if (!copied) return;
    const timer = setTimeout(() => setCopied(false), 1800);
    return () => clearTimeout(timer);
  }, [copied]);
  useEffect(() => { if (!host.ready) { setSelected(null); setConfirm(null); } }, [host.ready]);
  useEffect(() => {
    if (selected && host.page === 'clients' && !host.busy && !live) { setSelected(null); setConfirm(null); }
  }, [selected,live,host.page,host.busy]);
  async function act(command: Command) {
    setFailure('');
    const ok = await send(command);
    if (!ok) setFailure('状态已变化，请重试。');
    return ok;
  }
  function back() {
    if (host.confirmExit) { void act({ action: 'host.exit', value: false }); return; }
    if (confirm) { setConfirm(null); return; }
    if (selected) { setSelected(null); return; }
    if (host.page) { void act({ action: 'host.back' }); return; }
    close();
  }
  function dismiss() {
    if (host.confirmExit) { back(); return; }
    if (host.page) void send({ action: 'host.back' });
    close();
  }
  const title = host.confirmExit ? '停止并退出？' : confirm === 'stop' ? '停止本机远控？' : confirm === 'revoke' ? '解除设备配对？'
    : confirm === 'access' ? (selected?.enabled ? '暂停设备连接？' : '恢复设备连接？') : selected ? '设备授权'
    : host.page === 'pair' ? '配对设备' : host.page === 'clients' ? '已配对设备' : '本机被控';
  const child = !host.confirmExit && !!(confirm || selected || host.page);
  return <Sheet title={title} compact={false} reduced={reduced} dismiss={dismiss} back={back} blockDismiss={host.approving}
    leading={child && <IconButton icon={ArrowLeft} label="返回" disabled={host.approving} onClick={back} />}>
    <div className="host-sheet-body">
      {host.confirmExit || confirm ? <>
        <p className="host-confirm-copy">{host.confirmExit || confirm === 'stop' ? '当前远程连接将断开。' :
          `${selected?.name ?? '此设备'}${confirm === 'revoke' ? '需要重新配对才能连接。' : selected?.enabled ? '将暂停连接，配对保留。' : '将可以再次连接。'}`}</p>
        {selected && <small className="host-id">{selected.uuid}</small>}
        <div className="host-actions"><button className="pill secondary" onClick={back}>取消</button>
          <button className={`pill ${host.confirmExit || confirm==='stop' || confirm==='revoke' ? 'danger' : 'primary'}`} disabled={host.busy && !host.confirmExit && confirm !== 'stop'} onClick={async () => {
            if (host.confirmExit) { await act({ action: 'host.exit', value: true }); return; }
            const ok = confirm === 'stop' ? await act({ action: 'host.stop' }) : !selected ? false :
              confirm === 'revoke' ? await act({ action: 'host.revoke', target: selected.uuid }) :
              await act({ action: 'host.access', target: selected.uuid, expected: selected.enabled! });
            if (ok) { setConfirm(null); setSelected(null); }
          }}>{host.confirmExit ? '停止并退出' : confirm === 'stop' ? '停止服务' : confirm === 'revoke' ? '确认解除配对' : selected?.enabled ? '确认暂停' : '确认恢复'}</button></div>
      </> : host.page === 'pair' ? <>
        {!host.requests.length ? <div className="host-wait" role="status"><KeyRound size={24}/><strong>等待配对请求</strong><span>{host.address}</span></div> :
          <form className="host-fields" onSubmit={async e => { e.preventDefault();
            if (target && chosen && /^\d{4}$/.test(pin) && !host.approving && await act({ action:'host.approve', target: target.id, pin, alias })) setPin('');
          }}>
            {host.requests.length === 1 ? <div className="host-identity"><Monitor size={19}/><strong>{target?.display_name}</strong></div> :
              <div role="group" aria-label="请求设备">{host.requests.map(r => <Row key={r.id} title={r.display_name} value={r.id.slice(-8)}
                disabled={r.ambiguous_name || host.approving} selected={r.id === request} onClick={() => setRequest(r.id)}/>)}</div>}
            {target?.ambiguous_name && <p role="alert">存在同名请求，请在其他设备取消后重试。</p>}
            <label>配对码<input ref={input} type="password" inputMode="numeric" autoComplete="off" maxLength={4} pattern="[0-9]{4}"
              value={pin} disabled={!chosen || host.approving} onChange={e => setPin(e.target.value.replace(/\D/g,''))}/></label>
            {showAlias ? <label>本机备注<input maxLength={32} value={alias} onChange={e => setAlias(e.target.value)}/></label> :
              <button type="button" className="text-action" onClick={() => setShowAlias(true)}>添加备注</button>}
            <div className="host-actions"><button type="submit" className="pill primary" disabled={!chosen || !/^\d{4}$/.test(pin) || host.approving}>配对</button></div>
          </form>}
      </> : host.page === 'clients' ? <>
        {selected && live ? <><div className="host-identity"><Laptop size={22}/><div><strong>{live.name}</strong><small>{live.uuid}</small></div></div>
          <div className="host-actions"><button className="pill secondary destructive" disabled={host.busy} onClick={() => setConfirm('revoke')}>解除配对</button>
            <button className="pill secondary" disabled={host.busy || !live.canChange} onClick={() => { setSelected(live); setConfirm('access'); }}>{live.enabled === false ? '恢复连接' : '暂停连接'}</button></div></> :
          host.clients.length ? host.clients.map(d => <Row key={d.uuid} icon={Laptop} title={d.name} detail={d.uuid.slice(-8)} value={d.enabled === true ? '允许连接' : d.enabled === false ? '已暂停' : undefined}
            onClick={() => setSelected(d)}/>) : <p className="host-confirm-copy">{host.busy ? '正在读取设备…' : '暂无已配对设备'}</p>}
      </> : <>
        <div className="host-identity"><Monitor size={25}/><div><strong>{host.ready ? '允许远程连接' : host.active ? '正在准备' : '远控未开启'}</strong>
          {host.ready && <small>{host.address}</small>}</div>
          {host.ready && <IconButton icon={copied ? Check : Copy} label={copied ? '已复制' : '复制地址'} onClick={async () => { if (await act({ action:'host.copy' })) setCopied(true); }}/>}</div>
        {host.ready ? <><Row icon={KeyRound} title="配对设备" onClick={() => void act({ action:'host.pair' })}/>
          <Row icon={Users} title="已配对设备" onClick={() => { setSelected(null); void act({ action:'host.clients' }); }}/>
          {host.capabilities?.files !== false && <details><summary>文件授权</summary><HostFileAccess state={host.files}/></details>}
          <div className="host-actions"><button className="pill secondary destructive" onClick={() => setConfirm('stop')}>停止远控</button></div></> :
          <><div className="host-network" role="group" aria-label="接入网络">{([['','沿用设置'],['lan','局域网'],['tailnet','Tailscale 私网']] as const).map(([v,label]) =>
            <button type="button" key={v} disabled={host.active} aria-pressed={network===v} onClick={() => setNetwork(v)}>{label}</button>)}</div>
            <div className="host-actions"><button className="pill primary" disabled={host.busy || host.active} onClick={() => void act({ action:'host.start', network })}>开启远控</button></div></>}
      </>}
      {(failure || host.detail && (host.error || !host.page && host.ready && !host.detail.startsWith('本机已准备好'))) &&
        <p className={failure || host.error ? 'error-note' : 'inline-note'} role={failure || host.error ? 'alert' : 'status'}>{failure || host.detail}</p>}
    </div>
  </Sheet>;
}
