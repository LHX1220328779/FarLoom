import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import type { ReactNode } from 'react';
import { ArrowLeft, ArrowUpRight, Check, ChevronRight, CircleUserRound, Copy, Download, Ellipsis, Eye, EyeOff, Fingerprint, KeyRound, Laptop, Layers, Link2, LoaderCircle, LockKeyhole, MessageCircle, Monitor, MonitorCheck, Plus, RefreshCw, Search, Settings, ShieldCheck, SlidersHorizontal, Unplug, UserRoundMinus, Users } from 'lucide-react';
import { IconButton, Row, Sheet } from './controls';
import { defaultAccountQuality, qualityLabel, send, snapshot } from './host';
import type { AccountDevice, Device, Quality, State } from './host';
import './desk.css';
import { FileTransfer, HostFileAccess } from './FileTransfer';
import { SessionControls } from './SessionControls';
import { AuthorizationForm, composing } from './PairingFields';
import { accountCapability, authorizationRecovery, connectionMessage, currentTemporaryCode, desktopMessage, normalizeTarget, officialQr, pairingCapability, permanentCodeError } from './pairing';
import type { AuthorizationRecovery, CodeMode } from './pairing';

type View = 'devices' | 'assist' | 'local' | 'settings';
type SheetKind = 'identity' | 'password' | 'progress' | 'manage' | 'stop' | null;
type DeviceHomeTarget = { kind: 'account'; id: string } | { kind: 'saved'; address?: string; id: string };
const labels = { devices:'我的设备', assist:'远程连接', local:'本机访问', settings:'设置' } as const;
const descriptions = { devices:'已保存的电脑与微信账号设备', assist:'连接对方的电脑，或允许对方控制本机', local:'管理这台电脑的远程访问权限', settings:'让远岚适合你的工作方式' } as const;
const groupId = (id:string) => id.replace(/^(\d{3})(\d{3})(\d{3})$/, '$1 $2 $3');
const localDate = (ms:number) => new Intl.DateTimeFormat('zh-CN',{month:'numeric',day:'numeric'}).format(ms);
const savedLabel = (d: Device) => d.name;
const savedTarget = (d: Device): DeviceHomeTarget => ({kind:'saved', address:d.address, id:d.id});
const accountTarget = (d: AccountDevice): DeviceHomeTarget => ({kind:'account', id:d.id});
const deviceButtonId = (target: DeviceHomeTarget) =>
  `desk-${target.kind}-${encodeURIComponent(target.kind === 'saved' ? target.address ?? target.id : target.id)}`;

export function DesktopDesk({state, reduced, locked, settings, connect, manage, quality, accountQuality, assistanceQuality, apps, hostPage, openUpdate, alert, pairingRequest = 0}:{
  state:State; reduced:boolean; locked:boolean; settings:ReactNode; alert:string; pairingRequest?:number;
  connect:(d:Device)=>void; manage:(d:Device)=>void; quality:(d:Device,opener?:HTMLElement)=>void; apps:(d:Device)=>void;
  accountQuality:(id:string)=>void;
  assistanceQuality:(quality:Quality)=>void;
  hostPage:(page:'clients')=>void;
  openUpdate:()=>void;
}) {
  const a = state.account, h = state.localHost, s = state.session;
  const capability = accountCapability(state);
  const pairing = pairingCapability(state);
  const qr = officialQr(state);
  const canConnect = state.capabilities?.connect !== false;
  const [view,setView] = useState<View>('assist'), [sheet,setSheet] = useState<SheetKind>(null);
  const [deviceHome,setDeviceHome] = useState<DeviceHomeTarget|null>(null);
  const [query,setQuery] = useState(''), [number,setNumber] = useState(''), [pass,setPass] = useState('');
  const [showPass,setShowPass] = useState(false), [showCode,setShowCode] = useState(false);
  const [record,setRecord] = useState<Device|null>(null), [owned,setOwned] = useState<AccountDevice|null>(null);
  const [confirm,setConfirm] = useState(false), [localError,setLocalError] = useState(''), [copied,setCopied] = useState('');
  const [assistMode,setAssistMode] = useState<CodeMode>('temporary');
  const [clock,setClock] = useState(Date.now);
  const temporaryCode = currentTemporaryCode(a, clock);
  const search = useRef<HTMLInputElement>(null), heading = useRef<HTMLHeadingElement>(null);
  const returnTo = useRef('');
  const newCode = useRef<HTMLInputElement>(null), cancelRevocation = useRef<HTMLButtonElement>(null);
  const signing = useRef(false);
  const awaitAction = useRef<{name:string;revision:number}|null>(null);
  const [mutation,setMutation] = useState<string|null>(null);
  const [mutationAccepted,setMutationAccepted] = useState(false);
  const [passwordError,setPasswordError] = useState('');
  const [lastConnect,setLastConnect] = useState<{target:string;mode?:CodeMode;revision:number;generation:number}|null>(null);
  const connectionGeneration = useRef(0);
  const [recovery,setRecovery] = useState<AuthorizationRecovery>();
  const startCommand = useRef<Promise<boolean>|null>(null);
  const [starting,setStarting] = useState(false);
  const hostPending = useRef(false);
  const [hostSaving, setHostSaving] = useState(false);
  const connecting = starting || a?.connecting;
  const active = !!(s?.busy || connecting);
  const pendingDevice = s?.busy && !connecting ? state.devices.find(d=>d.id===state.selected) : undefined;
  const signed = capability.signed;
  const codeQuality = a?.assistanceQuality ?? a?.profiles[normalizeTarget(number)] ?? defaultAccountQuality;
  const codeUnavailable = !pairing.ready ? pairing.message : !pairing.registered ? '正在注册本机设备，请重新检查服务状态。' :
    !h?.ready ? h?.active ? '远控准备中' : '远控未开启' : !a?.access ? '设备授权已关闭' : '';
  const ownedRows = (signed ? a?.devices ?? [] : []).filter(d=>!d.self);
  const savedHome = deviceHome?.kind === 'saved' ? state.devices.find(d =>
    deviceHome.address ? d.address === deviceHome.address : d.id === deviceHome.id) : undefined;
  const accountHome = deviceHome?.kind === 'account' && signed ? ownedRows.find(d=>d.id===deviceHome.id) : undefined;
  const detailName = savedHome?.name ?? accountHome?.name;
  const match = (name:string,value:string) => !query.trim() || `${name} ${value}`.toLocaleLowerCase().includes(query.trim().toLocaleLowerCase()) ||
    /^\d[\d ]+$/.test(query.trim()) && value.includes(query.replace(/\s/g,''));
  const known = state.devices.filter(d=>match(d.name,d.id));
  const mine = ownedRows.filter(d=>match(d.name,d.id));
  const accountGroups = a?.fresh ? [
    { title:'在线设备', devices:mine.filter(d=>d.online) },
    { title:'离线设备', devices:mine.filter(d=>!d.online) },
  ] : [{ title:'', devices:mine }];
  function clearRecovery() { connectionGeneration.current++;setLastConnect(null);setRecovery(undefined); }
  function go(next:View) { clearRecovery();setSheet(null);setConfirm(false);setView(next);setDeviceHome(null);setLocalError('');setPass('');setShowPass(false); }
  function chooseMode(mode:CodeMode) { if(mode===assistMode)return;clearRecovery();setAssistMode(mode);setPass('');setLocalError(''); }
  function openDevice(target: DeviceHomeTarget) { setDeviceHome(target); setLocalError(''); }
  function backToLibrary() {
    if (deviceHome) returnTo.current = deviceButtonId(deviceHome);
    setDeviceHome(null);
  }
  function open(kind:SheetKind) { setLocalError('');setPasswordError('');setConfirm(false);setPass('');setShowPass(false);setSheet(kind); }
  function showConnection() {
    if (s?.rendered) void send({action:'session.show'});
    else if (a?.connecting) open('progress');
    else if (pendingDevice) connect(pendingDevice);
  }
  function dismiss() {
    if (mutation) return;
    if (sheet==='identity' && !signed && capability.wechat && (signing.current || a?.loginPhase==='requesting' || a?.loginPhase==='pending')) void send({action:'account.cancelLogin'});
    if (sheet==='progress') {
      clearRecovery();
      // send serializes native dispatch. Fence the old callback immediately and
      // keep resubmit blocked until cancellation has reached the native core.
      const cancellation = send({action:'account.disconnect'});
      startCommand.current = cancellation;setStarting(true);
      void cancellation.finally(()=>{
        if (startCommand.current===cancellation) { startCommand.current=null;setStarting(false); }
      });
    }
    signing.current=false; awaitAction.current=null;setSheet(null);setConfirm(false);setPass('');setPasswordError('');setLocalError('');
  }
  useLayoutEffect(()=>{
    const row = returnTo.current ? document.getElementById(returnTo.current) : null;
    returnTo.current = '';
    if (row) row.focus();
    else heading.current?.focus();
  },[view,deviceHome]);
  useEffect(()=>{ if(pairingRequest) go('assist'); },[pairingRequest]);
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
    if (!op || !a || a.revision<=op.revision) return;
    if (a.completed===op.name) {
      awaitAction.current=null;setMutation(null);setMutationAccepted(false);setSheet(null);setConfirm(false);setPass('');setLocalError('');
    } else if (mutationAccepted && !a.working) {
      awaitAction.current=null;setMutation(null);setMutationAccepted(false);
      setLocalError(a.error || '无法确认操作结果，请刷新后核对；已提交的更改不会因关闭窗口撤回。');
    }
  },[a?.revision,a?.completed,a?.working,mutationAccepted]);
  useEffect(()=>{
    setClock(Date.now());
    if (!a?.codeExpiresAt) return;
    const timer=setTimeout(()=>setClock(Date.now()),Math.max(0,Math.min(2147483647,a.codeExpiresAt-Date.now()+25)));
    return ()=>clearTimeout(timer);
  },[a?.codeExpiresAt,a?.codeGeneration,a?.code]);
  function accountAction(name:'logout'|'password'|'forget', password=pass) {
    if (awaitAction.current || a?.working) return;
    if (name==='password' ? !pairing.ready || !pairing.registered : !capability.ready || !signed) {
      setLocalError(name==='password' ? pairing.message || '本机设备尚未注册，请重新检查服务。' : capability.message); return;
    }
    awaitAction.current={name,revision:a?.revision??0};
    setLocalError('');setMutation(name);setMutationAccepted(false);
    const command=name==='logout'?{action:'account.logout'} as const:name==='password'?{action:'account.password',password} as const:{action:'account.forget',target:owned!.id} as const;
    void send(command).then(ok=>{
      if (!ok) { awaitAction.current=null;setMutation(null);setLocalError(snapshot()?.account?.error || snapshot()?.error || '操作未完成，请核对状态后重试。'); }
      else setMutationAccepted(true);
    });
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
  async function copy(key:'id'|'code') {
    const ok = await send({action:'account.copy',field:key});
    if (ok) setCopied(key); else setLocalError('未能复制');
  }
  function login() {
    open('identity');
  }
  function beginLogin() {
    if (!capability.canLogin || signed || a?.working) return;
    signing.current=true;setLocalError('');
    void send({action:'account.login'}).then(ok=>{if(!ok)setLocalError(snapshot()?.account?.error || '登录请求未完成，请重试。');});
  }
  function refreshAccount() {
    if (!pairing.canRefresh) return;
    setLocalError('');
    void send({action:'account.refresh'}).then(ok=>{if(!ok)setLocalError(desktopMessage(snapshot()?.account?.error) || '服务检查未完成，请重试。');});
  }
  async function start(target:string, password?:string, mode?:CodeMode) {
    if (active || locked || a?.working || startCommand.current || !canConnect || !pairing.ready ||
      (password===undefined && !capability.canConnectDirectory)) return;
    const generation = ++connectionGeneration.current;
    setLastConnect({target,mode,revision:a?.revision??0,generation});setRecovery(undefined);
    const request = send({action:'account.connect',target,...(password===undefined?{}:{password,mode})});
    startCommand.current=request; setStarting(true);
    setLocalError(''); setConfirm(false); setSheet('progress'); setPass('');
    const ok = await request;
    if (startCommand.current !== request) return;
    startCommand.current=null; setStarting(false);
    if (connectionGeneration.current !== generation) return;
    if (!ok) setLocalError(snapshot()?.account?.error || snapshot()?.error || '无法发起连接，请重试。');
  }
  function editAuthorization() {
    if (!lastConnect?.mode || lastConnect.generation !== connectionGeneration.current || connecting || s?.busy) return;
    const next = authorizationRecovery(a, {...lastConnect,mode:lastConnect.mode}, localError);
    const {target,mode} = lastConnect;
    dismiss();setView('assist');setDeviceHome(null);setAssistMode(mode);setNumber(target);setRecovery(next);
  }
  async function changeHost(stop: boolean) {
    if (hostPending.current) return;
    hostPending.current = true; setHostSaving(true); setLocalError('');
    try {
      const ok = await send({action:'account.access',value:!stop});
      if (!ok) setLocalError(snapshot()?.error || snapshot()?.localHost?.detail || '本机远控操作未完成，请重试。');
      else if (stop) dismiss();
    } finally { hostPending.current = false; setHostSaving(false); }
  }
  const badge = (text:string,ready=false) => <span className={`desk-badge${ready?' is-ready':''}`}><i aria-hidden="true"/>{text}</span>;
  const logged = capability.canConnectDirectory;
  const liveOwned = a?.devices.find(d=>d.id===owned?.id);
  const ownStatus = (d:AccountDevice) => !a?.fresh?'状态未更新':!d.online?'离线':d.access?'在线':'远控未开启';
  const detailConnected = s?.rendered && (accountHome ? a?.target === accountHome.id : savedHome?.status === '已连接');
  const detailUnavailable = !!accountHome && (!logged || !accountHome.online || !accountHome.access);
  const update = state.update;
  const updateNotice = update?.phase === 'available' ? `发现新版本 ${update.version ?? ''}`.trimEnd() :
    update?.phase === 'ready' ? '更新已下载' : '';
  const clipboard = (key:'id'|'code',label:string) => <IconButton icon={copied===key?Check:Copy} label={copied===key?'已复制':label} onClick={()=>void copy(key)}/>;
  const openManage = (saved:Device|null, remote:AccountDevice|null) => {setRecord(saved);setOwned(remote);open('manage');};
  const nav = (v:View,Icon:typeof Monitor) => <button type="button" key={v} aria-current={view===v?'page':undefined}
    title={labels[v]} aria-label={labels[v]} onClick={()=>go(v)}><Icon size={20} strokeWidth={1.75} aria-hidden="true"/><span>{labels[v]}</span>{v==='local'&&h?.ready&&<i className="desk-light"/>}</button>;
  const accountSummary = <section className="pairing-account" aria-label="同账号设备与登录状态">
    <div className="pairing-account-heading"><CircleUserRound size={23} aria-hidden="true"/><h2>微信账号设备</h2><span>{signed?'已登录':'未登录'}</span></div>
    <p className="desk-note" role="status">{capability.message}</p>
    <div className="desk-actions"><button type="button" className="desk-command" onClick={login}>{signed?'查看微信账号':'微信登录'}</button>
      {signed && <button type="button" className="desk-command" onClick={refreshAccount} disabled={!pairing.canRefresh}>{a?.working?'正在检查…':'刷新账号设备'}</button>}
      {view!=='devices' && signed && <button type="button" className="desk-command" onClick={()=>go('devices')}>查看设备目录</button>}</div>
  </section>;
  const localAccess = <section className="pairing-local" aria-labelledby="local-access-heading">
    <div className="pairing-section-heading"><Monitor size={21} aria-hidden="true"/><div><h2 id="local-access-heading">允许控制本机</h2><p>将本机 ID 和授权码提供给对方</p></div></div>
    <div className="pairing-local-toggle"><div><strong>远程访问</strong><span role="status">{hostSaving || a?.working ? '正在更新…' : !pairing.ready ? '设备服务未就绪' : a?.access && h?.ready ? '已开启' : a?.access ? '正在准备本机' : '已关闭'}</span></div>
      <input type="checkbox" className="switch" role="switch" aria-label="允许控制本机" checked={!!(a?.access || h?.active)}
        disabled={hostSaving || locked || !!mutation || (!(a?.access || h?.active) && (!pairing.ready || !!a?.working))}
        onChange={()=>{ if(a?.access || h?.active)open('stop');else if(!pairing.ready)setLocalError(pairing.message);else void changeHost(false); }}/>
    </div>
    <div className="pairing-local-field"><span>本机设备 ID</span><div><strong className="pairing-id">{pairing.registered && a?.id ? groupId(a.id) : '尚未获取'}</strong>
      {pairing.registered && a?.id && clipboard('id','复制本机设备 ID')}</div></div>
    <div className="pairing-local-field"><span>临时授权码</span><div><strong className="pairing-id pairing-local-code">{temporaryCode ? showCode ? temporaryCode : '••••••••' : a?.code ? '已过期' : '尚未生成'}</strong>
      {temporaryCode && <><IconButton icon={showCode?EyeOff:Eye} label={showCode?'隐藏本机临时码':'显示本机临时码'} onClick={()=>setShowCode(value=>!value)}/>{clipboard('code','复制临时授权码')}</>}
      <IconButton icon={RefreshCw} label={temporaryCode?'刷新临时授权码':'生成临时授权码'} disabled={!!codeUnavailable || !!a?.working || hostSaving} onClick={()=>{
        setLocalError(''); void send({action:'account.code'}).then(ok=>{if(!ok)setLocalError(desktopMessage(snapshot()?.account?.error) || '临时码未生成，请重试。');});
      }}/></div>
      {temporaryCode && !codeUnavailable && <small>有效期至 {new Intl.DateTimeFormat('zh-CN',{hour:'2-digit',minute:'2-digit'}).format(a!.codeExpiresAt)}</small>}
    </div>
    <div className="pairing-permanent"><LockKeyhole size={18} aria-hidden="true"/><div><strong>永久授权码</strong><small>{a?.permanent?'已设置，可修改或撤销':'设置后可用于再次连接'}</small></div>
      <button type="button" className="text-action" disabled={locked || !!mutation} onClick={()=>open('password')}>{a?.permanent?'管理':'设置'}</button></div>
    <div className="pairing-local-note" role="status"><p>{codeUnavailable || '本机已允许设备码连接。关闭远程访问可停止接入。'}</p>
      {!pairing.ready && <button type="button" className="text-action" disabled={!pairing.canRefresh} onClick={refreshAccount}>重新检查服务</button>}
      {h?.error && <p className="pairing-field-error">{desktopMessage(h.detail)}</p>}
      {pairing.ready && a?.error && <p className="pairing-field-error" role="alert">{desktopMessage(a.error)}</p>}
      {localError && <p className="pairing-field-error" role="alert">{desktopMessage(localError)}</p>}
    </div>
    {view==='local' && h?.ready && <Row title="已授权设备" icon={Users} onClick={()=>hostPage('clients')}/>}
  </section>;
  return <>
    <div className="desk-shell" data-platform="desktop">
      <aside className="desk-rail"><div className="desk-wordmark"><span className="desk-brand-mark" aria-hidden="true"><Layers size={23}/></span><strong>远岚<small>你的远程工作空间</small></strong></div>
        <nav className="desk-nav" aria-label="工作台">
          {nav('assist',Link2)}{nav('devices',Monitor)}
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
          {nav('local',ShieldCheck)}
        </nav>
        <div className="desk-rail-foot"><nav className="desk-nav" aria-label="偏好">{nav('settings',Settings)}</nav>
          <button type="button" className="desk-account" onClick={login} aria-label={signed?'查看微信账号':'微信登录'}><MessageCircle size={23} aria-hidden="true"/>
            <span>{signed?'微信已登录':'微信登录'}<small>{signed?'查看账号设备':capability.wechat?'同步账号设备':'尚未配置'}</small></span><ChevronRight size={14} aria-hidden="true"/></button></div></aside>
      <main className="desk-main">
        <header className="desk-toolbar">
          <div className="desk-heading">
            {detailName && <IconButton icon={ArrowLeft} label="返回全部设备" onClick={backToLibrary}/>}
            <div><h1 tabIndex={-1} ref={heading}>{detailName ?? labels[view]}</h1><p className="desk-description">{detailName ? '连接、显示与授权，一处管理' : descriptions[view]}</p></div>
          </div>
          {view==='devices' && !detailName && <div className="desk-tools"><IconButton icon={RefreshCw} label="刷新设备" disabled={active} onClick={()=>void send({action:'devices.refresh'})}/>
            <button className="desk-command" disabled={active || !canConnect} onClick={()=>go('assist')}><Plus size={16}/>连接新设备</button></div>}
          {view==='local' && h && badge(!h.available?'暂不可用':h.ready?'允许远控':h.active?'准备中':'已关闭',h.ready)}</header>
        {active && <div className="desk-live" data-phase={s?.rendered?'ready':'pending'}><MonitorCheck size={19}/><strong role="status">{s?.recovering?'正在恢复远程桌面':s?.stopping?'正在结束连接':s?.rendered?'远控已连接':'正在连接'}</strong>
          <button type="button" className="desk-command" disabled={(!s?.recovering && s?.stopping) || (!s?.rendered && !a?.connecting && !pendingDevice)}
            onClick={showConnection}>{s?.rendered?'返回远控':'查看连接'}</button></div>}
        {s?.rendered && <details className="desk-group session-controls-disclosure"><summary>会话控制</summary><SessionControls session={s}/></details>}
        {s?.rendered && s.features?.files && state.capabilities?.files && <details className="desk-group"><summary>文件传输</summary><FileTransfer state={state.files} enabled={!s.stopping && !s.failed}/></details>}
        {updateNotice && <div className="desk-live desk-update">
          <Download size={19} aria-hidden="true" />
          <strong role="status">{updateNotice}</strong>
          <button type="button" className="desk-command" onClick={openUpdate}>查看更新</button>
        </div>}
        {view==='devices' && !detailName && <>
          {accountSummary}
          {(state.devices.length>0 || ownedRows.length>0) && <label className="desk-search"><Search size={16}/><input ref={search} type="search" value={query} onChange={e=>setQuery(e.target.value)} placeholder="搜索名称或设备 ID" aria-label="搜索设备"/></label>}
          {signed && <section className="desk-group"><h2>同账号设备目录 <span>{ownedRows.length}</span></h2>
            {accountGroups.filter(group=>group.devices.length>0).map(group=><div key={group.title} className="desk-device-group">
            {group.title && <h3>{group.title} <span>{group.devices.length}</span></h3>}
            {group.devices.map(d=><div className="desk-device" key={d.id}>
              <button type="button" id={deviceButtonId(accountTarget(d))} className="desk-device-main" onClick={()=>openDevice(accountTarget(d))}
                aria-label={`打开 ${d.name} 的设备主页 ${groupId(d.id)}`}>
                <span className="desk-glyph"><Monitor size={21}/></span>
                <span className="desk-name"><strong>{d.name}</strong><small>设备 ID {groupId(d.id)}</small></span>
                {badge(ownStatus(d),!!logged&&d.online&&d.access)}
              </button>
              <button className="desk-connect" disabled={active||!canConnect||!logged||!d.online||!d.access} onClick={()=>void start(d.id)} aria-label={`连接 ${d.name} ${groupId(d.id)}`}><ArrowUpRight size={15}/><span>连接</span></button>
              <IconButton icon={Ellipsis} label={`管理 ${d.name} ${groupId(d.id)}`} onClick={()=>openManage(null,d)}/></div>)}</div>)}
            {!mine.length && <p className="desk-empty-line">{query?'没有匹配的账号设备':'此账号尚未登录其他电脑'}</p>}</section>}
          {state.devices.length>0 && <section className="desk-group"><h2>已保存设备 <span>{state.devices.length}</span></h2>
            {known.map(d=><div className="desk-device" key={d.id}>
              <button type="button" id={deviceButtonId(savedTarget(d))} className="desk-device-main" onClick={()=>openDevice(savedTarget(d))}
                aria-label={`打开 ${d.name} 的设备主页`}>
                <span className="desk-glyph"><Laptop size={22}/></span>
                <span className="desk-name"><strong>{d.name}</strong><small>已保留设备与身份记录</small></span>
                {badge(desktopMessage(d.status),d.tone==='ready')}
              </button>
              <button className="desk-connect" aria-label={`连接 ${savedLabel(d)}`} disabled={active || !canConnect} onClick={()=>connect(d)}><ArrowUpRight size={15}/><span>连接</span></button>
              <IconButton icon={Ellipsis} label={`管理 ${savedLabel(d)}`} disabled={active} onClick={()=>openManage(d,null)}/></div>)}
            {!known.length && <p className="desk-empty-line">没有匹配的已配对设备</p>}</section>}
          {!signed && !state.devices.length && <section className="desk-empty"><span className="desk-empty-symbol" aria-hidden="true"><Monitor size={54} strokeWidth={1.2}/></span>
            <div><h2>把工作，带到眼前</h2><p>添加一台电脑，安全连接后继续你的桌面。</p></div><div className="desk-actions">
              <button className="pill primary" onClick={()=>go('assist')}><Link2 size={16} aria-hidden="true"/>使用设备 ID 连接</button>
            </div><span className="desk-empty-security"><ShieldCheck size={15} aria-hidden="true"/>每次连接都以设备授权为前提</span></section>}
        </>}
        {view==='devices' && detailName && <section className="desk-device-home" aria-label="设备主页">
          <div className="desk-home-meta">
            {savedHome ? badge(desktopMessage(savedHome.status),savedHome.tone==='ready') : accountHome && badge(ownStatus(accountHome),!!logged && accountHome.online && accountHome.access)}
            <span>{savedHome ? '已保存设备与身份' : accountHome && `设备 ID ${groupId(accountHome.id)}`}</span>
          </div>
          <div className="desk-desktop-card">
            <button className="desk-desktop-launch" type="button"
              disabled={!canConnect || locked || (!detailConnected && (active || detailUnavailable))}
              onClick={()=>{if (detailConnected) showConnection(); else if (savedHome) connect(savedHome); else if (accountHome) void start(accountHome.id);}}>
              <Monitor aria-hidden="true" size={72} strokeWidth={1.2}/>
              <span>{detailConnected?'返回远控':'进入桌面'}<ChevronRight size={17}/></span>
            </button>
            <p className="desk-preview-note">设备标识 · 连接后打开真实远程桌面</p>
            <div className="desk-home-actions">
              {savedHome && <button type="button" disabled={!canConnect||active||locked} onClick={()=>apps(savedHome)}><Layers size={17}/>远端应用</button>}
              {savedHome && <button type="button" disabled={active||locked} onClick={event=>quality(savedHome,event.currentTarget)}><SlidersHorizontal size={17}/>画质与显示</button>}
              {accountHome && <button type="button" disabled={active||locked} onClick={()=>accountQuality(accountHome.id)}><SlidersHorizontal size={17}/>画质与显示</button>}
              <button type="button" disabled={active||locked} onClick={()=>openManage(savedHome??null,accountHome??null)}><Ellipsis size={17}/>更多</button>
            </div>
          </div>
        </section>}
        {view==='assist' && <div className="pairing-workspace">
          <section className="pairing-remote" aria-labelledby="connect-peer-heading">
            <div className="pairing-section-heading"><ArrowUpRight size={21} aria-hidden="true"/><div><h2 id="connect-peer-heading">连接对方</h2><p>输入对方提供的设备信息</p></div></div>
            <AuthorizationForm key={recovery?.attempt??0} mode={assistMode} setMode={chooseMode} target={number} recovery={recovery}
              setTarget={setNumber} disabled={active||locked} unavailable={!canConnect?'当前客户端暂不能发起连接，请更新客户端后重试。':a?.working?'正在更新设备服务，请稍后连接。':pairing.message}
              retry={pairing.canRefresh?refreshAccount:undefined} retrying={a?.working}
              connect={(target,password)=>void start(target,password,assistMode)} cancel={()=>{setNumber('');clearRecovery();}}
              quality={<button type="button" className="pairing-quality" disabled={active||locked||!a?.choices} onClick={()=>assistanceQuality(codeQuality)}>
                <SlidersHorizontal size={17} aria-hidden="true"/><span>画质与显示</span><small>{qualityLabel(codeQuality)}</small><ChevronRight size={15} aria-hidden="true"/>
              </button>}/>
          </section>
          {localAccess}
        </div>}
        {view==='local' && <div className="pairing-local-page">{localAccess}</div>}
        {view==='local' && h?.ready && h.capabilities?.files && <details className="desk-group"><summary>文件授权</summary><HostFileAccess state={h.files}/></details>}
        {view==='settings' && <div className="desk-content desk-settings">{settings}
          {state.capabilities && <details className="desk-capabilities"><summary>版本与能力说明</summary>
            {state.update?.current && <p>当前版本 · {state.update.current}</p>}
            {state.capabilities.note && <p>{desktopMessage(state.capabilities.note)}</p>}
            <dl>{([{key:'connect',label:'远程连接'},{key:'host',label:'本机远控'},{key:'account',label:'设备 ID 与账号模块'},{key:'files',label:'文件通道'},{key:'update',label:'软件更新'}] as const).map(item =>
              <div key={item.key}><dt>{item.label}</dt><dd>{state.capabilities![item.key]?'已启用':'未启用'}</dd></div>)}</dl>
            <p>具体会话功能以连接后的设备能力为准。</p>
          </details>}
        </div>}
        {(alert||(!sheet&&view==='local'&&a?.error)) && <p className="error-note" role="alert">{desktopMessage(alert||a?.error)}</p>}
        {state.demo && <p className="pairing-preview-label" role="status">界面预览 · 未连接真实设备服务</p>}
      </main>
    </div>
    {sheet==='identity' && <Sheet title={signed?'微信账号':'微信登录'} compact={false} reduced={reduced} dismiss={dismiss} blockDismiss={!!mutation}>
      {signed ? <><div className="desk-account-mark"><CircleUserRound aria-hidden="true"/><strong>{capability.providerLabel} · 已登录</strong></div>
        <div className="desk-setting"><Fingerprint/><div><strong>本机设备 ID</strong><small>{groupId(a!.id)}</small></div>{clipboard('id','复制本机设备 ID')}</div>
        {confirm?<div className="desk-confirm"><p>退出将停止本机的账号远控授权。</p><button type="button" className="pill secondary" disabled={!!mutation} onClick={()=>setConfirm(false)}>取消</button>
          <button type="button" className="pill danger" disabled={!!mutation||a?.working||!capability.ready} onClick={()=>accountAction('logout')}>{mutation?'正在退出…':'退出登录'}</button></div>:
          <button type="button" className="text-action" onClick={()=>setConfirm(true)}>退出登录</button>}</> : <>
        <p className="pairing-notice" role="status" aria-live="polite">{capability.wechat ? a?.loginMessage || capability.message : capability.message}</p>
        {qr && <div className="desk-qr"><iframe title="微信官方登录二维码" src={qr} sandbox="allow-scripts allow-same-origin allow-forms" referrerPolicy="no-referrer"/></div>}
        {capability.wechat && (a?.loginPhase==='requesting'||a?.loginPhase==='pending') && <div className="desk-progress" role="status"><LoaderCircle className="working-icon" aria-hidden="true"/>
          <strong>{a.loginPhase==='requesting'?'正在请求登录…':'等待扫码与微信服务确认…'}</strong></div>}
        {capability.wechat && (a?.loginPhase==='expired'||a?.loginPhase==='failed'||a?.loginPhase==='cancelled') && <p className="pairing-hint">{a.loginPhase==='expired'?'登录已过期，请重新发起。':a.loginPhase==='cancelled'?'登录已取消。':'登录未完成，请重试。'}</p>}
        <div className="desk-actions">
          <button type="button" className="pill primary" disabled={!capability.canLogin||a?.working||a?.loginPhase==='pending'} onClick={beginLogin}>
            {capability.wechat && a?.loginPhase==='requesting'?'正在请求…':capability.wechat?'微信扫码登录':'微信登录暂不可用'}</button>
          <button type="button" className="pill secondary" onClick={dismiss}>{capability.wechat?'取消登录':'返回'}</button>
          <button type="button" className="text-action" disabled={!pairing.canRefresh} onClick={refreshAccount}>重新检查服务</button>
        </div>
      </>}
      {(localError || capability.wechat && a?.error) && <p role="alert" className="error-note">{desktopMessage(localError || a?.error)}</p>}
    </Sheet>}
    {sheet==='password'&&<Sheet title={confirm?'撤销永久授权码？':'永久授权码'} compact={false} reduced={reduced} dismiss={dismiss} blockDismiss={!!mutation}>
      {confirm ? <div className="desk-confirm"><p>旧授权码将失效，使用它建立的协助连接会断开。</p>
        <button ref={cancelRevocation} type="button" className="pill secondary" disabled={!!mutation} onClick={()=>{setLocalError('');setConfirm(false);}}>取消撤销</button>
        <button type="button" className="pill danger" disabled={!pairing.registered||!a?.permanent||a?.working||!!mutation} onClick={()=>accountAction('password','')}>{mutation?'正在撤销…':'确认撤销'}</button></div> :
        <form className="desk-form" noValidate aria-busy={!!mutation} onKeyDown={e=>{if(e.key==='Enter'&&composing(e))e.preventDefault();}}
          onSubmit={e=>{e.preventDefault();if(a?.working||mutation)return;const value=String(new FormData(e.currentTarget).get('newPermanentAuthorizationCode')??pass);const error=permanentCodeError(value);setPasswordError(error);if(error)newCode.current?.focus();else accountAction('password',value);}}>
          <div className="pairing-field"><label htmlFor="permanent-code-input">新永久授权码</label><span className="pairing-secret"><input id="permanent-code-input" name="newPermanentAuthorizationCode" ref={newCode} data-initial-focus autoComplete="new-password" type={showPass?'text':'password'}
            required placeholder="8–128 个字符" minLength={8} maxLength={128} value={pass} disabled={!!mutation} spellCheck={false} autoCapitalize="none"
            aria-invalid={!!passwordError} aria-describedby={`permanent-code-hint${passwordError?' permanent-code-validation':''}${localError||a?.error?' permanent-code-error':''}`}
            onChange={e=>{setPass(e.target.value);setPasswordError('');setLocalError('');}}/>
            <button type="button" className="secret-toggle" aria-label={showPass?'隐藏永久授权码':'显示永久授权码'} aria-pressed={showPass} disabled={!!mutation} onClick={()=>setShowPass(value=>!value)}>
              {showPass?<EyeOff size={18} aria-hidden="true"/>:<Eye size={18} aria-hidden="true"/>}</button></span></div>
          <p className="pairing-hint" id="permanent-code-hint">设置或更新后旧码失效；不会显示已保存的永久码。取消填写不会提交更改。</p>
          {passwordError&&<p id="permanent-code-validation" className="pairing-field-error" role="alert">{passwordError}</p>}
          {!pairing.registered && <p className="pairing-hint" role="status">{pairing.message || '本机设备尚未注册，请重新检查服务。'} 可先编辑，服务就绪后再保存。</p>}
          <div className="desk-actions"><button type="submit" className="pill primary" disabled={a?.working||!!mutation}>{mutation?'正在保存…':a?.permanent?'更新授权码':'设置授权码'}</button>
            <button type="button" className="pill secondary" disabled={!!mutation} onClick={dismiss}>取消</button>
            {a?.permanent&&<button type="button" className="text-action" disabled={a.working||!!mutation} onClick={()=>{setLocalError('');setPass('');setConfirm(true);}}>撤销授权码</button>}</div>
        </form>}
      {mutation&&<p role="status" className="pairing-hint">正在等待服务确认。已提交的更改不能通过关闭窗口撤回。</p>}
      {(localError||a?.error)&&<p id="permanent-code-error" role="alert" className="error-note">{desktopMessage(localError||a?.error)}</p>}
    </Sheet>}
    {sheet==='stop'&&<Sheet title="停止本机远控？" compact={false} reduced={reduced} dismiss={dismiss} blockDismiss={hostSaving}><p className="desk-note">连接到本机的设备将断开。</p>
      {localError&&<p className="error-note" role="alert">{localError}</p>}
      <div className="desk-actions"><button className="pill secondary" data-initial-focus disabled={hostSaving} onClick={dismiss}>取消</button><button className="pill danger" disabled={hostSaving} onClick={()=>void changeHost(true)}>{hostSaving?'正在停止…':'停止远控'}</button></div></Sheet>}
    {sheet==='manage'&&<Sheet title={record?.name||owned?.name||'设备'} compact={false} reduced={reduced} dismiss={dismiss} blockDismiss={!!mutation}>
      {record?<><p className="desk-note">已保存的设备与身份记录</p><Row icon={SlidersHorizontal} title="画质与显示" onClick={()=>{dismiss();quality(record);}}/>
        <Row icon={Layers} title="远端应用" disabled={!canConnect} onClick={()=>{dismiss();apps(record);}}/><Row icon={Settings} title="管理配对记录" onClick={()=>{dismiss();manage(record);}}/></>:
        liveOwned?<><div className="desk-setting"><Monitor/><div><strong>设备 ID {groupId(liveOwned.id)}</strong><small>{ownStatus(liveOwned)} · 最近登录 {localDate(liveOwned.last)}</small></div></div>
          <Row icon={SlidersHorizontal} title="画质与显示" disabled={active} onClick={()=>{dismiss();accountQuality(liveOwned.id);}}/>
          <Row icon={UserRoundMinus} title="从账号移除" onClick={()=>setConfirm(true)}/>{confirm&&<div className="desk-confirm"><p>移除「{liveOwned.name}」并撤销账号授权？</p>
            <button className="pill secondary" disabled={!!mutation} onClick={()=>setConfirm(false)}>取消</button><button className="pill danger" disabled={a?.working||!!mutation||!capability.ready} onClick={()=>accountAction('forget')}>{mutation?'正在移除…':'确认移除'}</button></div>}{(localError||a?.error)&&<p role="alert" className="error-note">{localError||a?.error}</p>}</>:
          <p className="desk-note">设备已移除</p>}</Sheet>}
    {sheet==='progress' && <Sheet title="连接电脑" compact={false} reduced={reduced} dismiss={dismiss} blockDismiss={!!connecting} allowEscapeWhenBlocked>
      <div className="desk-progress" role="status">{connecting?<LoaderCircle className="working-icon"/>:<Unplug/>}
        <strong>{desktopMessage(starting?'正在发起连接':s?.recovering?s.detail || '正在恢复远程桌面':s?.confirmResume?s.detail||'远端桌面已在运行':localError||a?.error||(s?.failed?s.detail:connectionMessage(a)))}</strong></div>
      <div className="desk-actions">{s?.confirmResume&&<button className="pill primary" onClick={()=>void send({action:'session.resume',value:true})}>继续连接</button>}
        {!connecting&&!s?.busy&&lastConnect&&<button type="button" className="pill primary" disabled={!lastConnect.mode&&!capability.ready} onClick={()=>{
          if(lastConnect.mode) editAuthorization();
          else void start(lastConnect.target);
        }}>{lastConnect.mode?'重新填写授权码':'重试连接'}</button>}
        <button className="pill secondary" onClick={dismiss}>{connecting?'取消连接':'关闭'}</button></div></Sheet>}
  </>;
}
