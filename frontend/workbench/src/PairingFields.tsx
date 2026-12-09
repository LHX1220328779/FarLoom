import { useId, useLayoutEffect, useRef, useState } from 'react';
import type { FormEvent, KeyboardEvent, ReactNode } from 'react';
import { ArrowUpRight, Eye, EyeOff, RefreshCw } from 'lucide-react';
import { codeFieldName, codeLabel, normalizeTarget, validateAuthorization } from './pairing';
import type { AuthorizationRecovery, CodeMode } from './pairing';

export function composing(event: KeyboardEvent) {
  return event.nativeEvent.isComposing || event.nativeEvent.keyCode === 229;
}

export function AuthorizationForm({ mode, setMode, target, setTarget, disabled, unavailable, connect, cancel, quality, recovery, retry, retrying }:
  { mode: CodeMode; target: string; setTarget: (target: string) => void; disabled: boolean; unavailable: string;
    setMode?: (mode: CodeMode) => void; retry?: () => void; retrying?: boolean;
    connect: (target: string, password: string) => void; cancel: () => void; quality?: ReactNode; recovery?: AuthorizationRecovery }) {
  const id = useId();
  const [password, setPassword] = useState('');
  const [visible, setVisible] = useState(false);
  const [errors, setErrors] = useState<{ target?: string; password?: string }>(() => recovery?.codeRejected ? { password: recovery.message } : {});
  const [connectionError, setConnectionError] = useState(recovery && !recovery.codeRejected ? recovery.message : '');
  const summary = useRef<HTMLDivElement>(null);
  const targetField = useRef<HTMLInputElement>(null), codeField = useRef<HTMLInputElement>(null);
  const [attempt, setAttempt] = useState(0);
  useLayoutEffect(() => { if (attempt) summary.current?.focus(); }, [attempt]);
  useLayoutEffect(() => {
    // A service check updates the original failure in place. Keep the user's
    // draft and remove the stale waiting/error text when the check succeeds.
    setConnectionError(value => value && !recovery ? unavailable : value);
  }, [unavailable, recovery]);
  useLayoutEffect(() => {
    if (!recovery) return;
    // Sheet restores its opener in a microtask. Focus the restored form after
    // that cleanup, and cancel this work if the user changes mode or leaves.
    const frame = requestAnimationFrame(() => summary.current?.focus());
    return () => cancelAnimationFrame(frame);
  }, [recovery]);
  function submit(event: FormEvent<HTMLFormElement>) {
    event.preventDefault();
    if (disabled) return;
    const data = new FormData(event.currentTarget);
    const nextTarget = String(data.get('deviceId') ?? target);
    const nextPassword = String(data.get(codeFieldName(mode)) ?? password);
    const nextErrors = validateAuthorization(nextTarget, nextPassword, mode);
    setConnectionError('');
    setErrors(nextErrors);
    if (Object.keys(nextErrors).length) { setAttempt(value => value + 1); return; }
    if (unavailable) { setConnectionError(unavailable); setAttempt(value => value + 1); return; }
    setPassword(''); // Credential is not retained for reconnect or stored in a profile.
    connect(normalizeTarget(nextTarget), nextPassword);
  }
  function discard() { setPassword(''); setVisible(false); setErrors({}); setConnectionError(''); cancel(); targetField.current?.focus(); }
  const invalid = !!(errors.target || errors.password || connectionError);
  return <form className="desk-form pairing-form" noValidate onSubmit={submit} aria-busy={disabled}
    onKeyDown={event => {
      if (composing(event)) { if (event.key === 'Enter') event.preventDefault(); return; }
      if (event.key === 'Escape' && !disabled) { event.preventDefault(); event.stopPropagation(); discard(); }
    }}>
    {invalid && <div ref={summary} tabIndex={-1} className="error-note pairing-errors" role="alert" aria-labelledby={`${id}-error-title`}>
      <strong id={`${id}-error-title`}>{connectionError ? '连接未完成' : '请检查配对信息'}</strong>
      {connectionError && <p>{connectionError}</p>}
      {errors.target && <a href={`#${id}-target`} onClick={event => { event.preventDefault(); targetField.current?.focus(); }}>{errors.target}</a>}
      {errors.password && <a href={`#${id}-code`} onClick={event => { event.preventDefault(); codeField.current?.focus(); }}>{errors.password}</a>}
      {connectionError && !unavailable && recovery && <a href={`#${id}-code`} onClick={event => { event.preventDefault(); codeField.current?.focus(); }}>继续填写连接信息</a>}
    </div>}
    <label htmlFor={`${id}-target`}>对方设备 ID
      <input ref={targetField} id={`${id}-target`} name="deviceId" inputMode="numeric" autoComplete="off" maxLength={32} required
        placeholder="请输入 9 位设备 ID" value={target} disabled={disabled}
        onChange={event => { setTarget(event.target.value); setErrors(value => ({ ...value, target: undefined })); }}
        aria-invalid={!!errors.target} aria-describedby={`${id}-target-hint${errors.target ? ` ${id}-target-error` : ''}`}/>
    </label>
    <p className="pairing-hint" id={`${id}-target-hint`}>在对方远岚的「允许控制本机」中查看，支持粘贴。</p>
    {errors.target && <p className="pairing-field-error" id={`${id}-target-error`}>{errors.target}</p>}
    {setMode && <fieldset className="pairing-code-choice"><legend>授权方式</legend>
      {(['temporary', 'permanent'] as const).map(value => <label key={value}>
        <input type="radio" name={`${id}-mode`} checked={mode === value} disabled={disabled} onChange={() => {
          setPassword(''); setVisible(false); setErrors({}); setConnectionError(''); setMode(value);
        }}/><span>{codeLabel(value)}</span>
      </label>)}
    </fieldset>}
    <div className="pairing-field"><label htmlFor={`${id}-code`}>{codeLabel(mode)}</label>
      <span className="pairing-secret"><input ref={codeField} id={`${id}-code`} name={codeFieldName(mode)} type={visible ? 'text' : 'password'} autoComplete={mode === 'temporary' ? 'one-time-code' : 'current-password'}
        placeholder={`请输入对方的${codeLabel(mode)}`} required maxLength={128} value={password} disabled={disabled} spellCheck={false} autoCapitalize="none"
        onChange={event => { setPassword(event.target.value); setErrors(value => ({ ...value, password: undefined })); }}
        aria-invalid={!!errors.password} aria-describedby={`${id}-code-hint${errors.password ? ` ${id}-code-error` : ''}`}/>
        <button type="button" className="secret-toggle" disabled={disabled} aria-label={visible ? '隐藏授权码' : '显示授权码'} aria-pressed={visible}
          onClick={() => setVisible(value => !value)}>{visible ? <EyeOff size={18} aria-hidden="true"/> : <Eye size={18} aria-hidden="true"/>}</button></span>
    </div>
    <p className="pairing-hint" id={`${id}-code-hint`}>{mode === 'temporary' ? '向对方索取当前临时码，过期或换新后需重新获取。' : '使用对方设置的永久码，下次连接仍需填写。'}</p>
    {errors.password && <p className="pairing-field-error" id={`${id}-code-error`}>{errors.password}</p>}
    {quality}
    <div className="pairing-submit-area">
      <div className="desk-actions">
        <button type="submit" className="pill primary" disabled={disabled}><ArrowUpRight size={17} aria-hidden="true"/>连接</button>
        <button type="button" className="text-action" disabled={disabled} onClick={discard}>取消填写</button>
      </div>
      <div className="pairing-service-status" role="status">
        <p>{unavailable || '通过设备 ID 与授权码连接，无需先登录微信。'}</p>
        {unavailable && retry && <button type="button" className="text-action" disabled={retrying || disabled} onClick={retry}>
          <RefreshCw size={14} aria-hidden="true"/>{retrying ? '正在检查…' : '重新检查服务'}</button>}
      </div>
    </div>
  </form>;
}
