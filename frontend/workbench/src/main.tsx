import { useEffect, useId, useLayoutEffect, useRef, useState, useSyncExternalStore } from 'react';
import type { FormEvent, ReactNode } from 'react';
import { createRoot } from 'react-dom/client';
import { LayoutGroup, motion, MotionConfig } from 'motion/react';
import {
  Activity, ArrowUpRight, Check, ChevronLeft, ChevronRight, CircleHelp, Contrast, Download, Ellipsis,
  Gauge, Glasses, History, Layers, LoaderCircle, Monitor, MousePointer2, Plus, Radar, RefreshCw, Search, Settings, Shield, SlidersHorizontal, SunMoon, Trash2, TvMinimal, Volume2,
} from 'lucide-react';
import { IconButton, Row, Section, Sheet, TileIcon, Toggle } from './controls';
import { HostSheet } from './HostSheet';
import { DesktopDesk } from './DesktopDesk';
import { DiagnosticsSheet } from './DiagnosticsSheet';
import { RemoteTabs } from './RemoteTabs';
import './utilities.css';
import { autoBitrateFloor, defaultAccountQuality, formatBitrate, mbps, native, qualityLabel, resolutionName, resolutionCorrection, supportedResolution, send, snapshot, subscribe, trace } from './host';
import type { Appearance, Choice, Command, Device, Dimension, Nearby, Quality, State } from './host';
import { startBrowserPreview } from './preview';
import { desktopMessage } from './pairing';
import './style.css';
import './desktop.css';
import './glass.css';
import './pairing.css';

if (!native && import.meta.env.DEV) startBrowserPreview();

const qualityFields = [
  { dimension: 'resolution', title: '分辨率', label: resolutionName, icon: TvMinimal },
  { dimension: 'fps', title: '帧率', label: (q: Quality) => `${q.fps} fps`, icon: Activity },
  { dimension: 'bitrate', title: '码率', label: mbps, icon: Gauge },
] as const;

type Tab = 'devices' | 'settings';
type Panel = 'quality' | 'connect' | 'pair' | 'appearance' | 'input' | 'device' | 'update' | 'host' | 'diagnostics';
type AccountQualityScope = { kind:'saved'; target:string } | { kind:'assistance' };
const compactQuery = matchMedia('(max-width: 760px)');
const motionQuery = matchMedia('(prefers-reduced-motion: reduce)');
const watchMedia = (query: MediaQueryList) => (fn: () => void) => {
  query.addEventListener('change', fn);
  return () => query.removeEventListener('change', fn);
};
const subscribeSize = watchMedia(compactQuery);
const subscribeMotion = watchMedia(motionQuery);

function useTitleCollapse() {
  const [collapsed, setCollapsed] = useState(false);
  const marker = useRef<HTMLDivElement>(null);
  useEffect(() => {
    const node = marker.current;
    if (!node) return;
    const observer = new IntersectionObserver(([entry]) => setCollapsed(!entry?.isIntersecting), { root: node.closest('.content-scroll'), rootMargin: '-48px 0px 0px' });
    observer.observe(node);
    return () => observer.disconnect();
  }, []);
  return { collapsed, marker };
}

function Page({ title, lead, tools, back, children, id, header }: {
  title: string; lead?: string; tools?: ReactNode; back?: { label: string; action: () => void }; children: ReactNode; id: string;
  header?: (heading: ReactNode) => ReactNode;
}) {
  const { collapsed, marker } = useTitleCollapse();
  const heading = <h1 id={id} tabIndex={-1}>{title}</h1>;
  return <section className="page" aria-labelledby={id}>
    <div className={`page-bar ${collapsed ? 'is-collapsed' : ''}`}>
      <div className="page-leading">{back && <button type="button" className="glint back-button" aria-label={back.label} onClick={back.action}><ChevronLeft size={22} /><span>{back.label}</span></button>}</div>
      <span className="bar-title" aria-hidden="true">{title}</span>
      <div className="bar-tools">{tools}</div>
    </div>
    <div className="page-title" ref={marker}>{header ? header(heading) : heading}{lead && <p>{lead}</p>}</div>
    {children}
  </section>;
}

function MobileNavigation({ tab, choose, reduced }: { tab: Tab; choose: (next: Tab) => void; reduced: boolean }) {
  const entries = [{ id: 'devices', label: '设备', icon: Monitor }, { id: 'settings', label: '设置', icon: Settings }] as const;
  return <nav className="glint tab-dock" aria-label="工作台">
    <LayoutGroup>
      <div className="nav-items">
        {entries.map(({ id, label, icon: Icon }) => <button key={id} type="button" className="nav-item" aria-current={tab === id ? 'page' : undefined} onClick={() => choose(id)}>
          {tab === id && <motion.span aria-hidden="true" className="nav-selection" layoutId={reduced ? undefined : 'current-tab'} transition={{ type: 'spring', stiffness: 530, damping: 43 }} />}
          <Icon size={23} strokeWidth={tab === id ? 2.15 : 1.8} /><span className="nav-label">{label}</span>
        </button>)}
      </div>
    </LayoutGroup>
  </nav>;
}

function DeviceRows({ devices, selected, choose, menu, locked }: {
  devices: Device[]; selected?: string; choose: (id: string) => void; menu: (id: string) => void; locked?: boolean;
}) {
  const groups = [...new Set(devices.map(device => device.group || '已保存'))];
  return <>{groups.map(group => <Section key={group} title={group}>
    {devices.filter(device => (device.group || '已保存') === group).map(device => <div key={device.id} className="device-row-wrap">
      <button type="button" className="row device-row with-icon" data-device={device.id} onClick={() => choose(device.id)} aria-current={selected === device.id ? 'true' : undefined} disabled={locked && selected !== device.id}
        onContextMenu={e => { e.preventDefault(); if (!locked) menu(device.id); }}>
        <TileIcon icon={Monitor} tone="neutral" />
        <span className="row-copy"><strong title={device.name}>{device.name}</strong><span className="row-note">{device.address && device.tone !== 'ready' ? device.address : device.status}{device.recent ? ' · 最近连接' : ''}</span></span>
        {selected === device.id ? <Check size={20} className="row-check" /> : <ChevronRight size={17} className="row-chevron" />}
      </button>
      <button type="button" className="row-menu" aria-label={`${device.name}的更多操作`} title="更多操作" disabled={locked} onClick={() => menu(device.id)}><Ellipsis size={20} /></button>
    </div>)}
  </Section>)}</>;
}

function EmptyDevices({ add }: { add: () => void }) {
  return <div className="empty-state"><span className="device-emblem small" aria-hidden="true"><Monitor size={33} strokeWidth={1.35} /></span>
    <h2>还没有设备</h2><button type="button" className="pill primary" onClick={add}><Plus size={18} />添加设备</button></div>;
}

function DeviceSheet({ device, close, compact, reduced }: {
  device: Device; close: (change?: 'rename' | 'remove') => void; compact: boolean; reduced: boolean;
}) {
  const [name, setName] = useState(device.name);
  const [failure, setFailure] = useState('');
  const [saving, setSaving] = useState(false);
  const pending = useRef(false);
  const removal = useRef<HTMLDetailsElement>(null);
  const disclosure = useRef<HTMLElement>(null);
  const form = useId();
  const changed = !!name.trim() && name.trim() !== device.name;

  async function save(action: 'rename' | 'remove') {
    if (pending.current || (action === 'rename' && !changed)) return;
    pending.current = true;
    setSaving(true);
    setFailure('');
    const ok = await send(action === 'rename' ? { action: 'device.rename', device: device.id, name }
      : { action: 'device.remove', device: device.id });
    if (ok) close(action);
    else {
      setFailure(snapshot()?.error || '无法确认操作结果。请关闭后刷新设备库。');
      setSaving(false);
      pending.current = false;
    }
  }
  const dismiss = () => { if (!pending.current) close(); };
  const keepDevice = () => {
    if (removal.current) removal.current.open = false;
    disclosure.current?.focus({ preventScroll: true });
  };
  return <Sheet title="管理设备" dismiss={dismiss} back={() => removal.current?.open ? keepDevice() : dismiss()}
    blockDismiss={saving} compact={compact} reduced={reduced}
    footer={<>
      {failure && <p className="error-note save-error" role="alert">{failure}</p>}
      <button type="button" className="pill secondary" onClick={dismiss} disabled={saving}>取消</button>
      <button type="submit" form={form} className="pill primary" disabled={saving || !changed}>保存名称</button>
    </>}>
    <form id={form} onSubmit={event => { event.preventDefault(); void save('rename'); }} autoComplete="off">
      <div className="group form-group"><label>设备名称
        <input data-initial-focus value={name} maxLength={64} onChange={event => setName(event.target.value)} disabled={saving} />
      </label></div>
    </form>
    <details ref={removal} className="remove-disclosure">
      <summary ref={disclosure}><Trash2 size={17} aria-hidden="true" />从本机移除</summary>
      <p>从设备列表移除「{device.name}」？被控端仍保留配对授权。</p>
      <div><button type="button" className="pill secondary" onClick={keepDevice} disabled={saving}>保留设备</button>
        <button type="button" className="pill danger" onClick={() => void save('remove')} disabled={saving}>确认移除</button></div>
    </details>
  </Sheet>;
}

function DevicePage({ device, state, tools, back, connect, quality, act }: {
  device: Device; state: State; tools?: ReactNode; back?: () => void; connect: () => void; quality: () => void;
  act: (command: Command) => void;
}) {
  const home = state.home;
  const desktop = state.platform === 'desktop';
  const status = <div className="status-line" data-tone={device.tone} role="status"><span className="status-dot" />{device.status}</div>;
  const connectButton = <button type="button" className="pill primary" disabled={home?.disabled || (state.session?.busy && !state.session.rendered)} onClick={connect}>
    <ArrowUpRight size={17} />{state.session?.rendered ? '返回远控' : home?.primary ?? '连接桌面'}</button>;
  return <Page id="device-heading" title={device.name} tools={desktop ? undefined : tools} back={back && { label: '设备', action: back }}
    header={desktop ? heading => <div className="device-heading-row">
      <span className="device-glyph" aria-hidden="true"><Monitor size={32} strokeWidth={1.6} /></span>
      <div>{heading}<div className="device-meta">{status}{device.address && <span className="device-address">{device.address}</span>}</div></div>
      <div className="device-primary-actions">{connectButton}{tools}</div>
    </div> : undefined}>
    {!desktop && <div className="device-home">
      {status}
      <div className="device-home-card">
        <button type="button" className="device-home-launch" disabled={home?.disabled || (state.session?.busy && !state.session.rendered)} onClick={connect}>
          <Monitor size={64} strokeWidth={1.25} aria-hidden="true" />
          <span>{state.session?.rendered ? '返回远控' : home?.primary ?? '连接桌面'}<ChevronRight size={17}/></span>
        </button>
        {(state.quality || home?.hasDetails) && <div className="device-home-actions">
          {state.quality && <button type="button" id="quality-entry" disabled={state.session?.busy} onClick={quality}>
            <SlidersHorizontal size={17}/>画质与显示
          </button>}
          {home?.hasDetails && <button type="button" onClick={() => act({ action: 'device.details' })}>
            <Ellipsis size={17}/>设备信息
          </button>}
        </div>}
      </div>
      {device.hint && <p className="device-hint">{device.hint}</p>}
    </div>}
    {desktop && state.quality && <Section title="连接设置"><Row title="画质与显示" icon={SlidersHorizontal}
      value={qualityLabel(state.quality)} disabled={state.session?.busy} onClick={quality}/></Section>}
    {desktop && <Section title="设备">
      <Row title="远端应用" icon={Layers} tone="neutral" disabled={state.session?.busy} onClick={() => act({ action: 'session.inspect' })} />
    </Section>}
    {home?.canOpenApps && <Section title="快速启动">
      {home.apps?.map(app => {
        const target = { index: app.id, name: app.name };
        const menu = () => act({ action: 'apps.menu', ...target });
        return <div key={app.id} className="device-row-wrap">
          <Row icon={Monitor} tone="neutral" title={app.name} onClick={() => act({ action: 'apps.launch', ...target })}
            onContextMenu={e => { e.preventDefault(); menu(); }} />
          <button type="button" className="row-menu" aria-label={`${app.name}的更多操作`} title="更多操作" onClick={menu}><Ellipsis size={20} /></button>
        </div>;
      })}
      {home.appsStatus && <p className="inline-note" role="status">{home.appsStatus}</p>}
      <Row title="应用管理" icon={Layers} tone="neutral" onClick={() => act({ action: 'device.apps' })} />
      {home.canChooseApps && <Row title="整理常用应用" icon={Plus} onClick={() => act({ action: 'apps.pinned' })} />}
      {home.canRefreshApps && <Row title="刷新应用" icon={RefreshCw} tone="neutral" onClick={() => act({ action: 'apps.refresh' })} />}
    </Section>}
  </Page>;
}

function SettingPage({ state, quality, appearance, input, update, host, diagnostics, act }: {
  state: State; quality: () => void; appearance: () => void; input: () => void; update: () => void; host: () => void; diagnostics:()=>void; act: (command: Command) => void;
}) {
  const theme = { system: '跟随系统', light: '浅色', dark: '深色' }[state.appearance.theme];
  const updateStatus = state.update?.phase === 'available' ? '发现新版本' :
    state.update?.phase === 'ready' ? '更新已下载' : state.update?.current;
  return <Page id="settings-heading" title="设置">
    {state.platform !== 'desktop' && <Section title="连接">
      <Row title="画质与显示" icon={SlidersHorizontal} value={state.quality ? qualityLabel(state.quality) : undefined} disabled={!state.quality || state.session?.busy} onClick={quality} />
      {state.trackpad !== undefined && <Row title="触控方式" icon={MousePointer2} tone="neutral" value={state.trackpad ? '鼠标指针' : '屏幕触控'} onClick={input} />}
      {state.localHost?.available && <Row title="本机被控与授权" icon={Shield} tone="green"
        value={state.localHost.ready ? '已开启' : state.localHost.active ? '准备中' : '未开启'}
        disabled={state.session?.busy} onClick={host} />}
    </Section>}
    <Section title="显示">
      <Row title="外观" icon={SunMoon} tone="violet" value={theme} disabled={state.capabilities?.appearance === false} onClick={appearance} />
    </Section>
    {(state.platform === 'android' || state.update) && <Section title={state.platform==='desktop'?'软件':'更多'}>
      {state.stats !== undefined && <Toggle title="性能统计" icon={Activity} value={state.stats} onChange={value => act({ action: 'stats.set', value })} />}
      {state.platform === 'android' && <>
        <Row title="高级设置" icon={Settings} tone="neutral" onClick={() => act({ action: 'advanced.open' })} />
        <Row title="帮助" icon={CircleHelp} tone="green" onClick={() => act({ action: 'help' })} />
      </>}
      {(state.platform === 'android' || state.update) && <Row title="检查更新" icon={Download} tone="neutral"
        value={updateStatus} onClick={update} />}
      {state.diagnostics && <Row title="诊断与日志" icon={Activity} tone="neutral"
        detail="连接过程、上报状态与中文输入检查" value={state.diagnostics.active?'正在采集':'未采集'} onClick={diagnostics} />}
    </Section>}
  </Page>;
}

function UpdateSheet({ state, close, compact, reduced }: {
  state: State; close: () => void; compact: boolean; reduced: boolean;
}) {
  const update = state.update!;
  const phase = update.phase;
  const busy = ['checking', 'downloading', 'verifying', 'installing'].includes(phase);
  const canInstall = update.canInstall !== false && !state.session?.busy && !state.localHost?.active && !state.localHost?.busy && !state.files?.busy && !state.demo;
  const retryInstall = ['ready', 'authorization_cancelled', 'permission_denied', 'install_error'].includes(phase);
  const percent = update.bytes ? Math.min(100, Math.floor(update.received * 100 / update.bytes)) : 0;
  return <Sheet title="软件更新" dismiss={close} compact={compact} reduced={reduced} blockDismiss={phase === 'installing'}>
    <div className="sheet-symbol update-symbol" aria-hidden="true"><Download size={30} strokeWidth={1.6} /></div>
    <div className="session-status" role={['error','install_error','permission_denied'].includes(phase) ? 'alert' : 'status'}>
      <strong>{update.message || '检查是否有可用的新版本'}</strong>
      <p>当前版本 {update.current || '开发构建'}</p>
      {update.version && phase !== 'current' && <p>新版本 {update.version}{update.bytes ? ` · ${(update.bytes / 1048576).toFixed(1)} MB` : ''}</p>}
    </div>
    {update.notes && <p className="update-notes">{update.notes}</p>}
    {phase === 'downloading' && <div className="update-progress">
      <progress aria-label="更新下载进度" value={update.received} max={update.bytes || 1} /><span>{percent}%</span>
    </div>}
    {(retryInstall || phase === 'installed') && <details className="advanced-options"><summary>下载位置</summary><p className="inline-note update-path">{update.path}</p></details>}
    {(retryInstall || phase === 'installed') && !canInstall && <p className="inline-note">{update.blockedReason || '请先断开远控、停止本机访问并完成文件传输，再安装或重启。'}</p>}
    {state.error && <p role="alert" className="error-note">{state.error}</p>}
    <div className="session-actions">
      {phase === 'available' && <button type="button" className="pill primary" onClick={() => void send({ action: 'update.download' })}><Download size={18} />下载更新</button>}
      {retryInstall && <button type="button" className="pill primary" disabled={!canInstall} onClick={() => void send({ action: 'update.install' })}>{phase === 'ready' ? '安装更新' : '重新请求安装'}</button>}
      {phase === 'installed' && <button type="button" className="pill primary" disabled={!canInstall} onClick={() => void send({ action: 'update.restart' })}>重新打开远岚</button>}
      {!busy && !['available', 'ready', 'installed', 'authorization_cancelled', 'permission_denied', 'install_error'].includes(phase) && <button type="button" className="pill primary" onClick={() => void send({ action: 'update.check' })}>检查更新</button>}
      {['checking', 'downloading', 'verifying'].includes(phase) && <button type="button" className="pill secondary" onClick={() => void send({ action: 'update.cancel' })}>取消</button>}
    </div>
  </Sheet>;
}

function QualitySheet({ state, draft, setDraft, dimension, setDimension, cancel, apply, saving, checking, failure, compact, reduced, returnFocus }: {
  state: State; draft: Quality; setDraft: (q: Quality) => void;
  dimension: Dimension | null; setDimension: (page: Dimension | null) => void;
  cancel: () => void; apply: () => void; saving: boolean; checking: boolean; failure: string;
  compact: boolean; reduced: boolean; returnFocus?: HTMLElement | null;
}) {
  const body = useRef<HTMLDivElement>(null);
  const backButton = useRef<HTMLButtonElement>(null);
  const restoreField = useRef<Dimension | null>(null);
  const rootOffset = useRef(0);
  const title = qualityFields.find(field => field.dimension === dimension)?.title ?? '画质与显示';
  const choices = dimension ? state.qualityChoices?.[dimension] ?? [] : [];
  const selected = dimension === 'resolution' ? `${draft.width}x${draft.height}` : String(dimension === 'fps' ? draft.fps : draft.bitrateKbps);
  const busy = saving || checking;
  const resolutionInvalid = !supportedResolution(draft);
  const floor = autoBitrateFloor(draft);
  const floorChoices = state.platform === 'desktop' && draft.autoBitrate
    ? [...new Set([1000, 2000, 3000, floor, draft.bitrateKbps, ...(state.qualityChoices?.bitrate ?? [])
      .filter(choice => !choice.disabled)
      .map(choice => Number(choice.value))])]
      .filter(kbps => Number.isSafeInteger(kbps) && kbps > 0 && kbps <= draft.bitrateKbps)
      .sort((left, right) => left - right)
    : [];

  useLayoutEffect(() => {
    if (dimension) backButton.current?.focus({ preventScroll: true });
    else if (restoreField.current) document.getElementById(`quality-${restoreField.current}`)?.focus({ preventScroll: true });
    body.current?.closest('.sheet-scroll')?.scrollTo(0, dimension ? 0 : rootOffset.current);
  }, [dimension]);

  function choose(choice: Choice) {
    if (choice.disabled) return;
    if (dimension === 'resolution') {
      const [width, height] = choice.value.split('x').map(Number);
      if (width && height) setDraft({ ...draft, width, height });
    } else if (dimension === 'fps') setDraft({ ...draft, fps: Number(choice.value) });
    else if (dimension === 'bitrate') setDraft({ ...draft, bitrateKbps: Number(choice.value) });
  }
  const up = () => setDimension(null);
  return <Sheet title={title} label="取消画质修改" dismiss={cancel} back={dimension ? up : cancel} blockDismiss={busy} compact={compact} reduced={reduced} returnFocus={returnFocus}
    leading={dimension && <button ref={backButton} type="button" className="icon-button sheet-back" aria-label="返回画质与显示" title="返回画质与显示" onClick={up} disabled={busy}><ChevronLeft size={21} /></button>}
    footer={<>{failure && <p className="error-note save-error" role="alert">{failure}</p>}
      <output>{qualityLabel(draft)}</output><button type="button" className="pill primary" onClick={apply} disabled={busy}>{saving ? '正在应用' : checking ? '正在检查' : '应用'}</button></>}>
    <div ref={body}>
      {resolutionInvalid && <p className="error-note" role="alert" id="quality-resolution-error">
        已保存 {resolutionName(draft)}。{resolutionCorrection}
        <button type="button" className="mini-action" disabled={busy} onClick={() => {
          if (state.platform === 'desktop') body.current?.querySelector<HTMLInputElement>('input[name="quality-resolution"]:not(:disabled)')?.focus();
          else setDimension('resolution');
        }}>选择分辨率</button>
      </p>}
      {state.platform === 'desktop' ? <div className="quality-direct">
        {qualityFields.map(field => <fieldset key={field.dimension} className={`quality-picks ${field.dimension}`} disabled={busy}>
          <legend><field.icon size={17} /><span>{field.dimension === 'bitrate' ? '码率上限' : field.title}</span></legend>
          <div>{state.qualityChoices?.[field.dimension].map(choice => <label key={choice.value}>
            <input type="radio" name={`quality-${field.dimension}`} value={choice.value} disabled={choice.disabled}
              checked={choice.value === (field.dimension === 'resolution' ? `${draft.width}x${draft.height}` : String(field.dimension === 'fps' ? draft.fps : draft.bitrateKbps))}
              onChange={() => {
                if (field.dimension === 'resolution') { const [width, height] = choice.value.split('x').map(Number) as [number, number]; setDraft({ ...draft, width, height }); }
                else if (field.dimension === 'fps') setDraft({ ...draft, fps: Number(choice.value) });
                else setDraft({ ...draft, bitrateKbps: Number(choice.value) });
              }} />
            <span>{choice.label}</span>
          </label>)}</div>
        </fieldset>)}
        <fieldset className="quality-picks codec" disabled={busy}>
          <legend>视频编码</legend>
          <div>{(['H.264', 'HEVC', 'auto'] as const).map(codec => <label key={codec}>
            <input type="radio" name="quality-codec" value={codec}
              checked={(draft.codec ?? 'H.264') === codec} onChange={() => setDraft({ ...draft, codec })} />
            <span>{codec === 'auto' ? '自动' : codec}</span>
          </label>)}</div>
        </fieldset>
        <Section>
          <Toggle title="自动码率" value={draft.autoBitrate === true} disabled={busy} onChange={autoBitrate => setDraft({ ...draft, autoBitrate })} />
          {draft.autoBitrate && <p className="desk-note">保持所选分辨率和帧率，按网络状况调节码率。主机不支持时仍可手动连接。</p>}
          {draft.autoBitrate && <label className="row quality-floor">
            <span className="row-copy">自动码率下限</span>
            <select value={floor} disabled={busy} onChange={event => setDraft({ ...draft, autoBitrateFloorKbps: Number(event.target.value) })}>
              {floorChoices.map(kbps => <option key={kbps} value={kbps}>{formatBitrate(kbps)}</option>)}
            </select>
          </label>}
          {draft.hostAudio !== undefined && <Toggle title="被控电脑播放声音" value={draft.hostAudio} disabled={busy} onChange={hostAudio => setDraft({ ...draft, hostAudio })} />}
        </Section>
      </div> : dimension ? <fieldset className="group options" disabled={busy}><legend className="visually-hidden">{title}</legend>
          {choices.map(choice => <label key={choice.value} className="row option">
            <input type="radio" name={`quality-${dimension}`} value={choice.value} checked={selected === choice.value} disabled={choice.disabled} onChange={() => choose(choice)} />
            <span className="row-copy"><span>{choice.label}</span>{choice.note && <span className="row-note">{choice.note}</span>}</span>
            <Check className="option-check" size={22} />
          </label>)}
        </fieldset> : <Section>
        {qualityFields.map(field => <Row key={field.dimension} id={`quality-${field.dimension}`} title={field.title} icon={field.icon} value={field.label(draft)} disabled={busy}
          onClick={() => {
            restoreField.current = field.dimension;
            rootOffset.current = body.current?.closest('.sheet-scroll')?.scrollTop ?? 0;
            setDimension(field.dimension);
          }} />)}
        {draft.hostAudio !== undefined && <Toggle title="电脑播放声音" icon={Volume2} tone="neutral"
          value={draft.hostAudio} disabled={busy} onChange={hostAudio => setDraft({ ...draft, hostAudio })} />}
      </Section>}
    </div>
  </Sheet>;
}

function AppearanceSheet({ prefs, close, compact, reduced }: { prefs: Appearance; close: () => void; compact: boolean; reduced: boolean }) {
  const pending = useRef(false);
  const [saving, setSaving] = useState(false);
  const [failure, setFailure] = useState('');
  async function set(change: Partial<Appearance>) {
    if (pending.current) return;
    pending.current = true; setSaving(true); setFailure('');
    try { if (!await send({ action: 'appearance.set', prefs: { ...prefs, ...change } })) setFailure(snapshot()?.error || '外观设置未保存，请重试。'); }
    finally { pending.current = false; setSaving(false); }
  }
  const themes = [{ id: 'system', label: '系统' }, { id: 'light', label: '浅色' }, { id: 'dark', label: '深色' }] as const;
  return <Sheet title="外观" dismiss={close} compact={compact} reduced={reduced}>
    <p className="appearance-intro">选择适合当前环境的外观，文字和操作始终保持清晰。</p>
    <fieldset className="appearance-choices" disabled={saving}><legend className="visually-hidden">颜色模式</legend>
      {themes.map(theme => <label key={theme.id}><input type="radio" name="appearance" checked={prefs.theme === theme.id} onChange={() => set({ theme: theme.id })} />
        <span className={`appearance-preview ${theme.id}`} aria-hidden="true"><i /><b><em /><em /><em /></b></span><span>{theme.label}</span><Check size={16} /></label>)}
    </fieldset>
    <Section>
      <Toggle title="降低透明度" icon={Glasses} disabled={saving} value={prefs.solid} onChange={solid => void set({ solid })} />
      <Toggle title="减少动态效果" icon={Activity} disabled={saving} value={prefs.reduceMotion} onChange={reduceMotion => void set({ reduceMotion })} />
      <Toggle title="提高对比度" icon={Contrast} disabled={saving} value={prefs.contrast} onChange={contrast => void set({ contrast })} />
    </Section>
    {failure && <p className="error-note" role="alert">{failure}</p>}
  </Sheet>;
}

function InputSheet({ trackpad, change, close, compact, reduced }: {
  trackpad: boolean; change: (value: boolean) => void; close: () => void; compact: boolean; reduced: boolean;
}) {
  return <Sheet title="触控方式" dismiss={close} compact={compact} reduced={reduced}>
    <fieldset className="group options"><legend className="visually-hidden">触控方式</legend>
      {[{ value: true, label: '鼠标指针' }, { value: false, label: '屏幕触控' }].map(({ value, label }) => <label key={label} className="row option">
        <input type="radio" name="touch-mode" checked={trackpad === value} onChange={() => change(value)} />
        <span className="row-copy">{label}</span><Check className="option-check" size={22} />
      </label>)}
    </fieldset>
  </Sheet>;
}

type AddressDraft = { name: string; address: string; naming: boolean; existing: boolean };
const emptyAddressDraft: AddressDraft = { name: '', address: '', naming: false, existing: false };

function AddForm({ back, busy, disabled, error, demo, submit, help, nearby, desktopDraft, cancel }:
  { back?: () => void; busy?: boolean; disabled?: boolean; error?: string; demo?: boolean; submit: (name: string, address: string, existing: boolean) => void;
    help?: () => void; nearby?: Nearby; desktopDraft?: { value: AddressDraft; update: (draft: AddressDraft) => void }; cancel?: () => void }) {
  const formId = useId();
  const [localDraft, setLocalDraft] = useState(emptyAddressDraft);
  const [showNearby, setShowNearby] = useState(false);
  const scan = showNearby ? nearby : undefined;
  const draft = desktopDraft?.value ?? localDraft;
  const update = desktopDraft?.update ?? setLocalDraft;
  const { name, address, naming, existing } = draft;
  const enabled = !busy && !disabled && !demo && !!address.trim();
  const onSubmit = (e: FormEvent<HTMLFormElement>) => {
    e.preventDefault();
    if (!enabled) return;
    const button = (e.nativeEvent as SubmitEvent).submitter;
    const verify = button instanceof HTMLButtonElement ? button.value === 'existing' : existing;
    // Read the submitted controls as well as updating the draft. A final IME
    // input event may be committed in the same turn as the submit event.
    const values = new FormData(e.currentTarget);
    const submittedName = values.get('name')?.toString() ?? name;
    const submittedAddress = values.get('address')?.toString() ?? address;
    update({ ...draft, name: submittedName, address: submittedAddress, existing: verify });
    submit(submittedName, submittedAddress, verify);
  };
  const form = <form id={formId} className="add-form" onSubmit={onSubmit} autoComplete="off" aria-busy={!!busy}
    onKeyDown={e => {
      if (e.nativeEvent.isComposing || e.nativeEvent.keyCode === 229) { if (e.key === 'Enter') e.preventDefault(); return; }
      if (e.key === 'Escape' && cancel && !busy) { e.preventDefault();e.stopPropagation();cancel(); }
    }}>
    <div className="group form-group">
      {!back && naming && <label>备注<input name="name" value={name} maxLength={64} onChange={e => update({ ...draft, name: e.target.value })} placeholder="可选" disabled={busy} /></label>}
      <label htmlFor={`${formId}-address`}>设备地址<input id={`${formId}-address`} name="address" data-initial-focus={!back || undefined} value={address} maxLength={260} inputMode="url" enterKeyHint="done" autoCapitalize="none" spellCheck={false} onChange={e => update({ ...draft, address: e.target.value })} placeholder="主机名或 IP 地址" disabled={busy} aria-invalid={!!error} aria-describedby={`${formId}-hint${error ? ` ${formId}-error` : ''}`} /></label>
    </div>
    <p className="pairing-hint" id={`${formId}-hint`}>地址 + PIN 手动配对：继续后请在被控电脑输入本次 4 位 PIN 并批准，无需登录账号。</p>
    {nearby && <>
      <button type="button" className="text-action" disabled={busy || disabled} onClick={() => {
        setShowNearby(!scan?.busy);
        void send({ action: scan?.busy ? 'devices.stopDiscovery' : 'devices.discover' });
      }}><Radar size={18} aria-hidden="true" />{scan?.busy ? '停止查找' : '查找附近电脑'}</button>
      {scan?.busy && <p className="inline-note" role="status">正在查找附近电脑…</p>}
      {scan?.error && <p className="error-note" role="status">{scan.error}</p>}
      {scan?.results && (scan.results.length ? <Section title="附近电脑">
        {scan.results.map(found => <Row key={found.address} title={found.name} detail={found.address} icon={Monitor} tone="neutral"
          disabled={busy || disabled} onClick={() => update({ ...draft, name: found.name, address: found.address })} />)}
      </Section> : <p className="inline-note" role="status">未发现附近电脑。</p>)}
    </>}
    {error && <p id={`${formId}-error`} role="alert" className="error-note">{error}</p>}
    {!back && <>
      <button type="submit" className="pill primary" value={existing ? 'existing' : 'new'} disabled={!enabled}>{busy ? '正在连接' : existing ? '验证已有配对' : '继续'}<ArrowUpRight size={17} /></button>
      <div className="pair-options"><button type="button" className="text-action" onClick={() => update({ ...draft, naming: !naming })} aria-expanded={naming} disabled={busy}>{naming ? '收起备注' : '添加备注'}</button>
        <button type="submit" className="text-action" value={existing ? 'new' : 'existing'} disabled={!enabled}>{existing ? '开始新配对' : '已有配对'}</button></div>
    </>}
    {help && <button className="text-action" type="button" onClick={help}>添加设备遇到问题？</button>}
  </form>;
  if (!back) return form;
  // The IME can reposition the scrollport between touch release and click. Keep page actions outside it.
  return <section className="form-page" aria-labelledby="add-heading">
    <header className="form-toolbar">
      <IconButton icon={ChevronLeft} label="返回设备" onClick={back} />
      <h1 id="add-heading" tabIndex={-1}>添加设备</h1>
      <button type="submit" form={formId} className="pill primary" disabled={!enabled} aria-label={busy ? '正在核实' : '添加设备'}>{busy ? '正在核实' : '添加'}</button>
    </header>
    <div className="form-scroll">{form}</div>
  </section>;
}

function SessionSheet({ state, adding, submitting = false, addressForm, compact, reduced, close, showSaved, confirmStop, setConfirmStop, reauthorize }:
  { state: State; adding: boolean; submitting?: boolean; addressForm?: ReactNode; compact: boolean; reduced: boolean; close: () => void; showSaved: () => void; confirmStop: boolean; setConfirmStop: (v: boolean) => void; reauthorize?: () => void }) {
  const session = state.session;
  const desktop = state.platform === 'desktop';
  const needsAuthorization = desktop && !!session?.pin;
  const [selectedApp, selectApp] = useState(-1);
  const [details, setDetails] = useState(false);
  const catalog = session?.apps ?? [];
  const single = catalog.length === 1;
  const launchIndex = single ? 0 : selectedApp;
  const busy = session?.busy || false;
  const confirm = busy && (confirmStop || session?.exitRequested);
  const canShowApps = !adding && !busy && !session?.failed && !needsAuthorization && catalog.length > 0;
  const status = needsAuthorization ? '需要设备授权' : session?.title === '主机可连接' ? '配对身份已核实' : desktop ? desktopMessage(session?.title) : session?.title;
  const quittingApp = session?.exitRequested && session.exitScope !== 'viewer';
  const title = confirm ? quittingApp ? '断开并退出？' : '断开连接？' : adding ? session?.deviceSaved ? session.title : session?.pin ? '确认配对' : '添加电脑' : session?.rendered ? '会话操作' : '连接设备';
  useEffect(() => { if (!busy) setConfirmStop(false); }, [busy, setConfirmStop]);
  function inspect() { selectApp(-1); void send({ action: 'session.inspect' }); }
  function toggleDetails() { setDetails(!details); }

  return <Sheet title={title} dismiss={close} blockDismiss={submitting || (busy && !session?.rendered)} compact={compact} reduced={reduced}>
    {adding && !desktop && <div className="pair-intro">
      {!session?.deviceSaved && <ol className="pair-steps" aria-label="配对进度"><li aria-current={!session?.pin ? 'step' : undefined}><span>{session?.pin ? <Check size={12} /> : '1'}</span>设备地址</li><li aria-current={session?.pin ? 'step' : undefined}><span>2</span>PIN 配对码</li></ol>}
    </div>}
    {(submitting || busy || !adding || state.demo || session?.deviceSaved || session?.failed) && <div className={`session-status ${adding ? 'pair-status' : ''}`} data-phase={session?.failed ? 'error' : session?.deviceSaved || session?.rendered ? 'ready' : submitting || busy ? 'pending' : 'idle'} role={!submitting && session?.failed ? 'alert' : 'status'}>
      <strong>{(submitting || busy) && !session?.rendered && !confirm && <LoaderCircle className="working-icon" size={17} aria-hidden="true" />}{submitting ? '正在提交设备地址…' : adding && session?.deviceSaved ? state.devices.find(device => device.id === state.selected)?.name : status || '尚未连接'}</strong>
      {!submitting && session?.detail && (session.failed || state.demo || details || session.confirmResume || confirm) && <p>{desktop ? desktopMessage(session.detail) : session.detail}</p>}
    </div>}
    {adding && !desktop && !session?.deviceSaved && <div hidden={busy}>{addressForm}</div>}
    {adding && session?.deviceSaved && <button type="button" className="pill primary full" onClick={showSaved}>连接桌面</button>}
    {session?.pin && !desktop && !confirm && <div className="pair-code"><small>在被控电脑的「配对设备」中输入本次 PIN</small><div className="pin-digits" role="img" aria-label={`PIN 配对码 ${session.pin}`}>{[...session.pin].map((digit, index) => <span key={index} aria-hidden="true">{digit}</span>)}</div></div>}
    {needsAuthorization && !confirm && <p className="pairing-notice">请向对方索取设备 ID 与临时或永久授权码，回到远程连接页重新授权。</p>}
    {canShowApps && <Section title="应用目录">
      {single ? <div className="row with-icon"><TileIcon icon={Monitor} /><span className="row-copy">{catalog[0]}</span></div> :
        <fieldset className="options"><legend className="visually-hidden">选择要连接的应用</legend>
          {catalog.map((name, index) => <label className="row option" key={`${index}-${name}`}>
            <input type="radio" name="session-app" checked={selectedApp === index} onChange={() => selectApp(index)} />
            <span className="row-copy">{name}</span><Check size={22} className="option-check" />
          </label>)}
        </fieldset>}
    </Section>}
    <div className="session-actions">
      {desktop && reauthorize && !confirm && (needsAuthorization || session?.failed) && <button type="button" className="pill primary" disabled={session?.stopping} onClick={reauthorize}>使用设备 ID 重新连接</button>}
      {canShowApps && !(single && session?.retryable) && <button type="button" className="pill primary" disabled={launchIndex < 0}
        onClick={() => void send({ action: 'session.launch', index: launchIndex })}><ArrowUpRight size={18} />{single ? catalog[0] === 'Desktop' ? '进入桌面' : '打开应用' : '连接所选应用'}</button>}
      {!adding && !needsAuthorization && !busy && !canShowApps && !session?.retryable && !state.demo && <button type="button" className="pill primary" onClick={() => void send({ action: 'session.connect' })}>连接桌面</button>}
      {canShowApps && !confirm && <button type="button" className="text-action" onClick={toggleDetails} aria-expanded={details}>连接选项</button>}
      {details && canShowApps && <Section>
        <Row title="刷新应用" icon={RefreshCw} tone="neutral" onClick={inspect} />
        {session?.canChooseSoftware && <Toggle title="本次使用软件解码" value={session.softwareDecoder} onChange={value => void send({ action: 'session.software', value })} />}
      </Section>}
      {!adding && !needsAuthorization && session?.retryable && <button type="button" className="pill primary" onClick={() => void send({ action: 'session.retry' })}>重新连接</button>}
      {!adding && session?.softwareRetryAvailable && <button type="button" className="pill secondary" onClick={() => void send({ action: 'session.softwareRetry' })}>用软件解码重试</button>}
      {session?.confirmResume && !confirm && <>
        <button type="button" className="pill primary" onClick={() => void send({ action: 'session.resume', value: true })}>继续连接</button>
        <button type="button" className="pill secondary" onClick={() => void send({ action: 'session.resume', value: false })}>取消</button>
      </>}
      {busy && (confirm || (!session?.confirmResume && !session?.rendered)) && <button type="button" className="pill danger" disabled={session?.stopping} onClick={() => {
        if (session?.exitRequested) void send({ action: 'session.exit', value: true });
        else if (confirm) void send({ action: 'session.cancel' });
        else void send({ action: 'session.cancel' });
      }}>{session?.stopping ? '正在结束' : quittingApp ? '结束并退出' : confirm ? '确认结束' : session?.rendered ? '断开本地连接' : '取消操作'}</button>}
      {confirm && <button type="button" className="pill secondary" onClick={() => session?.exitRequested ? void send({ action: 'session.exit', value: false }) : setConfirmStop(false)}>继续使用</button>}
    </div>
  </Sheet>;
}

function Workbench({ state }: { state: State }) {
  const narrow = useSyncExternalStore(subscribeSize, () => compactQuery.matches);
  const prefersReduced = useSyncExternalStore(subscribeMotion, () => motionQuery.matches);
  const compact = state.platform === 'android' || narrow;
  const [tab, setTab] = useState<Tab>('devices');
  const [panel, setPanel] = useState<Panel | null>(null);
  const [editDevice, setEditDevice] = useState<Device | null>(null);
  const [detail, setDetail] = useState(false);
  const [search, setSearch] = useState('');
  const [draft, setDraft] = useState<Quality | null>(null);
  const [accountQualityScope,setAccountQualityScope] = useState<AccountQualityScope|null>(null);
  const [dimension, setDimension] = useState<Dimension | null>(null);
  const [confirmStop, setConfirmStop] = useState(false);
  const [failed, setFailed] = useState('');
  const [pairingRequest, setPairingRequest] = useState(0);
  const [addressDraft, setAddressDraft] = useState(emptyAddressDraft);
  const [addressError, setAddressError] = useState('');
  const [addressSubmitting, setAddressSubmitting] = useState(false);
  const addressPending = useRef(false);
  const [saving, setSaving] = useState(false);
  const [checkingQuality, setCheckingQuality] = useState(false);
  const [saveError, setSaveError] = useState('');
  const main = useRef<HTMLElement>(null);
  const listReturn = useRef<{ id: string; scrollTop: number } | null>(null);
  const focusAfterDeviceEdit = useRef(false);
  const qualityWork = useRef<'open' | 'preview' | 'save' | 'cancel' | null>(null);
  const qualityOpener = useRef<HTMLElement | null>(null);
  const selecting = useRef(false);
  const pairingFromAssist = useRef(false);
  const desktop = state.platform === 'desktop';
  const exitWindow = location.hash === '#exit-confirmation';
  const device = state.home ?? state.devices.find(row => row.id === state.selected);
  const page = state.screen === 'add' ? 'add' : state.screen === 'device' || (desktop && compact && detail && tab === 'devices' && device) ? 'device' : tab;
  const child = page === 'add' || page === 'device';
  const reduced = prefersReduced || state.reduceSystem || state.appearance.reduceMotion;
  const dark = state.appearance.theme === 'system' ? state.darkSystem : state.appearance.theme === 'dark';
  const fontScale = typeof state.fontScale === 'number' && Number.isFinite(state.fontScale)
    ? Math.max(.75, Math.min(3, state.fontScale)) : 1;

  const wasRendered = useRef(false);
  useEffect(() => {
    const live=!!state.session?.rendered;
    if (live && !wasRendered.current) setPanel(p=>p==='connect'?null:p);
    if (!live && wasRendered.current && state.session?.failed) setPanel('connect');
    if (!state.session?.recovering) wasRendered.current=live;
  }, [state.session?.rendered,state.session?.failed,state.session?.recovering]);
  useEffect(() => { if (state.session?.exitRequested) setPanel('connect'); }, [state.session?.exitRequested]);

  useLayoutEffect(() => {
    document.documentElement.dataset.platform = state.platform;
    // The CSS build expands @supports for older Safari. Keep the observed
    // standard-property gate explicit so prefix-only WebKit stays opaque.
    document.documentElement.dataset.backdrop = String(CSS.supports('backdrop-filter', 'blur(1px)'));
    document.documentElement.dataset.theme = dark ? 'dark' : 'light';
    document.documentElement.dataset.solid = String(state.appearance.solid);
    document.documentElement.dataset.contrast = String(state.appearance.contrast);
    document.documentElement.dataset.motion = reduced ? 'reduced' : 'full';
    document.documentElement.style.fontSize = `${fontScale * 100}%`;
  }, [dark, reduced, state.appearance.contrast, state.appearance.solid, fontScale, state.platform]);

  useLayoutEffect(() => {
    const scroll = main.current;
    if (!scroll) return;
    const location = page === 'devices' ? listReturn.current : null;
    const row = location ? [...scroll.querySelectorAll<HTMLButtonElement>('[data-device]')].find(button => button.dataset.device === location.id) : null;
    scroll.scrollTop = location?.scrollTop ?? 0;
    (row ?? scroll.querySelector('h1'))?.focus({ preventScroll: true });
    if (page === 'devices') listReturn.current = null;
  }, [page]);

  useLayoutEffect(() => {
    if (!panel && focusAfterDeviceEdit.current) {
      focusAfterDeviceEdit.current = false;
      main.current?.querySelector('h1')?.focus({ preventScroll: true });
    }
  }, [panel]);

  async function act(command: Command, failure = '暂时无法完成此操作。请核对当前状态后重试。') {
    if (qualityWork.current || selecting.current) return false;
    setFailed('');
    const ok = await send(command);
    if (!ok) setFailed(snapshot()?.error || failure);
    return ok;
  }

  function goTab(next: Tab) {
    if (qualityWork.current || selecting.current || next === tab) return;
    trace(next === 'settings' ? 'tab.settings' : 'tab.devices');
    listReturn.current = null; setDetail(false); setTab(next); setFailed('');
  }
  function backToDevices() {
    if (qualityWork.current || selecting.current) return;
    if (!desktop) { void send({ action: 'back.root' }); return; }
    setDetail(false); setFailed('');
  }
  async function select(id: string) {
    if (selecting.current || qualityWork.current) return;
    const scrollTop = main.current?.scrollTop ?? 0;
    const pending = act({ action: 'device.select', device: id }, '设备状态已更新，请重新选择。');
    selecting.current = true;
    if (await pending && desktop && compactQuery.matches) {
      listReturn.current = { id, scrollTop };
      setDetail(true);
    }
    selecting.current = false;
  }
  function deviceMenu(id: string) {
    if (!desktop) { void act({ action: 'device.menu', device: id }); return; }
    if (panel || qualityWork.current || selecting.current || state.session?.busy) return;
    const target = state.devices.find(row => row.id === id);
    if (!target) return;
    setFailed('');
    setEditDevice(target);
    setPanel('device');
  }
  function closeDeviceMenu(change?: 'rename' | 'remove') {
    if (change === 'remove' && child) setDetail(false);
    if (change || !snapshot()?.devices.some(row => row.id === editDevice?.id)) focusAfterDeviceEdit.current = true;
    setEditDevice(null);
    setPanel(null);
  }
  function openAdd() {
    if (qualityWork.current || selecting.current || addressPending.current) return;
    if (!desktop) { void act({ action: 'add.open' }); return; }
    setPanel(null);setPairingRequest(value=>value+1);
  }
  function addressForm(fromAssist: boolean) {
    return <AddForm demo={state.demo} busy={addressSubmitting || state.session?.busy} error={addressError} nearby={state.nearbyEnabled ? state.nearby : undefined}
      cancel={fromAssist?()=>{setAddressDraft(emptyAddressDraft);setAddressError('');}:undefined}
      desktopDraft={{ value: addressDraft, update: setAddressDraft }} submit={async (name, address, existing) => {
        if (addressPending.current || snapshot()?.session?.busy) return;
        addressPending.current = true;
        setAddressSubmitting(true);
        setAddressError('');
        if (fromAssist) {
          pairingFromAssist.current = true;
          setPanel('pair');
        }
        try {
          const ok = await send({ action: 'device.add', name, address, existing });
          if (!ok) setAddressError(snapshot()?.error || '未能提交设备地址，请重试。');
        } finally {
          addressPending.current = false;
          setAddressSubmitting(false);
        }
      }} />;
  }
  function openConnection() {
    if (qualityWork.current || selecting.current) return;
    if (!desktop) { void act({ action: 'device.primary' }); return; }
    if (state.session?.rendered) { void act({action:'session.show'}); return; }
    void send({ action: state.demo ? 'session.reset' : 'session.connect' });
    setPanel('connect');
  }
  async function openQuality(opener?: HTMLElement) {
    if (!state.quality || qualityWork.current || selecting.current) return;
    qualityOpener.current = opener ?? (document.activeElement instanceof HTMLElement ? document.activeElement : null);
    qualityWork.current = 'open';
    setFailed('');
    const ok = await send({ action: 'quality.begin' });
    const next = snapshot();
    if (ok && next?.quality && next.qualityChoices) {
      setSaveError(''); setDraft({ ...next.quality });
      setDimension(null); setPanel('quality');
    } else {
      setFailed(next?.error || '暂时无法打开画质设置。');
      if (ok) await send({ action: 'quality.cancel' });
    }
    qualityWork.current = null;
  }
  function clearQuality() {
    setAccountQualityScope(null); setDraft(null); setDimension(null); setPanel(null);
  }
  function openAccountQuality(scope:AccountQualityScope, value:Quality) {
    if (qualityWork.current || selecting.current || panel) return;
    qualityOpener.current = document.activeElement instanceof HTMLElement ? document.activeElement : null;
    setAccountQualityScope(scope); setDraft({ ...value }); setSaveError(''); setDimension(null); setPanel('quality');
  }
  async function changeQuality(next: Quality) {
    if (!draft || qualityWork.current) return;
    if (next.width !== draft.width || next.height !== draft.height) trace('quality.resolution');
    if (next.fps !== draft.fps) trace('quality.fps');
    if (next.bitrateKbps !== draft.bitrateKbps) trace('quality.bitrate');
    if (next.hostAudio !== draft.hostAudio) trace('quality.host_audio');
    setSaveError('');
    if (desktop || next.fps === draft.fps) { setDraft(next); return; }
    qualityWork.current = 'preview';
    setCheckingQuality(true);
    if (await send({ action: 'quality.preview', draft: next })) setDraft(next);
    else setSaveError(snapshot()?.error || '无法更新可用画质。请关闭后重新打开画质设置。');
    setCheckingQuality(false);
    qualityWork.current = null;
  }
  async function cancelQuality() {
    if (qualityWork.current) return;
    qualityWork.current = 'cancel';
    clearQuality();
    if (!accountQualityScope) await send({ action: 'quality.cancel' });
    qualityWork.current = null;
  }
  async function applyQuality() {
    if (!draft || qualityWork.current) return;
    qualityWork.current = 'save';
    setSaveError(''); setSaving(true);
    const settings = desktop ? { ...draft, autoBitrate: draft.autoBitrate === true, autoBitrateFloorKbps: autoBitrateFloor(draft) } : draft;
    const command:Command = accountQualityScope?.kind === 'assistance' ? {action:'account.assistQuality',draft:settings} :
      accountQualityScope?.kind === 'saved' ? {action:'account.quality',target:accountQualityScope.target,draft:settings} : {action:'quality.apply',draft:settings};
    if (await send(command)) clearQuality();
    else setSaveError(snapshot()?.error || '无法确认画质已保存。请核对可用选项，或重新打开。');
    setSaving(false);
    qualityWork.current = null;
  }
  function closeSession() {
    if (addressPending.current) return;
    if (state.session?.exitRequested) {
      void send({ action: 'session.exit', value: false }).then(ok => { if (ok) setPanel(null); });
      return;
    }
    if (state.session?.rendered) { setPanel(null); return; }
    if (state.session?.busy) return;
    if (panel === 'pair' && (!pairingFromAssist.current || state.session?.deviceSaved)) setAddressDraft(emptyAddressDraft);
    void send({ action: 'session.reset' }); setPanel(null);
  }
  function savedDevice() { setAddressDraft(emptyAddressDraft); setTab('devices'); setDetail(true); setPanel('connect'); void send({ action: 'session.connect' }); }
  function back() {
    if (qualityWork.current || selecting.current) return;
    if (panel === 'quality') { if (dimension) setDimension(null); else void cancelQuality(); }
    else if (panel === 'appearance' || panel === 'input' || panel === 'update' || panel === 'diagnostics') {
      if (state.update?.phase !== 'installing') setPanel(null);
    }
    else if (panel === 'connect' || panel === 'pair') {
      if (state.session?.rendered && !state.session.exitRequested) closeSession();
      else if (state.session?.exitRequested) void send({ action: 'session.exit', value: false });
      else if (state.session?.confirmResume) void send({ action: 'session.resume', value: false });
      else if (state.session?.busy) void send({ action: 'session.cancel' });
      else closeSession();
    } else if (child) backToDevices();
    else if (tab !== 'devices') goTab('devices');
    else if (!desktop) void send({ action: 'back.root' });
  }
  useLayoutEffect(() => {
    window.farloomBack = back;
    const escape = (e: KeyboardEvent) => {
      if (e.key === 'Escape' && !document.querySelector('dialog[open]') && !desktop && (state.session?.busy || (!panel && (child || tab !== 'devices')))) { e.preventDefault(); back(); }
    };
    document.addEventListener('keydown', escape);
    return () => { window.farloomBack = undefined; document.removeEventListener('keydown', escape); };
  });

  if (exitWindow) return <>{state.localHost?.confirmExit
    ? <HostSheet host={state.localHost} close={() => {}} reduced={reduced} desktop={desktop} />
    : <SessionSheet state={state} adding={false} close={() => { void send({action:'session.exit',value:false}); }} showSaved={() => {}}
        confirmStop={false} setConfirmStop={setConfirmStop} compact={false} reduced={reduced} />}</>;

  const tools = <>
    {!desktop && <IconButton icon={History} label="连接历史" onClick={() => void act({ action: 'history' })} />}
    {desktop && <IconButton icon={RefreshCw} label="刷新设备库" disabled={!!state.session?.busy} onClick={() => void act({ action: 'devices.refresh' })} />}
    {state.devices.length > 0 && <IconButton icon={Plus} label="添加设备" className="add-button" disabled={!!state.session?.busy} onClick={openAdd} />}
  </>;
  const query = search.trim().toLocaleLowerCase();
  const filtered = query ? state.devices.filter(row => `${row.name} ${row.address ?? ''}`.toLocaleLowerCase().includes(query)) : state.devices;
  const list = <Page id="devices-heading" title={desktop?'设备库':'设备'} tools={tools}>
    {desktop && state.devices.length > 0 && <label className="device-search"><Search size={16} /><input type="search" aria-label="搜索设备" placeholder="搜索设备" value={search} onChange={e => setSearch(e.target.value)} /></label>}
    {state.devices.length ? <DeviceRows devices={filtered} selected={compact ? undefined : state.selected} choose={select}
      menu={deviceMenu} locked={state.session?.busy} /> : <EmptyDevices add={openAdd} />}
    {state.devices.length > 0 && query && !filtered.length && <p className="inline-note" role="status">没有匹配的设备</p>}
  </Page>;
  const devicePage = device && <DevicePage state={state} device={device} back={child ? backToDevices : undefined}
    connect={openConnection} quality={() => void openQuality()} act={command => { if (desktop && command.action === 'session.inspect') setPanel('connect'); void act(command); }} tools={!desktop
      ? <IconButton icon={CircleHelp} label="帮助" onClick={() => void act({ action: 'help' })} />
      : <IconButton icon={Ellipsis} label="管理当前设备" disabled={state.session?.busy} onClick={() => deviceMenu(device.id)} />} />;
  function openUpdate() {
    if (qualityWork.current || selecting.current) return;
    if (!desktop) { void act({ action: 'update.open' }); return; }
    if (!state.update) return;
    setPanel('update');
    if (['idle', 'error', 'cancelled', 'unpublished', 'current'].includes(state.update.phase)) {
      void send({ action: 'update.check' });
    }
  }
  const settingsPage = <SettingPage state={state} quality={() => void openQuality()} host={() => setPanel('host')}
            diagnostics={()=>setPanel('diagnostics')}
            update={openUpdate}
            appearance={() => { if (!qualityWork.current) { trace('appearance.open'); setPanel('appearance'); } }}
            input={() => { if (!qualityWork.current) { trace('input.open'); setPanel('input'); } }} act={act} />;
  const forSaved = async (d:Device, next:()=>void) => {
    if (state.session?.rendered) { void send({action:'session.show'}); return; }
    if (state.session?.busy) { setPanel('connect'); return; }
    if (await act({action:'device.select',device:d.id})) next();
  };
  return <MotionConfig reducedMotion={reduced ? 'always' : 'user'}>
    {desktop ? <DesktopDesk state={state} reduced={reduced} locked={!!panel} settings={settingsPage} alert={panel?'':failed||state.error||''}
      pairingRequest={pairingRequest} openUpdate={openUpdate}
      connect={d=>void forSaved(d,openConnection)} manage={d=>deviceMenu(d.id)}
      quality={(d,opener)=>void forSaved(d,()=>void openQuality(opener))} apps={d=>void forSaved(d,()=>{setPanel('connect');void send({action:'session.inspect'});})}
      accountQuality={target=>openAccountQuality({kind:'saved',target},state.account?.profiles[target]??defaultAccountQuality)}
      assistanceQuality={value=>openAccountQuality({kind:'assistance'},value)}
      hostPage={()=>{void act({action:'host.clients'}).then(ok=>{if(ok)setPanel('host');});}}/> :
    <div className={`app ${compact ? 'compact' : 'regular'} ${child ? 'child' : ''}`} data-platform={state.platform}>
      <div className="mobile-body">
      <main ref={main} className={`content-scroll ${!panel && (failed || state.error) ? 'has-error' : ''}`}>
        {page === 'add' ? <AddForm back={backToDevices} busy={state.add?.busy} disabled={state.add?.disabled} error={state.add?.error || failed || state.error}
          submit={(name, address, existing) => void act({ action: 'device.add', name, address, existing })} help={() => void act({ action: 'help' })} /> : child ? devicePage : tab === 'devices' ? list : settingsPage}
        {page !== 'add' && (failed || (!panel && state.error)) && <p className="error-note main-error" role="alert">{failed || state.error}</p>}
      </main>
      {compact && !desktop && !child && <MobileNavigation tab={tab} choose={goTab} reduced={reduced} />}
      </div>
      {state.demo && <div className="demo-label">离线演示</div>}
    </div>}
    {(panel === 'host' || state.localHost?.confirmExit) && !(state.exitInWindow && state.localHost?.confirmExit) && state.localHost?.available && <HostSheet host={state.localHost} close={() => setPanel(null)} reduced={reduced} desktop={desktop} />}
    {!state.localHost?.confirmExit && <>
    {panel === 'device' && editDevice && <DeviceSheet device={editDevice} close={closeDeviceMenu} compact={compact && !desktop} reduced={reduced} />}
    {panel === 'update' && state.update && <UpdateSheet state={state} close={() => setPanel(null)} compact={compact && !desktop} reduced={reduced} />}
    {panel === 'diagnostics' && state.diagnostics && <DiagnosticsSheet state={state} close={()=>setPanel(null)} reduced={reduced} />}
    {panel === 'quality' && draft && <QualitySheet state={accountQualityScope?{...state,qualityChoices:state.account?.choices}:state} draft={draft} setDraft={next => void changeQuality(next)} dimension={dimension}
      setDimension={page => {
        if (qualityWork.current) return;
        trace(page ? `quality.${page}` : 'quality.dimension_back');
        setDimension(page);
      }} cancel={() => void cancelQuality()}
      apply={() => void applyQuality()} saving={saving} checking={checkingQuality} failure={saveError} compact={compact && !desktop} reduced={reduced} returnFocus={qualityOpener.current} />}
    {panel === 'appearance' && <AppearanceSheet prefs={state.appearance} close={() => { trace('appearance.close'); setPanel(null); }} compact={compact && !desktop} reduced={reduced} />}
    {panel === 'input' && state.trackpad !== undefined && <InputSheet trackpad={state.trackpad}
      change={async value => { if (await act({ action: 'input.set', value })) setPanel(panel => panel === 'input' ? null : panel); }}
      close={() => { trace('input.close'); setPanel(null); }} compact={compact && !desktop} reduced={reduced} />}
    {(panel === 'pair' || panel === 'connect') && !(state.exitInWindow && state.session?.exitRequested) && <SessionSheet state={state} adding={!desktop && panel === 'pair'} submitting={addressSubmitting} addressForm={!desktop && panel === 'pair' ? addressForm(false) : undefined} close={closeSession}
      reauthorize={desktop?()=>{void send({action:'session.cancel'}).then(ok=>{if(ok){setPanel(null);setPairingRequest(value=>value+1);}});}:undefined}
      showSaved={savedDevice} confirmStop={confirmStop} setConfirmStop={setConfirmStop} compact={compact && !desktop} reduced={reduced} />}
    </>}
  </MotionConfig>;
}

function App() {
  const state = useSyncExternalStore(subscribe, snapshot);
  const [failed, setFailed] = useState(false);
  useEffect(() => { void send({ action: 'ready' }).then(ok => setFailed(!ok)); }, []);
  return state ? <Workbench state={state} /> : <main className="boot" role="status"><Layers size={35} /><strong>远岚</strong>
    {failed && <><span>未能加载工作台</span><button type="button" className="pill secondary" onClick={() => location.reload()}>重新加载</button></>}</main>;
}

createRoot(document.getElementById('root')!).render(location.hash === '#remote' ? <RemoteTabs/> : <App />);
