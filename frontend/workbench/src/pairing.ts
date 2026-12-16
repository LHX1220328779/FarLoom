import type { Account, State } from './host';

export type PairingMode = 'temporary' | 'permanent';
export type CodeMode = Extract<PairingMode, 'temporary' | 'permanent'>;
export type AuthorizationRecovery = { attempt: number; message: string; codeRejected: boolean };
export const pairingModes: { id: PairingMode; title: string; detail: string }[] = [
  { id: 'temporary', title: '临时授权码', detail: '设备 ID + 临时授权码' },
  { id: 'permanent', title: '永久授权码', detail: '设备 ID + 永久授权码' },
];
export const codeLabel = (mode: CodeMode) => mode === 'temporary' ? '临时授权码' : '永久授权码';
export const codeFieldName = (mode: CodeMode) => mode === 'temporary' ? 'temporaryAuthorizationCode' : 'permanentAuthorizationCode';
export const normalizeTarget = (target: string) => target.replace(/\s/g, '');

// Keep legacy native recovery guidance from exposing a removed desktop flow.
// This does not change stored identities or the native certificate checks.
export function desktopMessage(message: string | undefined): string {
  return message && /\bPIN\b|地址\s*[+＋]\s*PIN/i.test(message)
    ? '连接授权需要更新。请使用对方的设备 ID 与授权码重新连接。' : message ?? '';
}

export function pairingCapability(state: Pick<State, 'capabilities' | 'account'>) {
  const a = state.account;
  const supported = state.capabilities?.account === true;
  const ready = supported && a?.pairingReady === true;
  const registered = supported && a?.deviceRegistered === true;
  const message = ready ? '' : desktopMessage(!a?.working && a?.error || a?.pairingMessage) || (supported
    ? '设备连接服务尚未就绪。可先填写信息，配置服务并重新检查后连接。'
    : '此版本尚未提供设备码连接服务。可先填写信息，更新客户端后连接。');
  return { ready, registered, message, canRefresh: supported && a?.configured === true && !a?.working };
}

// Fail closed on older cores. A local file, signed flag or QR string cannot
// substitute for the native capability handshake.
export function accountCapability(state: Pick<State, 'capabilities' | 'account'>) {
  const a = state.account;
  const supported = state.capabilities?.account === true;
  const configured = supported && a?.configured === true;
  const ready = configured && a?.available === true;
  const signed = supported && a?.signed === true && a?.providerKind === 'wechat';
  const wechat = ready && a?.providerKind === 'wechat' && a.wechatAvailable === true;
  const message = !supported ? '此版本尚不支持微信账号登录。' :
    !wechat ? '微信登录暂不可用，尚未配置正式微信服务。设备码连接无需微信登录。' :
    !ready ? '微信账号服务尚未就绪，请重新检查。' :
    !signed ? '账号服务已就绪；登录后可查看同账号设备和管理本机授权。' :
    !a?.fresh ? '账号已登录，设备目录尚未更新。离线记录仍保留，请刷新后连接。' :
    '账号已登录，可选择在线且允许远控的同账号设备。';
  return { supported, configured, ready, signed, wechat, message,
    canRefresh: configured && !a?.working,
    canLogin: wechat,
    canConnectDirectory: ready && signed && a?.fresh === true,
    providerLabel: '微信账号',
    officialMessage: wechat ? '微信官方服务已配置；登录结果以服务确认状态为准。' : '微信官方登录不可用：尚未配置并验证正式微信提供方。',
  };
}

export function officialQr(state: Pick<State, 'capabilities' | 'account'>): string | null {
  if (!accountCapability(state).wechat || !state.account?.qr) return null;
  try {
    const url = new URL(state.account.qr);
    return url.protocol === 'https:' && url.hostname === 'open.weixin.qq.com' && !url.username && !url.password &&
      !url.port && url.pathname === '/connect/qrconnect' ? url.href : null;
  } catch { return null; }
}

export function validateAuthorization(target: string, password: string, mode: CodeMode) {
  const errors: { target?: string; password?: string } = {};
  if (!/^\d{9}$/.test(normalizeTarget(target))) errors.target = '请输入完整的 9 位设备 ID，可粘贴带空格的 ID。';
  if (!password) errors.password = `请输入对方提供的${codeLabel(mode)}。`;
  else if (password.length > 128 || /[\u0000-\u001f\u007f]/.test(password)) errors.password = '授权码格式无效，请核对后重试。';
  return errors;
}

export function authorizationRecovery(a: Account | undefined, attempt: { generation: number; target: string; mode: CodeMode; revision: number }, fallback = ''): AuthorizationRecovery {
  // The native provider deliberately combines device/secret/grant denial. It
  // currently exposes this fixed 403 message, not an HTTP status in the UI state.
  // Match that contract exactly; transport, service and identity errors must not
  // mark the password invalid. Revision/target bind it to this submitted form.
  const current = !!a && a.revision > attempt.revision && a.target === attempt.target && a.connectionPhase === 'failed';
  const codeRejected = current && a.error === '设备、授权码或连接授权不可用';
  return { attempt: attempt.generation, codeRejected,
    message: codeRejected ? `设备、授权码或连接授权不可用。请核对设备 ID 与${codeLabel(attempt.mode)}后重试。` :
      (current && a.error || fallback || '连接未完成，请检查设备与服务状态后重试。') };
}

export function permanentCodeError(password: string): string {
  if (password.length < 8 || password.length > 128) return '永久授权码需要 8–128 个字符。';
  if (/[\u0000-\u001f\u007f]/.test(password)) return '永久授权码不能包含换行或控制字符。';
  return '';
}

export function currentTemporaryCode(a: Account | undefined, now: number) {
  return a?.pairingReady && a.deviceRegistered && a.access && a.fresh && a.code && Number.isFinite(a.codeExpiresAt) && a.codeExpiresAt! > now ? a.code : '';
}

export function connectionMessage(a: Account | undefined): string {
  switch (a?.connectionPhase) {
    case 'authorizing': return '正在验证设备授权…';
    case 'waiting_host': return '等待被控电脑响应…';
    case 'authorized': return '设备授权已确认，正在准备远程桌面…';
    case 'connected': return '连接已建立，等待远程画面…';
    case 'cancelled': return '连接已取消。';
    case 'failed': return desktopMessage(a.error) || '连接未完成，请核对设备和授权后重试。';
    default: return a?.connecting ? '正在连接电脑…' : '连接已结束。';
  }
}
