import { useId, useLayoutEffect, useRef, useState } from 'react';
import type { FormEvent, KeyboardEvent, ReactNode } from 'react';
import { ArrowUpRight } from 'lucide-react';
import { codeFieldName, codeLabel, normalizeTarget, validateAuthorization } from './pairing';
import type { AuthorizationRecovery, CodeMode } from './pairing';

export function composing(event: KeyboardEvent) {
  return event.nativeEvent.isComposing || event.nativeEvent.keyCode === 229;
}

export function AuthorizationForm({ mode, target, setTarget, disabled, unavailable, connect, cancel, quality, recovery }:
  { mode: CodeMode; target: string; setTarget: (target: string) => void; disabled: boolean; unavailable: string;
    connect: (target: string, password: string) => void; cancel: () => void; quality?: ReactNode; recovery?: AuthorizationRecovery }) {
  const id = useId();
  const [password, setPassword] = useState('');
  const [errors, setErrors] = useState<{ target?: string; password?: string }>(() => recovery?.codeRejected ? { password: recovery.message } : {});
  const [connectionError, setConnectionError] = useState(recovery && !recovery.codeRejected ? recovery.message : '');
  const summary = useRef<HTMLDivElement>(null);
  const targetField = useRef<HTMLInputElement>(null), codeField = useRef<HTMLInputElement>(null);
  const [attempt, setAttempt] = useState(0);
  useLayoutEffect(() => { if (attempt) summary.current?.focus(); }, [attempt]);
  useLayoutEffect(() => {
    if (!recovery) return;
    // Sheet restores its opener in a microtask. Focus the restored form after
    // that cleanup, and cancel this work if the user changes mode or leaves.
    const frame = requestAnimationFrame(() => summary.current?.focus());
    return () => cancelAnimationFrame(frame);
  }, [recovery]);
  function submit(event: FormEvent<HTMLFormElement>) {
    event.preventDefault();
    if (disabled || unavailable) return;
    const data = new FormData(event.currentTarget);
    const nextTarget = String(data.get('deviceId') ?? target);
    const nextPassword = String(data.get(codeFieldName(mode)) ?? password);
    const nextErrors = validateAuthorization(nextTarget, nextPassword, mode);
    setConnectionError('');
    setErrors(nextErrors);
    if (Object.keys(nextErrors).length) { setAttempt(value => value + 1); return; }
    setPassword(''); // Credential is not retained for reconnect or stored in a profile.
    connect(normalizeTarget(nextTarget), nextPassword);
  }
  function discard() { setPassword(''); setErrors({}); cancel(); }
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
      {connectionError && <a href={`#${id}-code`} onClick={event => { event.preventDefault(); codeField.current?.focus(); }}>重新填写{codeLabel(mode)}</a>}
    </div>}
    <label htmlFor={`${id}-target`}>对方设备 ID
      <input ref={targetField} id={`${id}-target`} name="deviceId" inputMode="numeric" autoComplete="off" maxLength={32} required
        placeholder="000 000 000" value={target} disabled={disabled || !!unavailable}
        onChange={event => { setTarget(event.target.value); setErrors(value => ({ ...value, target: undefined })); }}
        aria-invalid={!!errors.target} aria-describedby={`${id}-target-hint${errors.target ? ` ${id}-target-error` : ''}`}/>
    </label>
    <p className="pairing-hint" id={`${id}-target-hint`}>请向对方索取 9 位设备 ID；设备地址请使用「地址 + PIN」。</p>
    {errors.target && <p className="pairing-field-error" id={`${id}-target-error`}>{errors.target}</p>}
    <label htmlFor={`${id}-code`}>{codeLabel(mode)}
      <input ref={codeField} id={`${id}-code`} name={codeFieldName(mode)} type="password" autoComplete={mode === 'temporary' ? 'one-time-code' : 'current-password'}
        required maxLength={128} value={password} disabled={disabled || !!unavailable} spellCheck={false} autoCapitalize="none"
        onChange={event => { setPassword(event.target.value); setErrors(value => ({ ...value, password: undefined })); }}
        aria-invalid={!!errors.password} aria-describedby={`${id}-code-hint${errors.password ? ` ${id}-code-error` : ''}`}/>
    </label>
    <p className="pairing-hint" id={`${id}-code-hint`}>{mode === 'temporary' ? '使用对方本次生成的临时授权码；到期、使用或换新后需重新索取。' : '使用对方设置的永久授权码；更新或撤销后旧码失效。'} 支持粘贴，连接后不保留输入。</p>
    {errors.password && <p className="pairing-field-error" id={`${id}-code-error`}>{errors.password}</p>}
    {unavailable && <p className="pairing-notice" role="status">{unavailable}</p>}
    {quality}
    <div className="desk-actions">
      <button type="submit" className="pill primary" disabled={disabled || !!unavailable}><ArrowUpRight size={16} aria-hidden="true"/>使用{codeLabel(mode)}连接</button>
      <button type="button" className="pill secondary" disabled={disabled} onClick={discard}>取消填写</button>
    </div>
  </form>;
}
