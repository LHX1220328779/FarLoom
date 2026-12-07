import { useCallback, useEffect, useLayoutEffect, useRef, useState } from 'react';
import { invoke } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
import { Activity, Check, ChevronDown, ChevronLeft, ChevronRight, ClipboardPaste, Laptop, LoaderCircle, LogOut, Maximize2, Minimize2, Monitor, PanelsTopLeft, RefreshCw, ShieldCheck, SlidersHorizontal, Volume2, Wrench, X } from 'lucide-react';
import type { Appearance, Quality, RemoteDisplay, Session, SessionTuning } from './host';
import { autoBitrateFloor, formatBitrate, resolutionName } from './host';
import { FileTransfer, type FileTransferState } from './FileTransfer';

const clipboardMessages = {
  sending: '正在发送剪贴板文字…',
  queued: '文字已加入发送队列',
  empty: '本机剪贴板没有文字',
  invalid: '剪贴板文字过长或格式不受支持',
  unavailable: '无法发送剪贴板文字',
};

type View = { displays: Session['displays']; tuning: SessionTuning; quality: Quality; rendered: boolean;
  qualityChanging?: boolean; qualityError?: string; busy: boolean; device: string;
  appearance: Appearance; dark: boolean; reduceSystem: boolean;
  clipboardStatus?: keyof typeof clipboardMessages; files?: FileTransferState };
type Panel = 'screens' | 'center' | 'disconnect' | null;
type Group = 'quality' | 'sound' | 'stats' | 'safety' | 'tools' | 'screens' | null;
type Resolution = Pick<Quality, 'width' | 'height'>;
type VideoFormat = Resolution & Pick<Quality, 'fps'>;
type OverlayRect = { x: number; y: number; width: number; height: number };
type SessionViewport = { width: number; height: number; revision: number };
type ViewerOptions = { display?: string; value?: number; quality?: VideoFormat; overlays?: OverlayRect[] };
const command = <T,>(action: string, args: ViewerOptions = {}) => invoke<T>('viewer', { action, ...args });
const resolutions: Resolution[] = [
  { width: 1280, height: 720 }, { width: 1920, height: 1080 },
  { width: 2560, height: 1440 }, { width: 3840, height: 2160 },
];
const frameRates = [30, 60, 90, 120];
const resolutionKey = ({ width, height }: Resolution) => `${width}x${height}`;
const validFormat = (quality?: VideoFormat): quality is VideoFormat =>
  !!quality && [quality.width, quality.height, quality.fps].every(value => Number.isSafeInteger(value) && value > 0);
const screenName = (s: RemoteDisplay) => s.name || `屏幕 ${s.index + 1}`;
const number = (n?: number, places = 0) => typeof n === 'number' ? n.toFixed(places) : '—';

function focusChrome(element: HTMLElement | null | undefined) {
  if (!element) return;
  // The native surface grows after the layout IPC. Focusing an off-viewport
  // menu first must not scroll the toolbar out of the smaller WebView.
  element.focus({ preventScroll: true });
  for (let parent = element.parentElement; parent; parent = parent.parentElement) {
    if (!parent.matches('.chrome-menu,.chrome-submenu,.screen-inventory')) continue;
    const item = element.getBoundingClientRect();
    const box = parent.getBoundingClientRect();
    const top = box.top + parent.clientTop;
    const bottom = top + parent.clientHeight;
    if (item.top < top) parent.scrollTop -= top - item.top;
    else if (item.bottom > bottom) parent.scrollTop += item.bottom - bottom;
  }
}

export function RemoteTabs() {
  const [view, setView] = useState<View | null>(null);
  const [panel, setPanel] = useState<Panel>(null);
  const [group, setGroup] = useState<Group>(null);
  const [hidden, setHidden] = useState<string[]>([]);
  const [focusedTab, setFocusedTab] = useState<string | null>(null);
  const [failure, setFailure] = useState('');
  const [clipboardRequested, setClipboardRequested] = useState(false);
  const [sendingClipboard, setSendingClipboard] = useState(false);
  const [full, setFull] = useState(false);
  const [closing, setClosing] = useState(false);
  const [videoDraft, setVideoDraft] = useState<VideoFormat | null>(null);
  const [submittingQuality, setSubmittingQuality] = useState(false);
  const closingTab = useRef<{id:string; target:string} | null>(null);
  const tabs = useRef<HTMLDivElement>(null);
  const bar = useRef<HTMLElement>(null);
  const measureChrome = useRef<(() => void) | null>(null);
  const sessionViewport = useRef<SessionViewport | null>(null);
  const opener = useRef<HTMLElement | null>(null);
  const stopButton = useRef<HTMLButtonElement>(null);
  const screens = useRef<HTMLElement>(null);
  const menu = useRef<HTMLElement>(null);
  const submenu = useRef<HTMLElement>(null);
  const active = view?.displays?.outputs.find(s => s.current);
  const outputs = view?.displays?.outputs ?? [];
  const shown = outputs.filter(s => s.current || !hidden.includes(s.id));
  const tabStop = shown.some(screen => screen.id === focusedTab) ? focusedTab : active?.id ?? shown[0]?.id;
  const tuning = view?.tuning;
  const liveFormat = validFormat(view?.quality) ? view.quality : null;
  const videoFormat = videoDraft ?? liveFormat;
  const changingQuality = !!view?.qualityChanging || submittingQuality;
  const busy = !!tuning?.pending || changingQuality;
  const clipboardStatus = sendingClipboard ? 'sending' : view?.clipboardStatus;
  const changedFormat = videoFormat && liveFormat &&
    (resolutionKey(videoFormat) !== resolutionKey(liveFormat) || videoFormat.fps !== liveFormat.fps);
  const run = useCallback((action: string, args: {display?: string;value?: number} = {}) => {
    setFailure('');
    return command(action,args).catch(() => { setFailure('操作未完成，请重试'); });
  }, []);
  async function applyVideoFormat(format: VideoFormat) {
    if (busy || !view?.rendered || !changedFormat) return;
    setFailure('');
    setSubmittingQuality(true);
    try {
      const { width, height, fps } = format;
      await command('quality', { quality: { width, height, fps } });
    } catch {
      setFailure('画质未能应用，请重试');
    } finally {
      setSubmittingQuality(false);
    }
  }
  async function pasteClipboard() {
    setClipboardRequested(true);
    setSendingClipboard(true);
    setFailure('');
    try {
      await command('clipboard_paste');
    } catch {
      setClipboardRequested(false);
      setFailure(clipboardMessages.unavailable);
    } finally {
      setSendingClipboard(false);
    }
  }
  function show(next: Panel, setting?: Group) {
    if (next && (next !== panel || (setting && setting !== group))) {
      const focused = document.activeElement as HTMLElement;
      if (!focused.closest('[data-session-overlay]')) opener.current = focused;
      if (next === 'center') setGroup(setting ?? null);
      setPanel(next);
    } else {
      setPanel(null);
      requestAnimationFrame(() => {
        const target = opener.current;
        if (target && bar.current?.contains(target) && target.getClientRects().length) focusChrome(target);
        else focusChrome(bar.current?.querySelector<HTMLButtonElement>('.center-trigger'));
      });
    }
  }
  function backToMenu() {
    const previous = group;
    setGroup(null);
    requestAnimationFrame(() => {
      focusChrome(menu.current?.querySelector<HTMLButtonElement>(`[data-menu-group="${previous}"]`) ??
        menu.current?.querySelector<HTMLButtonElement>('[role="menuitem"]:not(:disabled)'));
    });
  }
  function focusSubmenu() {
    const selectedScreen = group === 'screens'
      ? screens.current?.querySelector<HTMLButtonElement>('button[aria-pressed="true"]:not(:disabled)') : null;
    focusChrome(selectedScreen ?? submenu.current?.querySelector<HTMLElement>('button:not(:disabled),select:not(:disabled),input:not(:disabled)'));
  }
  function openGroup(next: Exclude<Group, null>) {
    if (next === group) focusSubmenu();
    else setGroup(next);
  }
  useEffect(() => {
    let mounted = true;
    document.documentElement.dataset.session = 'remote';
    const viewport = (size: SessionViewport | null) => {
      if (!mounted || !size || ![size.width, size.height, size.revision].every(Number.isSafeInteger) ||
        size.width < 1 || size.height < 44 || size.revision < 1 ||
        size.revision < (sessionViewport.current?.revision ?? 0)) return;
      sessionViewport.current = size;
      document.documentElement.style.setProperty('--session-window-height', `${size.height}px`);
      measureChrome.current?.();
    };
    const events = Promise.all([
      listen<View>('displays', ({payload}) => { if (mounted) setView(payload); }),
      listen('focus-tabs', () => tabs.current?.querySelector<HTMLButtonElement>('[aria-selected="true"]')?.focus()),
      listen('request-disconnect', () => { if (mounted) { setPanel('disconnect'); } }),
      // Native video already owns focus; closing chrome must not steal it back.
      listen('dismiss-overlays', () => { if (mounted) { setPanel(null); setClipboardRequested(false); } }),
      listen<boolean>('viewer-fullscreen', ({payload}) => setFull(payload)),
      listen<SessionViewport>('viewer-viewport', ({payload}) => viewport(payload)),
    ]);
    // The native window may have allocated before the event subscription. Its
    // revision also prevents a delayed initial reply replacing a newer resize.
    void events.then(() => command<SessionViewport | null>('viewport')).then(viewport).catch(() => {});
    void events.then(() => command<View>('snapshot')).then(v => { if (mounted && v) setView(v); })
      .catch(() => { if (mounted) setFailure('屏幕列表不可用'); });
    return () => {
      mounted = false;
      delete document.documentElement.dataset.session;
      document.documentElement.style.removeProperty('--session-window-height');
      void events.then(list => list.forEach(stop => stop()));
    };
  }, []);
  useEffect(() => {
    if (view?.rendered || view?.qualityChanging || submittingQuality) return;
    setPanel(null); setHidden([]); setFocusedTab(null); setGroup(null); setFailure('');
    setClosing(false); setClipboardRequested(false); closingTab.current = null;
  }, [view?.rendered,view?.qualityChanging,submittingQuality]);
  useEffect(() => { setVideoDraft(null); }, [liveFormat?.width,liveFormat?.height,liveFormat?.fps]);
  useEffect(() => {
    if (panel !== 'center' && !changingQuality) setVideoDraft(null);
  }, [panel,changingQuality]);
  useEffect(() => {
    if (!view?.appearance) return;
    const d = document.documentElement.dataset;
    d.platform = 'desktop'; d.theme = view.appearance.theme === 'system' ? view.dark ? 'dark' : 'light' : view.appearance.theme;
    d.solid = String(view.appearance.solid); d.contrast = String(view.appearance.contrast);
    d.motion = view.reduceSystem || view.appearance.reduceMotion ? 'reduced' : 'full';
  }, [view?.appearance, view?.dark, view?.reduceSystem]);
  useLayoutEffect(() => {
    const node = bar.current;
    if (!node) return;
    let mounted = true;
    let inFlight = false;
    let desired = '';
    let applied = '';
    async function flush() {
      if (!mounted || inFlight || applied === desired) return;
      const layout = desired;
      inFlight = true;
      try {
        await command('layout', JSON.parse(layout));
        applied = layout;
      } catch {
        applied = '';
      } finally {
        inFlight = false;
        if (layout !== desired) void flush();
      }
    }
    const size = () => {
      const origin = node.getBoundingClientRect();
      const child = submenu.current;
      if (child && !window.matchMedia('(max-width:520px)').matches) {
        const trigger = menu.current?.querySelector<HTMLElement>('[aria-expanded="true"]');
        const parentTop = child.parentElement!.getBoundingClientRect().top;
        const preferred = (trigger?.getBoundingClientRect().top ?? parentTop) - parentTop;
        const availableHeight = sessionViewport.current?.height ?? window.innerHeight;
        const bottomLimit = availableHeight - parentTop - child.getBoundingClientRect().height - 8;
        child.style.top = `${Math.max(0, Math.min(preferred, bottomLimit))}px`;
      } else if (child) child.style.removeProperty('top');
      const overlays = [...node.querySelectorAll<HTMLElement>('[data-session-overlay]')].flatMap(element => {
        const rect = element.getBoundingClientRect();
        if (!rect.width || !rect.height) return [];
        const x = Math.max(0, Math.floor(rect.left - origin.left) - 6);
        const y = Math.max(0, Math.floor(rect.top - origin.top) - 6);
        return [{ x, y, width: Math.max(0, Math.min(Math.ceil(rect.right - origin.left) + 6, Math.ceil(origin.width)) - x),
          height: Math.ceil(rect.bottom - origin.top) + 6 - y }];
      });
      desired = JSON.stringify({ value: Math.ceil(origin.height), overlays });
      void flush();
    };
    measureChrome.current = size;
    const observer = new ResizeObserver(size); observer.observe(node); size();
    window.addEventListener('resize', size);
    node.addEventListener('scroll', size, true);
    return () => {
      mounted = false; observer.disconnect(); measureChrome.current = null;
      window.removeEventListener('resize', size); node.removeEventListener('scroll', size, true);
    };
  }, []);
  useLayoutEffect(() => {
    const observer = new ResizeObserver(() => measureChrome.current?.());
    bar.current?.querySelectorAll<HTMLElement>('[data-session-overlay]').forEach(node => observer.observe(node));
    measureChrome.current?.();
    return () => observer.disconnect();
  });
  useEffect(() => {
    if (panel === 'disconnect') focusChrome(stopButton.current);
    if (panel === 'center') {
      if (group) focusSubmenu();
      else focusChrome(menu.current?.querySelector<HTMLButtonElement>('[role="menuitem"]:not(:disabled)'));
    }
    if (panel === 'screens') focusChrome(screens.current?.querySelector<HTMLButtonElement>('button[aria-pressed="true"]:not(:disabled)'));
  }, [panel,group]);
  useEffect(() => {
    if (panel === 'center' && view?.rendered && !view?.qualityChanging) void run('read_tuning');
  }, [panel,view?.rendered,view?.qualityChanging,run]);
  useEffect(() => {
    if (panel !== 'center' || group !== 'stats' || !view?.rendered) return;
    void run('metrics',{value:1});
    return () => { void command('metrics',{value:0}).catch(() => {}); };
  }, [panel,group,view?.rendered,run]);
  useLayoutEffect(() => {
    tabs.current?.querySelector('[aria-selected="true"]')?.scrollIntoView({block:'nearest',inline:'nearest'});
    const pending = closingTab.current;
    if (pending && active?.id === pending.target) {
      setHidden(h => h.includes(pending.id) ? h : [...h,pending.id]); closingTab.current = null;
      tabs.current?.querySelector<HTMLButtonElement>('[aria-selected="true"]')?.focus({preventScroll:true});
    } else if (pending && view?.displays?.error) closingTab.current = null;
  }, [active?.id,view?.displays?.error]);
  async function select(s: RemoteDisplay) {
    if (view?.displays?.busy || changingQuality) return;
    setHidden(h => h.filter(id => id !== s.id));
    if (s.current) return;
    setFailure('');
    try {
      await command('switch', { display: s.id });
    } catch {
      if (closingTab.current?.target === s.id) closingTab.current = null;
      setFailure('未能切换屏幕，请重试');
    }
  }
  function hide(s: RemoteDisplay) {
    if (shown.length < 2 || view?.displays?.busy || changingQuality) return;
    if (!s.current) { setHidden(h => [...h,s.id]); tabs.current?.querySelector<HTMLButtonElement>('[aria-selected="true"]')?.focus({preventScroll:true}); return; }
    const index = shown.findIndex(item => item.id === s.id);
    const next = shown[index+1] ?? shown[index-1];
    if (next) { closingTab.current = {id:s.id,target:next.id}; void select(next); }
  }
  const ceiling = view?.quality?.bitrateKbps ?? 0;
  const percent = tuning?.values.percent;
  const encoderKbps = tuning?.values.encoderKbps;
  const automatic = tuning?.values.autoBitrate;
  const adjustable = ceiling > 0 && typeof percent === 'number' && Number.isInteger(percent) && percent >= 1 && percent <= 100;
  const confirmedTarget = typeof encoderKbps === 'number' && Number.isSafeInteger(encoderKbps) && encoderKbps > 0
    ? `${encoderKbps / 1000} Mbps` : '';
  const rates = new Map<number, number>();
  if (adjustable) {
    for (const kbps of [4000,6000,10000,15000,20000,30000,40000,60000,80000,ceiling]) {
      if (kbps <= ceiling) rates.set(Math.max(1,Math.round(100*kbps/ceiling)), kbps);
    }
    if (!rates.has(percent)) rates.set(percent, Math.round(ceiling*percent/100));
  }
  const ratePending = tuning?.pending === 'set_rate' ? '正在确认码率…' :
    tuning?.pending === 'auto_rate_on' || tuning?.pending === 'auto_rate_off' ? '正在确认自动码率…' : '';
  const error = failure || view?.displays?.error || (panel === 'center' &&
    ((group === 'quality' && view?.qualityError) || tuning?.error));
  const qualityPresets = liveFormat && !resolutions.some(option => resolutionKey(option) === resolutionKey(liveFormat))
    ? [...resolutions, liveFormat] : resolutions;
  const fpsPresets = liveFormat && !frameRates.includes(liveFormat.fps) ? [...frameRates, liveFormat.fps] : frameRates;
  const groupNames = { quality: '画质', sound: '声音', stats: '连接状态', safety: '安全', tools: '工具', screens: '屏幕' };
  const screenInventory = <>
    <div className="chrome-heading"><strong><PanelsTopLeft size={15}/>屏幕</strong><button className="mini-action" disabled={view?.displays?.busy} onClick={()=>void run('refresh')}><RefreshCw size={14}/>刷新屏幕</button></div>
    <div className="screen-inventory">{outputs.map(s=><button key={s.id} aria-pressed={s.current} disabled={view?.displays?.busy || changingQuality} onClick={()=>{void select(s);show(null);}}>
      <Monitor size={15}/><span>{screenName(s)} <small>{s.width} × {s.height}</small></span>{s.current?<Check size={14}/>:hidden.includes(s.id)?<small>已收起</small>:null}</button>)}</div>
  </>;
  return <main ref={bar} className="session-chrome" aria-label="远程桌面" onKeyDown={event => {
    if (event.key === 'Escape' && panel) {
      event.preventDefault(); event.stopPropagation();
      if (panel === 'center' && group) backToMenu();
      else show(null);
    }
    if (event.key === 'Tab' && panel === 'disconnect') {
      const buttons = [...bar.current!.querySelectorAll<HTMLButtonElement>('.disconnect-panel button:not(:disabled)')];
      const index = buttons.indexOf(document.activeElement as HTMLButtonElement);
      event.preventDefault(); focusChrome(buttons[(index + (event.shiftKey ? -1 : 1) + buttons.length) % buttons.length]);
    }
  }}>
    <div className="browser-strip">
      <div className="session-device" title={view?.device || '远程电脑'}><Monitor size={15}/><span>{view?.device || '远程电脑'}</span></div>
      <div ref={tabs} className="browser-tabs" role="tablist" aria-label="远程屏幕" onBlur={event => {
        if (!event.currentTarget.contains(event.relatedTarget)) setFocusedTab(null);
      }} onKeyDown={e => {
        const buttons = [...tabs.current!.querySelectorAll<HTMLButtonElement>('button[role=tab]')];
        const i = buttons.indexOf(e.target as HTMLButtonElement);
        if (i<0 || !buttons.length) return;
        if (e.ctrlKey && e.key==='Tab') {
          e.preventDefault();
          const j=(i+(e.shiftKey?-1:1)+buttons.length)%buttons.length;
          if (shown[j]) { buttons[j]?.focus(); void select(shown[j]); }
          return;
        }
        if (e.key === 'Delete' && shown[i]) { e.preventDefault(); hide(shown[i]); return; }
        const j = e.key==='Home'?0:e.key==='End'?buttons.length-1:e.key==='ArrowLeft'?(i+buttons.length-1)%buttons.length:e.key==='ArrowRight'?(i+1)%buttons.length:-1;
        if (j>=0) { e.preventDefault(); buttons[j]?.focus(); }
      }}>
        {shown.map(s => <div key={s.id} role="presentation" className={`browser-tab ${s.current?'selected':''}`}>
          <button type="button" role="tab" aria-selected={s.current} tabIndex={s.id === tabStop ? 0 : -1}
            aria-busy={view?.displays?.target===s.id} aria-disabled={!!view?.displays?.busy || changingQuality}
            title={`${screenName(s)} · ${s.width} × ${s.height}`} onClick={() => void select(s)} onFocus={() => setFocusedTab(s.id)}
            onAuxClick={e=>{if(e.button===1){e.preventDefault(); hide(s);}}}>
            {view?.displays?.target===s.id?<LoaderCircle className="working-icon" size={15}/>:<Monitor size={15}/>}
            <span>{screenName(s)}</span></button>
          {shown.length>1 && <button className="tab-close" title={`收起 ${screenName(s)}`} aria-label={`收起 ${screenName(s)}`} disabled={view?.displays?.busy || changingQuality} onClick={()=>hide(s)}><X size={13}/></button>}
        </div>)}
        {!shown.length && <span className="tab-placeholder"><Monitor size={15}/>{view?.device || '远程桌面'}</span>}
      </div>
      <button className="chrome-tool screen-list" aria-label="屏幕列表" title="屏幕列表" aria-expanded={panel==='screens'}
        aria-controls="session-screens" disabled={!view?.rendered || changingQuality} onClick={()=>show('screens')}>
        <ChevronDown size={16}/>
      </button>
      <button className="chrome-tool session-connection" title="查看连接状态" aria-label="查看连接状态" aria-expanded={panel==='center' && group==='stats'}
        aria-controls="session-control-center" disabled={!view?.rendered || changingQuality} onClick={()=>show('center','stats')}><Activity size={15}/></button>
      <div className="session-buttons">
        <button className="chrome-tool center-trigger" title="控制中心" aria-label="控制中心" aria-haspopup="menu" aria-expanded={panel==='center'} aria-controls="session-control-center" onClick={()=>show('center')}><SlidersHorizontal size={16}/><span>控制中心</span></button>
      </div>
    </div>
    {clipboardRequested && clipboardStatus && clipboardMessages[clipboardStatus] &&
      <div className="chrome-clipboard" data-session-overlay>
        <span role="status">{clipboardMessages[clipboardStatus]}</span>
        <button type="button" className="chrome-tool" aria-label="关闭剪贴板提示" onClick={() => setClipboardRequested(false)}><X size={14}/></button>
      </div>}
    {panel==='screens' && <section ref={screens} id="session-screens" className="chrome-panel screen-panel" aria-label="屏幕列表" data-session-overlay>
      {screenInventory}
    </section>}
    {panel==='center' && <section id="session-control-center" className={`center-panel ${group ? 'has-submenu' : ''}`} aria-label="会话控制中心">
      <nav ref={menu} className="chrome-menu" role="menu" aria-label="控制中心菜单" data-session-overlay onKeyDown={event => {
        const items = [...event.currentTarget.querySelectorAll<HTMLButtonElement>('[role="menuitem"]:not(:disabled)')];
        const index = items.indexOf(event.target as HTMLButtonElement);
        if (index < 0) return;
        const nextGroup = items[index]?.dataset.menuGroup;
        if (event.key === 'ArrowRight' && nextGroup) {
          event.preventDefault(); openGroup(nextGroup as Exclude<Group, null>); return;
        }
        const next = event.key === 'ArrowDown' ? (index + 1) % items.length : event.key === 'ArrowUp' ? (index + items.length - 1) % items.length : event.key === 'Home' ? 0 : event.key === 'End' ? items.length - 1 : -1;
        if (next >= 0) { event.preventDefault(); focusChrome(items[next]); }
      }}>
        <button className="menu-dismiss" aria-label="关闭控制中心" title="关闭控制中心" onClick={()=>show(null)}><X size={14}/></button>
        <button role="menuitem" className="menu-screen" data-menu-group="screens" aria-controls="session-submenu-screens" aria-expanded={group==='screens'} disabled={!view?.rendered || changingQuality} onClick={()=>openGroup('screens')}><Monitor size={15}/><span>{active ? screenName(active) : '屏幕'}</span><ChevronRight size={14}/></button>
        <button role="menuitem" disabled={outputs.length<2 || view?.displays?.busy || changingQuality} onClick={()=>{
          const next=outputs[(outputs.findIndex(screen=>screen.current)+1)%outputs.length];
          if(next){void select(next);show(null);}
        }}><PanelsTopLeft size={15}/><span>切换下一个屏幕</span></button>
        <div className="menu-separator" role="separator"/>
        {([{id:'quality',name:'画质',Icon:SlidersHorizontal},{id:'sound',name:'声音',Icon:Volume2},
          {id:'safety',name:'安全',Icon:ShieldCheck},{id:'tools',name:'工具',Icon:Wrench}] as const)
          .map(({id,name,Icon})=><button key={id} role="menuitem" data-menu-group={id} aria-expanded={group===id} aria-controls={`session-submenu-${id}`} onClick={()=>openGroup(id)}><Icon size={15}/><span>{name}</span><ChevronRight size={14}/></button>)}
        <div className="menu-separator" role="separator"/>
        <button role="menuitem" aria-label="切换全屏" onClick={()=>void command<boolean>('fullscreen').then(value=>{setFull(value);show(null);}).catch(()=>setFailure('无法切换全屏'))}>
          {full ? <Minimize2 size={15}/> : <Maximize2 size={15}/>}<span>{full?'退出全屏幕':'进入全屏幕'}</span></button>
        <button role="menuitem" className="exit-tool" aria-label="断开远控" onClick={()=>show('disconnect')}><LogOut size={15}/><span>退出远控</span></button>
      </nav>
      {group && <section ref={submenu} id={`session-submenu-${group}`} aria-label={groupNames[group]} className={`chrome-panel chrome-submenu ${group==='quality'?'quality-panel':''}`} data-session-overlay onKeyDown={event => {
        if (event.key === 'ArrowLeft' && !(event.target as HTMLElement).matches('input,select,textarea')) {
          event.preventDefault(); backToMenu();
        }
      }}>
      <div className="chrome-heading"><strong>{groupNames[group]}</strong><button className="chrome-tool" aria-label="返回控制中心菜单" onClick={backToMenu}><ChevronLeft size={15}/></button></div>
      {group==='quality' && <div className="chrome-quality-groups"><div className="chrome-setting chrome-bitrate"><div><strong>会话码率</strong>
        <small>{view?.quality && `${resolutionName(view.quality)} · ${view.quality.fps} fps · 连接上限 ${formatBitrate(ceiling)}`}
          {automatic === true && view?.quality && ceiling > 0 && ` · 自动下限 ${formatBitrate(autoBitrateFloor(view.quality))}`}</small></div>
        {adjustable?<select aria-label="会话码率档位" disabled={busy || automatic === true} value={percent} onChange={e=>void run('set_rate',{value:Number(e.target.value)})}>
          {[...rates].sort(([a],[b])=>a-b).map(([option,kbps])=><option key={option} value={option}>{kbps / 1000} Mbps 档</option>)}</select>:
          <span>{busy?'正在读取…':automatic===false?'码率档位未确认':tuning?.read?'此主机不支持实时调整':tuning?.error?'读取未完成':'尚未读取'}</span>}
        {typeof automatic === 'boolean' ? <label className="chrome-auto-rate"><span>自动码率</span>
          <input className="switch" type="checkbox" role="switch" checked={automatic} disabled={busy}
            onChange={event=>void run(event.target.checked?'auto_rate_on':'auto_rate_off')} />
        </label> : tuning?.read && <small className="chrome-auto-rate">
          {view?.quality?.autoBitrate ? '已偏好自动码率，本次连接不支持' : '本次连接不支持自动码率'}
        </small>}
        <p className="chrome-rate-status" role="status">
          {confirmedTarget && <span>主机编码目标 {confirmedTarget}</span>}
          {ratePending && <span>{confirmedTarget ? ' · ' : ''}{ratePending}</span>}
        </p>
      </div>
      {videoFormat && <div className="chrome-setting chrome-video-format">
        <label><span>分辨率</span>
          <select disabled={busy || !view?.rendered} value={resolutionKey(videoFormat)} onChange={event => {
            const selected = qualityPresets.find(option => resolutionKey(option) === event.target.value);
            if (selected) setVideoDraft({ width: selected.width, height: selected.height, fps: videoFormat.fps });
          }}>
            {qualityPresets.map(option => <option key={resolutionKey(option)} value={resolutionKey(option)}>
              {resolutionName(option)}</option>)}
          </select>
        </label>
        <label><span>帧率</span>
          <select disabled={busy || !view?.rendered} value={videoFormat.fps} onChange={event => {
            setVideoDraft({ ...videoFormat, fps: Number(event.target.value) });
          }}>
            {fpsPresets.map(fps => <option key={fps} value={fps}>{fps} fps</option>)}
          </select>
        </label>
        <button type="button" className="mini-action apply-video-format" disabled={busy || !view?.rendered || !changedFormat}
          aria-describedby="quality-reconnect-note" onClick={() => void applyVideoFormat(videoFormat)}>应用画质</button>
        <small id="quality-reconnect-note" role="status">{changingQuality ? '正在重新协商画质…' : '应用时画面会短暂中断，随后继续远端应用。'}</small>
      </div>}</div>}
      {group==='sound' && <div className="chrome-sound">{([{key:'local',label:'本机播放声音',enabled:tuning?.localAudio,Icon:Laptop}] as const)
        .map(({key,label,enabled,Icon})=><label key={key}><Icon size={15}/><span>{label}</span>
          {typeof enabled==='boolean'?<input className="switch" type="checkbox" role="switch" checked={enabled} disabled={busy} onChange={()=>void run(`${key}_audio_${enabled?'off':'on'}`)}/>:<small>{busy?'读取中':'不可用'}</small>}</label>)}</div>}
      {group==='safety' && <div className="chrome-sound"><label><ShieldCheck size={15}/><span>被控端静音运行</span>
        {typeof tuning?.values.hostAudio==='boolean'?<input className="switch" type="checkbox" role="switch" checked={!tuning.values.hostAudio} disabled={busy}
          onChange={()=>void run(tuning.values.hostAudio?'host_audio_off':'host_audio_on')}/>:<small>{busy?'读取中':'不可用'}</small>}</label></div>}
      {group==='tools' && <button className="submenu-action" aria-label="发送本机剪贴板文字" disabled={!view?.rendered || changingQuality || clipboardStatus==='sending'} onClick={()=>void pasteClipboard()}><ClipboardPaste size={15}/><span>发送本机剪贴板文字</span></button>}
      {group==='tools' && <FileTransfer state={view?.files} enabled={!!view?.rendered && !changingQuality}/>}
      {group==='screens' && <section ref={screens} id="session-screens" aria-label="屏幕列表">{screenInventory}</section>}
      {group==='stats' && <dl className="chrome-metrics" aria-label="实时串流状态">
        {Object.entries({'渲染':`${number(tuning?.sample.fps,1)} fps`,'接收':`${number(tuning?.sample.received,1)} fps`,'网络丢帧':`${number(tuning?.sample.loss,1)}%`,'解码':tuning?.sample.codec?`${tuning.sample.codec.toUpperCase()} · ${tuning.sample.hardware?'硬件':'软件'}`:'等待采样'}).map(([k,v])=><div key={k}><dt>{k}</dt><dd>{v}</dd></div>)}</dl>}
      {tuning?.error && <button className="mini-action" disabled={busy} onClick={()=>void run('read_tuning')}><RefreshCw size={13}/>重新读取</button>}
      </section>}
    </section>}
    {panel==='disconnect' && <section className="chrome-panel disconnect-panel" role="alertdialog" aria-label="断开远控" data-session-overlay>
      <div><strong>断开与{view?.device || '电脑'}的连接？</strong><small>远端应用将继续运行。</small></div>
      <button ref={stopButton} className="quiet-command" disabled={closing} onClick={()=>show(null)}>继续使用</button>
      <button className="stop-command" disabled={closing} onClick={()=>{setClosing(true);void command('disconnect').catch(()=>{setClosing(false);setFailure('断开未完成');});}}>{closing?'正在断开':'确认断开'}</button>
    </section>}
    {error && <div className="chrome-error" role="status" data-session-overlay>{error}{view?.displays?.error && <button onClick={()=>void run('refresh')}>重试</button>}</div>}
  </main>;
}
