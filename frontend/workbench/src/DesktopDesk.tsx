import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import type { ReactNode } from 'react';
import { ArrowLeft, ArrowUpRight, Check, ChevronRight, CircleUserRound, Copy, Download, Ellipsis, Fingerprint, KeyRound, Laptop, Layers, Link2, LoaderCircle, LockKeyhole, MessageCircle, Monitor, MonitorCheck, Plus, RefreshCw, ScanLine, Search, Settings, ShieldCheck, SlidersHorizontal, Unplug, UserRoundMinus, Users } from 'lucide-react';
import { IconButton, Row, Sheet, Toggle } from './controls';
import { defaultAccountQuality, qualityLabel, send } from './host';
import type { AccountDevice, Device, Quality, State } from './host';
import './desk.css';
import { FileTransfer, HostFileAccess } from './FileTransfer';

type View = 'devices' | 'assist' | 'local' | 'settings';
type SheetKind = 'identity' | 'password' | 'progress' | 'manage' | 'stop' | null;
type DeviceHomeTarget = { kind: 'account'; id: string } | { kind: 'saved'; address?: string; id: string };
const labels = { devices:'我的设备', assist:'远程协助', local:'本机访问', settings:'设置' } as const;
const groupId = (id:string) => id.replace(/^(\d{3})(\d{3})(\d{3})$/, '$1 $2 $3');
const localDate = (ms:number) => new Intl.DateTimeFormat('zh-CN',{month:'numeric',day:'numeric'}).format(ms);
const savedLabel = (d: Device) => d.address ? `${d.name} ${d.address}` : d.name;
const savedTarget = (d: Device): DeviceHomeTarget => ({kind:'saved', address:d.address, id:d.id});
const accountTarget = (d: AccountDevice): DeviceHomeTarget => ({kind:'account', id:d.id});
const deviceButtonId = (target: DeviceHomeTarget) =>
  `desk-${target.kind}-${encodeURIComponent(target.kind === 'saved' ? target.address ?? target.id : target.id)}`;

export function DesktopDesk({state, reduced, locked, settings, addressForm, address, connect, manage, quality, accountQuality, assistanceQuality, apps, hostPage, openUpdate, alert}:{
  state:State; reduced:boolean; locked:boolean; settings:ReactNode; addressForm:ReactNode; alert:string;
  address:()=>void; connect:(d:Device)=>void; manage:(d:Device)=>void; quality:(d:Device)=>void; apps:(d:Device)=>void;
  accountQuality:(id:string)=>void;
  assistanceQuality:(quality:Quality)=>void;
  hostPage:(page:'pair'|'clients')=>void;
  openUpdate:()=>void;
}) {
  const a = state.account, h = state.localHost, s = state.session;
  const canConnect = state.capabilities?.connect !== false;
  const [view,setView] = useState<View>('devices'), [sheet,setSheet] = useState<SheetKind>(null);
  const [deviceHome,setDeviceHome] = useState<DeviceHomeTarget|null>(null);
  const [query,setQuery] = useState(''), [network,setNetwork] = useState(''), [number,setNumber] = useState(''), [pass,setPass] = useState('');
  const [record,setRecord] = useState<Device|null>(null), [owned,setOwned] = useState<AccountDevice|null>(null);
  const [confirm,setConfirm] = useState(false), [localError,setLocalError] = useState(''), [copied,setCopied] = useState('');
  const [assistMode,setAssistMode] = useState<'code'|'address'>(a?.configured?'code':'address');
  const search = useRef<HTMLInputElement>(null), heading = useRef<HTMLHeadingElement>(null);
  const returnTo = useRef('');
  const newCode = useRef<HTMLInputElement>(null), cancelRevocation = useRef<HTMLButtonElement>(null);
  const signing = useRef(false);
  const awaitAction = useRef<{name:string;revision:number}|null>(null);
  const startCommand = useRef<Promise<boolean>|null>(null);
  const [starting,setStarting] = useState(false);
  const connecting = starting || a?.connecting;
  const active = !!(s?.busy || connecting);
  const pendingDevice = s?.busy && !connecting ? state.devices.find(d=>d.id===state.selected) : undefined;
  const signed = !!a?.signed;
  const codeQuality = a?.assistanceQuality ?? a?.profiles[number] ?? defaultAccountQuality;
  const codeUnavailable = !h?.ready ? h?.active ? '远控准备中' : '远控未开启' : !a?.access ? '设备授权已关闭' : '';
  const ownedRows = (a?.devices ?? []).filter(d=>!d.self);
  const savedHome = deviceHome?.kind === 'saved' ? state.devices.find(d =>
    deviceHome.address ? d.address === deviceHome.address : d.id === deviceHome.id) : undefined;
  const accountHome = deviceHome?.kind === 'account' && signed ? ownedRows.find(d=>d.id===deviceHome.id) : undefined;
  const detailName = savedHome?.name ?? accountHome?.name;
  const match = (name:string,value:string) => !query.trim() || `${name} ${value}`.toLocaleLowerCase().includes(query.trim().toLocaleLowerCase()) ||
    /^\d[\d ]+$/.test(query.trim()) && value.includes(query.replace(/\s/g,''));
  const known = state.devices.filter(d=>match(d.name,d.address??''));
  const mine = ownedRows.filter(d=>match(d.name,d.id));
  const accountGroups = a?.fresh ? [
    { title:'在线设备', devices:mine.filter(d=>d.online) },
    { title:'离线设备', devices:mine.filter(d=>!d.online) },
  ] : [{ title:'', devices:mine }];
  function go(next:View) { setSheet(null);setConfirm(false);setView(next);setDeviceHome(null);setLocalError('');setPass(''); }
  function openDevice(target: DeviceHomeTarget) { setDeviceHome(target); setLocalError(''); }
  function backToLibrary() {
    if (deviceHome) returnTo.current = deviceButtonId(deviceHome);
    setDeviceHome(null);
  }
  function open(kind:SheetKind) { setLocalError(''); setConfirm(false); setPass(''); setSheet(kind); }
  function showConnection() {
    if (s?.rendered) void send({action:'session.show'});
    else if (a?.connecting) open('progress');
    else if (pendingDevice) connect(pendingDevice);
  }
  function dismiss() {
    if (sheet==='identity' && !signed) void send({action:'account.cancelLogin'});
    if (sheet==='progress') {
      const pending = startCommand.current;
      startCommand.current = null;
      if (pending) void pending.then(()=>send({action:'account.disconnect'})).finally(()=>setStarting(false));
      else void send({action:'account.disconnect'});
    }
    signing.current=false; awaitAction.current=null;setSheet(null);setConfirm(false);setPass('');setLocalError('');
  }
  useLayoutEffect(()=>{
    const row = returnTo.current ? document.getElementById(returnTo.current) : null;
    returnTo.current = '';
    if (row) row.focus();
    else heading.current?.focus();
  },[view,deviceHome]);
  useEffect(()=>{
    if (deviceHome && !savedHome && !accountHome) setDeviceHome(null);
  },[deviceHome,savedHome,accountHome]);
  useLayoutEffect(()=>{
    if (sheet==='password') (confirm ? cancelRevocation.current : newCode.current)?.focus({preventScroll:true});
  },[sheet,confirm]);
  useEffect(()=>{
    if (sheet==='identity' && signed && signing.current) { signing.current=false; dismiss();go('devices'); }
  },[signed,sheet]);
  useEffect(()=>{
    const op=awaitAction.current;
    if(op && a && a.revision>op.revision && a.completed===op.name) dismiss();
  },[a?.revision,a?.completed]);
  function accountAction(name:'logout'|'password'|'forget', password=pass) {
    awaitAction.current={name,revision:a?.revision??0};
    setLocalError('');
    const command=name==='logout'?{action:'account.logout'} as const:name==='password'?{action:'account.password',password} as const:{action:'account.forget',target:owned!.id} as const;
    void send(command).then(ok=>{if(!ok)setLocalError('操作未完成');});
  }
  useEffect(()=>{
    if (s?.rendered) setSheet(current => current === 'progress' ? null : current);
  },[s?.rendered]);
  useEffect(()=>{
    if (!copied) return;
    const t=setTimeout(()=>setCopied(''),1800); return ()=>clearTimeout(t);
  },[copied]);
  useEffect(()=>{
    const key=(e:KeyboardEvent)=>{
      if (sheet || locked || e.defaultPrevented) return;
      if (e.key==='Escape' && deviceHome) {
        e.preventDefault();
        backToLibrary();
        return;
      }
      if (!(e.ctrlKey || e.metaKey)) return;
      const k=e.key.toLowerCase();
      if (k==='k') { e.preventDefault();go('devices');requestAnimationFrame(()=>search.current?.focus()); }
      else if (k==='n') { e.preventDefault();go('assist'); }
      else if (k===',') { e.preventDefault();go('settings'); }
    };
    document.addEventListener('keydown',key);return ()=>document.removeEventListener('keydown',key);
  },[sheet,locked,deviceHome]);
  async function copy(key:'id'|'code'|'address') {
    const ok = await send(key==='address'?{action:'host.copy'}:{action:'account.copy',field:key});
    if (ok) setCopied(key); else setLocalError('未能复制');
  }
  function login() {
    open('identity'); signing.current=!signed;
    if (!signed && a?.configured) void send({action:'account.login'});
  }
  async function start(target:string, password?:string) {
    if (active || locked || startCommand.current) return;
    const request = send({action:'account.connect',target,...(password===undefined?{}:{password})});
    startCommand.current=request; setStarting(true);
    setLocalError(''); setConfirm(false); setSheet('progress'); setPass('');
    const ok = await request;
    if (startCommand.current !== request) return;
    startCommand.current=null; setStarting(false);
    if (!ok) setLocalError('无法发起连接');
  }
  const badge = (text:string,ready=false) => <span className={`desk-badge${ready?' is-ready':''}`}><i/>{text}</span>;
  const logged = signed && a?.fresh;
  const liveOwned = a?.devices.find(d=>d.id===owned?.id);
  const ownStatus = (d:AccountDevice) => !a?.fresh?'状态未更新':!d.online?'离线':d.access?'在线':'远控未开启';
  const detailConnected = s?.rendered && (accountHome ? a?.target === accountHome.id : savedHome?.status === '已连接');
  const detailUnavailable = !!accountHome && (!logged || !accountHome.online || !accountHome.access);
  const update = state.update;
  const updateNotice = update?.phase === 'available' ? `发现新版本 ${update.version ?? ''}`.trimEnd() :
    update?.phase === 'ready' ? '更新已下载' : '';
  const clipboard = (key:'id'|'code'|'address',label:string) => <IconButton icon={copied===key?Check:Copy} label={copied===key?'已复制':label} onClick={()=>void copy(key)}/>;
  const openManage = (saved:Device|null, remote:AccountDevice|null) => {setRecord(saved);setOwned(remote);open('manage');};
  const nav = (v:View,Icon:typeof Monitor) => <button type="button" key={v} aria-current={view===v?'page':undefined}
    title={labels[v]} onClick={()=>go(v)}><Icon size={18} strokeWidth={1.75}/><span>{labels[v]}</span>{v==='local'&&h?.ready&&<i className="desk-light"/>}</button>;
  return <>
    <div className="desk-shell" data-platform="desktop">
      <aside className="desk-rail"><div className="desk-wordmark"><Layers size={23}/><strong>远岚</strong></div>
        <nav className="desk-nav" aria-label="工作台">
          {nav('devices',Monitor)}
          {detailName && <div className="desk-rail-devices" aria-label="设备主页">
            {ownedRows.map(d=><button type="button" key={d.id} className="desk-rail-device"
              aria-current={accountHome?.id===d.id?'true':undefined}
              title={`${d.name} · ${groupId(d.id)}`} onClick={()=>openDevice(accountTarget(d))}>
              <Monitor size={15}/><span>{d.name}</span>
            </button>)}
            {state.devices.map(d=><button type="button" key={d.id} className="desk-rail-device"
              aria-current={savedHome?.id===d.id?'true':undefined} title={savedLabel(d)} onClick={()=>openDevice(savedTarget(d))}>
              <Laptop size={15}/><span>{d.name}</span>
            </button>)}
          </div>}
          {nav('assist',Link2)}{nav('local',ShieldCheck)}
        </nav>
        <div className="desk-rail-foot"><nav className="desk-nav" aria-label="偏好">{nav('settings',Settings)}</nav>
          <button className="desk-account" disabled={state.capabilities?.account === false} onClick={login} aria-label={signed?'微信账号':'微信登录'}><CircleUserRound size={23}/>
            <span>{signed?'微信账号':'微信登录'}</span><ChevronRight size={14}/></button></div></aside>
      <main className="desk-main">
        <header className="desk-toolbar">
          <div className="desk-heading">
            {detailName && <IconButton icon={ArrowLeft} label="返回全部设备" onClick={backToLibrary}/>}
            <h1 tabIndex={-1} ref={heading}>{detailName ?? labels[view]}</h1>
          </div>
          {view==='devices' && !detailName && <div className="desk-tools"><IconButton icon={RefreshCw} label="刷新设备" disabled={active} onClick={()=>void send({action:'devices.refresh'})}/>
            <button className="desk-command" disabled={active || !canConnect} onClick={()=>go('assist')}><Plus size={16}/>连接新设备</button></div>}
          {view==='local' && h && badge(!h.available?'暂不可用':h.ready?'允许远控':h.active?'准备中':'已关闭',h.ready)}</header>
        {state.capabilities?.note && <p className="desk-note" role="status">{state.capabilities.note}</p>}
        {active && <div className="desk-live"><MonitorCheck size={19}/><strong>{s?.rendered?'远控已连接':'正在连接'}</strong>
          <button type="button" className="desk-command" disabled={s?.stopping || (!s?.rendered && !a?.connecting && !pendingDevice)}
            onClick={showConnection}>{s?.rendered?'返回远控':'查看连接'}</button></div>}
        {s?.rendered && state.capabilities?.files && <details className="desk-group"><summary>文件传输</summary><FileTransfer state={state.files} enabled={!s.stopping && !s.failed}/></details>}
        {updateNotice && <div className="desk-live desk-update">
          <Download size={19} aria-hidden="true" />
          <strong role="status">{updateNotice}</strong>
          <button type="button" className="desk-command" onClick={openUpdate}>查看更新</button>
        </div>}
        {view==='devices' && !detailName && <>
          {(state.devices.length>0 || ownedRows.length>0) && <label className="desk-search"><Search size={16}/><input ref={search} type="search" value={query} onChange={e=>setQuery(e.target.value)} placeholder="搜索名称、设备 ID 或地址" aria-label="搜索设备"/></label>}
          {signed && <section className="desk-group"><h2>微信账号设备 <span>{ownedRows.length}</span></h2>
            {accountGroups.filter(group=>group.devices.length>0).map(group=><div key={group.title} className="desk-device-group">
            {group.title && <h3>{group.title} <span>{group.devices.length}</span></h3>}
            {group.devices.map(d=><div className="desk-device" key={d.id}>
              <button type="button" id={deviceButtonId(accountTarget(d))} className="desk-device-main" onClick={()=>openDevice(accountTarget(d))}
                aria-label={`打开 ${d.name} 的设备主页 ${groupId(d.id)}`}>
                <span className="desk-glyph"><Monitor size={21}/></span>
                <span className="desk-name"><strong>{d.name}</strong><small>设备 ID {groupId(d.id)}</small></span>
                {badge(ownStatus(d),!!logged&&d.online&&d.access)}
              </button>
              <button className="desk-connect" disabled={active||!logged||!d.online||!d.access} onClick={()=>void start(d.id)} aria-label={`连接 ${d.name} ${groupId(d.id)}`}><ArrowUpRight size={15}/><span>连接</span></button>
              <IconButton icon={Ellipsis} label={`管理 ${d.name} ${groupId(d.id)}`} onClick={()=>openManage(null,d)}/></div>)}</div>)}
            {!mine.length && <p className="desk-empty-line">{query?'没有匹配的账号设备':'此微信账号尚未登录其他电脑'}</p>}</section>}
          {state.devices.length>0 && <section className="desk-group"><h2>手动配对 <span>{state.devices.length}</span></h2>
            {known.map(d=><div className="desk-device" key={d.id}>
              <button type="button" id={deviceButtonId(savedTarget(d))} className="desk-device-main" onClick={()=>openDevice(savedTarget(d))}
                aria-label={`打开 ${d.name} 的设备主页${d.address ? ' '+d.address : ''}`}>
                <span className="desk-glyph"><Laptop size={22}/></span>
                <span className="desk-name"><strong>{d.name}</strong>{d.address&&<small>{d.address}</small>}</span>
                {badge(d.status,d.tone==='ready')}
              </button>
              <button className="desk-connect" aria-label={`连接 ${savedLabel(d)}`} disabled={active || !canConnect} onClick={()=>connect(d)}><ArrowUpRight size={15}/><span>连接</span></button>
              <IconButton icon={Ellipsis} label={`管理 ${savedLabel(d)}`} disabled={active} onClick={()=>openManage(d,null)}/></div>)}
            {!known.length && <p className="desk-empty-line">没有匹配的已配对设备</p>}</section>}
          {!signed && !state.devices.length && <section className="desk-empty"><span className="desk-empty-symbol"><Monitor size={34} strokeWidth={1.45}/></span>
            <h2>连接第一台电脑</h2><div className="desk-actions">
              {a?.configured && <button className="pill primary" onClick={login}><ScanLine size={16}/>微信扫码登录</button>}
              <button className={`pill ${a?.configured?'secondary':'primary'}`} disabled={!canConnect} onClick={address}><Link2 size={16}/>通过地址连接</button>
            </div></section>}
        </>}
        {view==='devices' && detailName && <section className="desk-device-home" aria-label="设备主页">
          <div className="desk-home-meta">
            {savedHome ? badge(savedHome.status,savedHome.tone==='ready') : accountHome && badge(ownStatus(accountHome),!!logged && accountHome.online && accountHome.access)}
            <span>{savedHome?.address ?? (accountHome && `设备 ID ${groupId(accountHome.id)}`)}</span>
          </div>
          <div className="desk-desktop-card">
            <button className="desk-desktop-launch" type="button"
              disabled={!canConnect || locked || (!detailConnected && (active || detailUnavailable))}
              onClick={()=>{if (detailConnected) showConnection(); else if (savedHome) connect(savedHome); else if (accountHome) void start(accountHome.id);}}>
              <Monitor aria-hidden="true" size={72} strokeWidth={1.2}/>
              <span>{detailConnected?'返回远控':'进入桌面'}<ChevronRight size={17}/></span>
            </button>
            <div className="desk-home-actions">
              {savedHome && <button type="button" disabled={!canConnect||active||locked} onClick={()=>apps(savedHome)}><Layers size={17}/>远端应用</button>}
              {accountHome && <button type="button" disabled={active||locked} onClick={()=>accountQuality(accountHome.id)}><SlidersHorizontal size={17}/>画质与显示</button>}
              <button type="button" disabled={active||locked} onClick={()=>openManage(savedHome??null,accountHome??null)}><Ellipsis size={17}/>更多</button>
            </div>
          </div>
        </section>}
        {view==='assist' && !canConnect ? <p className="desk-note">连接功能暂不可用，可在我的设备中管理已保存记录。</p> : view==='assist' && <div className="desk-content">
          <div className="desk-segments" role="group" aria-label="连接方式">{(['code','address'] as const).map(m=>
            <button key={m} aria-pressed={assistMode===m} onClick={()=>{setAssistMode(m);setPass('');setLocalError('');}}>{m==='code'?'设备 ID':'设备地址'}</button>)}</div>
          {assistMode==='code'?<form className="desk-form" onSubmit={e=>{e.preventDefault();void start(number.replace(/\s/g,''),pass);}}>
            <label>对方设备 ID<input inputMode="numeric" autoComplete="off" placeholder="000 000 000" value={groupId(number)} onChange={e=>setNumber(e.target.value.replace(/\D/g,'').slice(0,9))}/></label>
            <label>授权码<input type="password" autoComplete="off" placeholder="临时或永久授权码" maxLength={128} value={pass} onChange={e=>setPass(e.target.value)}/></label>
            {a?.configured && <Row title="画质与显示" value={qualityLabel(codeQuality)} icon={SlidersHorizontal}
              disabled={active||locked||!a.choices} onClick={()=>assistanceQuality(codeQuality)}/>}
            {!a?.configured && <p className="desk-note">设备 ID 服务尚未配置，可使用设备地址。</p>}
            <div className="desk-actions"><button type="submit" className="pill primary" disabled={!a?.configured||active||number.length!==9||!pass}><ArrowUpRight size={16}/>连接电脑</button></div>
          </form>:addressForm}
        </div>}
        {view==='local' && <div className="desk-content">{!h?.available?<p className="desk-note">当前环境无法开启本机远控。</p>:<>
          <section className="desk-group"><h2>远程访问</h2><div className="desk-setting"><ShieldCheck/><div><strong>允许控制本机</strong></div>
            <input type="checkbox" className="switch" role="switch" aria-label="允许控制本机" checked={h.ready} disabled={!!s?.busy || h.busy&&!h.ready || h.active&&!h.ready}
              onChange={()=>h.active?open('stop'):void send({action:'host.start',network})}/></div>
            {!h.active && <label className="desk-setting"><Link2/><strong>网络</strong><select value={network} aria-label="接入网络" onChange={e=>setNetwork(e.target.value)}>
              <option value="">沿用设置</option><option value="lan">局域网</option><option value="tailnet">Tailscale 私网</option></select></label>}
            {h.ready && <div className="desk-setting"><Link2/><div><strong>设备地址</strong><small>{h.address}</small></div>{clipboard('address','复制设备地址')}</div>}
            {h.error && <p role="alert" className="error-note">{h.detail}</p>}</section>
          <section className="desk-group"><h2>设备授权</h2>
            {!a?.configured ? <p className="desk-note">设备 ID 服务尚未配置。</p> : !signed ?
              <Row title="微信登录" value="未登录" icon={MessageCircle} onClick={login}/> : <>
                <div className="desk-setting"><Fingerprint/><div><strong>本机设备 ID</strong><small>{groupId(a.id)}</small></div>{clipboard('id','复制本机设备 ID')}</div>
                <Toggle title="允许同账号与授权码连接" icon={ShieldCheck} value={a.access} onChange={value=>void send({action:'account.access',value})}/>
                <div className="desk-setting"><KeyRound/><div><strong>临时授权码</strong><small>{codeUnavailable || a.code || '未生成'}</small></div>
                  {!codeUnavailable && a.code && clipboard('code','复制临时授权码')}<button className="desk-command" disabled={!!codeUnavailable||a.working}
                    onClick={()=>void send({action:'account.code'})}>{!codeUnavailable&&a.code?'换一个':'生成'}</button></div>
                <Row title="永久授权码" value={a.permanent?(codeUnavailable?'已设置 · 未启用':'已设置'):'未设置'} icon={LockKeyhole} onClick={()=>open('password')}/>
              </>}
          </section>
          {h.ready && <section className="desk-group"><h2>手动配对</h2><Row title="批准配对请求" icon={KeyRound} onClick={()=>hostPage('pair')}/>
            <Row title="已授权设备" icon={Users} onClick={()=>hostPage('clients')}/></section>}
        </>}</div>}
        {view==='local' && h?.ready && h.capabilities?.files && <details className="desk-group"><summary>文件授权</summary><HostFileAccess state={h.files}/></details>}
        {view==='settings' && <div className="desk-content desk-settings">{settings}</div>}
        {(alert||(sheet!=='password'&&localError)||(!sheet&&view==='local'&&a?.error)) && <p className="error-note" role="alert">{alert||localError||a?.error}</p>}
      </main>
    </div>
    {sheet==='identity' && <Sheet title={signed?'微信账号':'微信扫码登录'} compact={false} reduced={reduced} dismiss={dismiss}>
      {signed ? <><div className="desk-account-mark"><MessageCircle/><strong>微信已登录</strong></div>
        <div className="desk-setting"><Fingerprint/><div><strong>本机设备 ID</strong><small>{groupId(a!.id)}</small></div>{clipboard('id','复制本机设备 ID')}</div>
        {confirm?<div className="desk-confirm"><p>退出将停止本机的账号远控授权。</p><button className="pill secondary" onClick={()=>setConfirm(false)}>取消</button>
          <button className="pill danger" disabled={a?.working} onClick={()=>accountAction('logout')}>退出登录</button></div>:
          <button className="text-action" onClick={()=>setConfirm(true)}>退出登录</button>}</> :
        a?.qr ? <div className="desk-qr"><iframe title="微信官方登录二维码" src={a.qr} sandbox="allow-scripts allow-same-origin allow-forms" referrerPolicy="no-referrer"/>
          <button className="text-action" onClick={login}><RefreshCw size={14}/>刷新二维码</button></div>:
        <div className="desk-sheet-empty"><ScanLine size={34}/><strong>{!a?.configured?'微信登录服务尚未配置':a.error||'正在获取二维码'}</strong>
          {a?.configured?<button className="text-action" disabled={a.working} onClick={login}>重新获取</button>:
            <button className="pill secondary" onClick={()=>{dismiss();address();}}>通过地址连接</button>}</div>}
      {a?.error && signed && <p role="alert" className="error-note">{a.error}</p>}
    </Sheet>}
    {sheet==='password'&&a&&<Sheet title={confirm?'撤销永久授权码？':'永久授权码'} compact={false} reduced={reduced} dismiss={dismiss}>
      {confirm ? <div className="desk-confirm"><p>旧授权码将失效，使用它建立的协助连接会断开。</p>
        <button ref={cancelRevocation} type="button" className="pill secondary" onClick={()=>{setLocalError('');setConfirm(false);}}>取消</button>
        <button type="button" className="pill danger" disabled={!a.permanent||a.working} onClick={()=>accountAction('password','')}>确认撤销</button></div> :
        <form className="desk-form" onSubmit={e=>{e.preventDefault();if(pass.length>=8&&!a.working)accountAction('password');}}>
          <label>新永久授权码<input ref={newCode} data-initial-focus autoComplete="new-password" type="password" placeholder="至少 8 个字符" minLength={8} maxLength={128} value={pass} onChange={e=>setPass(e.target.value)}/></label>
          <div className="desk-actions">{a.permanent&&<button type="button" className="pill secondary" disabled={a.working} onClick={()=>{setLocalError('');setConfirm(true);}}>撤销授权码</button>}
            <button type="submit" className="pill primary" disabled={pass.length<8||a.working}>{a.permanent?'更新授权码':'设置授权码'}</button></div>
        </form>}
      {(localError||a.error)&&<p role="alert" className="error-note">{localError||a.error}</p>}
    </Sheet>}
    {sheet==='stop'&&<Sheet title="停止本机远控？" compact={false} reduced={reduced} dismiss={dismiss}><p className="desk-note">连接到本机的设备将断开。</p>
      <div className="desk-actions"><button className="pill secondary" data-initial-focus onClick={dismiss}>取消</button><button className="pill danger" onClick={()=>{void send({action:'host.stop'});dismiss();}}>停止远控</button></div></Sheet>}
    {sheet==='manage'&&<Sheet title={record?.name||owned?.name||'设备'} compact={false} reduced={reduced} dismiss={dismiss}>
      {record?<><p className="desk-note">{record.address}</p><Row icon={SlidersHorizontal} title="画质与显示" onClick={()=>{dismiss();quality(record);}}/>
        <Row icon={Layers} title="远端应用" disabled={!canConnect} onClick={()=>{dismiss();apps(record);}}/><Row icon={Settings} title="管理配对记录" onClick={()=>{dismiss();manage(record);}}/></>:
        liveOwned?<><div className="desk-setting"><Monitor/><div><strong>设备 ID {groupId(liveOwned.id)}</strong><small>{ownStatus(liveOwned)} · 最近登录 {localDate(liveOwned.last)}</small></div></div>
          <Row icon={SlidersHorizontal} title="画质与显示" disabled={active} onClick={()=>{dismiss();accountQuality(liveOwned.id);}}/>
          <Row icon={UserRoundMinus} title="从账号移除" onClick={()=>setConfirm(true)}/>{confirm&&<div className="desk-confirm"><p>移除「{liveOwned.name}」并撤销账号授权？</p>
            <button className="pill secondary" onClick={()=>setConfirm(false)}>取消</button><button className="pill danger" disabled={a?.working} onClick={()=>accountAction('forget')}>确认移除</button></div>}{a?.error&&<p role="alert" className="error-note">{a.error}</p>}</>:
          <p className="desk-note">设备已移除</p>}</Sheet>}
    {sheet==='progress' && <Sheet title="连接电脑" compact={false} reduced={reduced} dismiss={dismiss} blockDismiss={!!connecting} allowEscapeWhenBlocked>
      <div className="desk-progress" role="status">{connecting?<LoaderCircle className="working-icon"/>:<Unplug/>}
        <strong>{starting?'正在发起连接':s?.confirmResume?s.detail||'远端桌面已在运行':localError||a?.error||(s?.failed?s.detail:connecting?(s?.busy?s.title:'等待被控电脑响应'):'连接已结束')}</strong></div>
      <div className="desk-actions">{s?.confirmResume&&<button className="pill primary" onClick={()=>void send({action:'session.resume',value:true})}>继续连接</button>}
        <button className="pill secondary" onClick={dismiss}>{connecting?'取消连接':'关闭'}</button></div></Sheet>}
  </>;
}
