import { invoke, isTauri } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
import type { HostFilesState } from './FileTransfer';

export type Appearance = {
  theme: 'system' | 'light' | 'dark';
  solid: boolean;
  reduceMotion: boolean;
  contrast: boolean;
};

export type Device = {
  id: string;
  name: string;
  address?: string;
  status: string;
  tone?: 'ready' | 'attention';
  group?: string;
  hint?: string;
  recent?: boolean;
};

export type Quality = { width: number; height: number; fps: number; bitrateKbps: number; hostAudio?: boolean;
  autoBitrate?: boolean; autoBitrateFloorKbps?: number };
export const defaultAccountQuality: Quality = { width:1920, height:1080, fps:60, bitrateKbps:20000, hostAudio:false };
export type Dimension = 'resolution' | 'fps' | 'bitrate';
export type Choice = { label: string; value: string; note?: string; disabled?: boolean };
export type Nearby = { busy?: boolean; results?: { name: string; address: string }[]; error?: string };
export type RemoteDisplay = { id: string; index: number; name: string; width: number; height: number; current: boolean };
export type SessionTuning = { read: boolean; pending: string; error: string; localAudio: boolean;
  values: { percent?: number; encoderKbps?: number; hostAudio?: boolean; autoBitrate?: boolean };
  sample: {width?:number; height?:number; codec?:string; hardware?:boolean; fps?:number; received?:number; loss?:number} };
export type AuthorizedDevice = { uuid: string; name: string; enabled?: boolean; canChange: boolean };
export type AccountDevice = { id: string; name: string; self: boolean; online: boolean; access: boolean; last: number };
export type Account = { configured: boolean; id: string; signed: boolean; qr: string; working: boolean;
  connecting: boolean; target: string; access: boolean; fresh: boolean; devices: AccountDevice[];
  profiles: Record<string,Quality>; assistanceQuality?: Quality; choices?:Record<Dimension,Choice[]>; permanent: boolean; code: string; error: string; completed:string; revision:number };
export type LocalHost = { available: boolean; busy: boolean; active: boolean; ready: boolean; detail: string; error: boolean;
  capabilities?: { files: boolean };
  files?: HostFilesState;
  address: string; network: string; page: string; approving: boolean; confirmExit: boolean;
  requests: { id: string; display_name: string; ambiguous_name: boolean }[]; clients: AuthorizedDevice[] };

export type Session = {
  exitScope?: 'app' | 'viewer';
  busy: boolean; failed: boolean; rendered: boolean; stopping: boolean; confirmResume: boolean; exitRequested: boolean;
  retryable: boolean; deviceSaved: boolean; softwareDecoder: boolean; canChooseSoftware: boolean;
  softwareRetryAvailable: boolean; title: string; detail: string; pin: string; apps: string[];
  displays?: { open: boolean; busy: boolean; outputs: RemoteDisplay[]; error: string; target: string };
  tuning?: SessionTuning;
};

export type State = {
  capabilities?: { deviceLibrary: boolean; connect: boolean; host: boolean; account: boolean;
    files: boolean; appearance: boolean; update: boolean; note: string };
  exitInWindow?: boolean;
  platform: 'desktop' | 'android';
  screen?: 'devices' | 'device' | 'add';
  localHost?: LocalHost;
  account?: Account;
  update?: { phase: string; message: string; current?: string; version?: string; notes?: string;
    received: number; bytes?: number; path?: string; canInstall?: boolean; blockedReason?: string };
  demo?: boolean;
  nearbyEnabled?: boolean;
  nearby?: Nearby;
  devices: Device[];
  selected?: string;
  home?: Device & { primary: string; disabled?: boolean; apps?: { id: number; name: string }[];
    appsStatus?: string; canChooseApps?: boolean; canRefreshApps?: boolean; canOpenApps?: boolean; hasDetails?: boolean };
  add?: { busy: boolean; disabled: boolean; error: string };
  quality?: Quality;
  qualityChoices?: Record<Dimension, Choice[]>;
  session?: Session;
  files?: import('./FileTransfer').FileTransferState;
  stats?: boolean;
  eventLog?: boolean;
  trackpad?: boolean;
  error?: string;
  fontScale?: number;
  darkSystem: boolean;
  reduceSystem: boolean;
  appearance: Appearance;
};

export type Command =
  | { action: 'account.login' | 'account.cancelLogin' | 'account.refresh' | 'account.logout' | 'account.code' | 'account.disconnect' }
  | { action: 'account.connect'; target: string; password?: string }
  | { action: 'account.password'; password: string }
  | { action: 'account.forget'; target: string }
  | { action: 'account.access'; value: boolean }
  | { action: 'account.copy'; field: 'id'|'code' }
  | { action: 'account.quality'; target:string; draft:Quality }
  | { action: 'account.assistQuality'; draft:Quality }
  | { action: 'ready' | 'devices.refresh' | 'devices.discover' | 'devices.stopDiscovery' | 'device.primary' | 'device.details' | 'device.apps' |
      'apps.pinned' | 'apps.refresh' | 'history' | 'help' | 'back.root' | 'add.open' |
      'quality.begin' | 'quality.cancel' | 'advanced.open' | 'update.open' |
      'update.check' | 'update.download' | 'update.cancel' | 'update.install' | 'update.restart' |
      'host.back' | 'host.stop' | 'host.copy' | 'host.clients' | 'host.pair' | 'session.reset' | 'session.inspect' | 'session.connect' | 'session.retry' | 'session.softwareRetry' | 'session.cancel' |
      'session.show' | 'session.displays.open' | 'session.displays.refresh' | 'session.displays.close' }
  | { action: 'session.displays.switch'; display: string }
  | { action: 'host.start'; network: string } | { action: 'host.exit'; value: boolean }
  | { action: 'host.approve'; target: string; alias: string; pin: string }
  | { action: 'host.access'; target: string; expected: boolean } | { action: 'host.revoke'; target: string }
  | { action: 'device.select' | 'device.menu' | 'device.remove'; device: string }
  | { action: 'device.rename'; device: string; name: string }
  | { action: 'apps.launch' | 'apps.menu'; index: number; name: string }
  | { action: 'session.launch'; index: number }
  | { action: 'quality.preview' | 'quality.apply'; draft: Quality }
  | { action: 'stats.set' | 'input.set' | 'session.software' | 'session.metrics' | 'session.resume' | 'session.exit'; value: boolean }
  | { action: 'appearance.set'; prefs: Appearance }
  | { action: 'device.add'; name: string; address: string; existing: boolean };

type Update = { id?: number; ok?: boolean; ready?: boolean; channel?: number; revision?: number; state: State };
type Frame = Command & { id: number };
type UiEvent = 'activate' | 'field.edit' | 'form.submit' | 'composition.start' | 'composition.end' |
  'tab.devices' | 'tab.settings' | 'input.open' | 'input.close' | 'appearance.open' | 'appearance.close' |
  'quality.resolution' | 'quality.fps' | 'quality.bitrate' | 'quality.host_audio' | 'quality.dimension_back';

declare global {
  interface Window {
    webkit?: { messageHandlers?: { workbench?: { postMessage(value: string): void } } };
    FarLoomWorkbench?: { postMessage(value: string): void; logEvent?(event: UiEvent): void };
    farloomReceive?: (update: Update) => void;
    farloomConfirmationFallback?: (enabled: boolean) => void;
    farloomBack?: () => void;
  }
}

const port = window.FarLoomWorkbench;
export const desktopShell = isTauri() && !/Android/i.test(navigator.userAgent);
export const native = desktopShell || isTauri() || !!port;
export const baseAppearance: Appearance = { theme: 'system', solid: false, reduceMotion: false, contrast: false };

let sendPreview: ((frame: Frame) => Update) | undefined;
export function attachPreview(handler: typeof sendPreview) { sendPreview = handler; }

let nextId = 0;
let current: State | null = null;
let currentRevision = 0;
let currentChannel: number | undefined;
let desktopQueue: Promise<unknown> = Promise.resolve();
const listeners = new Set<() => void>();
const pending = new Map<number, (ok: boolean) => void>();
const confirmationWindow = desktopShell && location.hash === '#exit-confirmation';
let confirmationReady: ((ok: boolean) => void) | undefined;
let confirmationFallback = false;
export function subscribe(fn: () => void) { listeners.add(fn); return () => { listeners.delete(fn); }; }
export const snapshot = () => current;
export async function fileCommand(options: {action:string; generation?:string; grant?:string; conflict?:string}) {
  if (currentChannel === undefined) throw new Error('工作台未就绪');
  await invoke('file_transfer', {...options, channel:currentChannel});
}

export function trace(event: UiEvent) {
  if (current?.eventLog) window.FarLoomWorkbench?.logEvent?.(event);
}

if (window.FarLoomWorkbench?.logEvent) {
  document.addEventListener('click', event => {
    if (event.isTrusted && event.target instanceof Element &&
        event.target.closest('button,input,select,a')) trace('activate');
  }, true);
  document.addEventListener('input', event => {
    if (event.isTrusted && event.target instanceof HTMLInputElement && event.target.type === 'text') trace('field.edit');
  }, true);
  document.addEventListener('submit', () => trace('form.submit'), true);
  document.addEventListener('compositionstart', () => trace('composition.start'), true);
  document.addEventListener('compositionend', () => trace('composition.end'), true);
}

function receive({ state, id, ok, channel, revision }: Update) {
  // A delayed response may settle its caller, but cannot replace newer state.
  if (revision === undefined || revision >= currentRevision) {
    if (revision !== undefined) currentRevision = revision;
    if (channel !== undefined) currentChannel = channel;
    current = confirmationFallback ? { ...state, exitInWindow: false } : state;
    listeners.forEach(notify => notify());
  }
  if (id !== undefined) pending.get(id)?.(ok !== false);
}
window.farloomReceive = confirmationWindow ? ({ state, ready }) => {
  current = state;
  listeners.forEach(notify => notify());
  if (ready) confirmationReady?.(true);
} : receive;
window.farloomConfirmationFallback = enabled => {
  confirmationFallback = enabled;
  if (current) { current = { ...current, exitInWindow: !enabled }; listeners.forEach(notify => notify()); }
};
const stateEvents: Promise<unknown> = desktopShell
  ? listen<Update>('workbench-state', ({ payload }) => receive(payload),
    { target: { kind: 'WebviewWindow', label: 'main' } }) : Promise.resolve();
export function send(command: Command): Promise<boolean> {
  const id = ++nextId;
  const frame = { ...command, id };
  const mobilePort = window.FarLoomWorkbench;
  if (confirmationWindow) {
    if (command.action !== 'ready') return invoke('workbench', { frame }).then(() => true, () => false);
    confirmationReady?.(false);
    return new Promise(resolve => {
      const finish = (ok: boolean) => {
        window.clearTimeout(timeout);
        if (confirmationReady === finish) confirmationReady = undefined;
        resolve(ok);
      };
      const timeout = window.setTimeout(() => finish(false), 3500);
      confirmationReady = finish;
      void invoke('workbench', { frame }).catch(() => finish(false));
    });
  }
  if (!native) {
    if (!sendPreview) return Promise.resolve(false);
    const update = sendPreview(frame);
    receive(update);
    return Promise.resolve(update.ok !== false);
  }
  if (desktopShell) {
    // Serialize native operations and wait for their actual completion. A local
    // fsync may outlast the old pipe timeout; that must not report a failed save
    // and then silently commit it. The native core still enforces every boundary.
    const result = desktopQueue.then(() => stateEvents).then(() => invoke<Update>('workbench', {
      frame: command.action === 'ready' ? frame : { ...frame, channel: currentChannel },
    })).then(update => { receive(update); return update.ok !== false; }, () => false);
    desktopQueue = result;
    return result;
  }
  return new Promise(resolve => {
    const finish = (ok: boolean) => { window.clearTimeout(timeout); pending.delete(id); resolve(ok); };
    const timeout = window.setTimeout(() => finish(false), 3500);
    pending.set(id, finish);
    try {
      if (mobilePort) mobilePort.postMessage(JSON.stringify(frame));
      else finish(false);
    }
    catch { finish(false); }
  });
}

export function resolutionName({ width, height }: Pick<Quality, 'width' | 'height'>) {
  const names: Record<string, string> = { '1280x720': '720p', '1920x1080': '1080p', '2560x1440': '2K', '3840x2160': '4K' };
  return names[`${width}x${height}`] ?? `${width} × ${height}`;
}
export const formatBitrate = (kbps: number) => `${kbps / 1000} Mbps`;
export const mbps = (q: Quality) => formatBitrate(q.bitrateKbps);
export const autoBitrateFloor = (q: Quality) => Math.min(q.bitrateKbps, q.autoBitrateFloorKbps ?? 4000);
export const qualityLabel = (q: Quality) => `${resolutionName(q)} · ${q.fps} fps · ${mbps(q)}`;
