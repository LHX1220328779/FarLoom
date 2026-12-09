import { attachPreview, baseAppearance, supportedResolution, resolutionCorrection } from './host';
import type { Choice, Quality, State } from './host';

// Used by Vite's browser workspace only. Product previews use their native hosts.
export function startBrowserPreview() {
  const defaults: Quality = { width: 1920, height: 1080, fps: 60, bitrateKbps: 20000 };
  const settings = [{ ...defaults }, { ...defaults, fps: 30, bitrateKbps: 10000 }];
  const choices = (values: number[], label: (n: number) => string): Choice[] => values.map(n => ({ label: label(n), value: String(n) }));
  const state: State = {
    platform: 'desktop', demo: true, quality: settings[0], devices: [],
    capabilities: { deviceLibrary:true, connect:true, host:false, account:true, files:false, appearance:true, update:false, note:'界面预览未连接原生设备服务。' },
    account: { configured:false, available:false, providerKind:'unconfigured', pairingReady:false, pairingMessage:'设备连接服务尚未配置。可先填写信息，配置服务并重新检查后连接。',
      deviceRegistered:false, id:'', signed:false, qr:'', working:false, connecting:false, target:'', access:false, fresh:false, devices:[], profiles:{}, permanent:false, code:'', error:'', completed:'', revision:0 },
    appearance: { ...baseAppearance }, darkSystem: false, reduceSystem: false, qualityChoices: {
      resolution: [{ label: '1080p', value: '1920x1080' },
        { label: '2K', value: '2560x1440' }, { label: '4K', value: '3840x2160' }],
      fps: choices([30, 60, 90, 120], n => `${n} fps`),
      bitrate: choices([4, 6, 10, 15, 20, 30, 40, 60, 80].map(n => n * 1000), n => `${n / 1000} Mbps`),
    },
  };
  attachPreview(frame => {
    state.error = undefined;
    if (frame.action.startsWith('account.') || frame.action.startsWith('session.') || frame.action.startsWith('host.')) {
      state.error = '当前为界面预览，尚未连接原生设备服务。请在桌面客户端配置服务后重试。';
    }
    if (frame.action === 'device.select') { state.selected = frame.device; state.quality = settings[Number(frame.device)]; }
    if (frame.action === 'device.rename' || frame.action === 'device.remove') {
      const target = state.devices.find(device => device.id === frame.device);
      if (!target) state.error = '设备列表已更新，请重新选择设备。';
      else if (frame.action === 'device.rename') {
        state.devices = state.devices.map(device => device.id === target.id ? { ...device, name: frame.name.trim() } : device);
      } else {
        state.devices = state.devices.filter(device => device.id !== target.id);
        if (state.selected === target.id) {
          state.selected = state.devices[0]?.id;
          state.quality = settings[Number(state.selected)];
        }
      }
    }
    if (frame.action === 'quality.apply') {
      if (supportedResolution(frame.draft)) settings[Number(state.selected)] = state.quality = frame.draft;
      else state.error = resolutionCorrection;
    }
    if (frame.action === 'appearance.set') state.appearance = frame.prefs;
    return { state: { ...state }, id: frame.id, ok: !state.error };
  });
}
