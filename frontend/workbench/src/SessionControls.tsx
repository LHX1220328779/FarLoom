import { useRef, useState } from 'react';
import { ClipboardCopy, ClipboardPaste, Keyboard, Monitor, RefreshCw, Volume2 } from 'lucide-react';
import { send, snapshot } from './host';
import type { Command, Session } from './host';
import { Toggle } from './controls';

/** Uses only native-confirmed features and snapshots; no video/clipboard content enters React. */
export function SessionControls({ session }: { session: Session }) {
  const [submitting, setSubmitting] = useState(false);
  const [failure, setFailure] = useState('');
  const request = useRef(false);
  const features = session.features;
  const tuning = session.tuning;
  const displays = session.displays;
  const automatic = session.autoBitrate;
  const busy = submitting || session.stopping || !!tuning?.pending || !!displays?.busy || !!session.clipboard?.pending;
  async function act(command: Command) {
    if (request.current) return;
    request.current = true; setSubmitting(true); setFailure('');
    try { if (!await send(command)) setFailure(snapshot()?.error || '操作未完成，请重试。'); }
    finally { request.current = false; setSubmitting(false); }
  }
  const error = failure || tuning?.error || displays?.error || session.clipboard?.error;
  const canRead = features?.localAudio || features?.hostAudio || features?.liveQuality;
  return <section className="session-controls" aria-label="会话控制">
    <p className="desk-note">调整当前连接。设备偏好仍用于下次连接。</p>
    {session.softwareDecoder && <p className="desk-note">当前会话使用软件解码。</p>}
    {canRead && <button type="button" className="desk-command" disabled={busy} onClick={() => void act({action:'session.tuning.refresh'})}><RefreshCw size={16} aria-hidden="true"/>读取会话设置</button>}
    {(features?.localAudio || features?.hostAudio) && <fieldset><legend>声音</legend>
      {features?.localAudio && (typeof tuning?.localAudio === 'boolean' && !!tuning.audioState
        ? <Toggle title="本机播放声音" icon={Volume2} value={tuning.localAudio} disabled={busy} onChange={value => void act({action:'session.audio.local',value})}/>
        : <p className="desk-note">本机声音状态待确认</p>)}
      {features?.hostAudio && (typeof tuning?.values.hostAudio === 'boolean'
        ? <Toggle title="被控电脑播放声音" icon={Volume2} value={tuning.values.hostAudio} disabled={busy} onChange={value => void act({action:'session.audio.host',value})}/>
        : <p className="desk-note">被控电脑声音状态待确认</p>)}
    </fieldset>}
    {features?.displays && <fieldset><legend>远程屏幕</legend>
      <div className="desk-actions"><button type="button" className="desk-command" disabled={busy} onClick={() => void act({action:displays?.open?'session.displays.refresh':'session.displays.open'})}><Monitor size={16} aria-hidden="true"/>{displays?.open?'刷新屏幕':'读取屏幕'}</button>
        {displays?.open && <button type="button" className="desk-command" disabled={busy} onClick={() => void act({action:'session.displays.close'})}>收起屏幕</button>}</div>
      {displays?.open && <div className="desk-actions">{displays.outputs.map(display => <button type="button" key={display.id} className="desk-connect" aria-pressed={display.current} disabled={busy || display.current}
        onClick={() => void act({action:'session.displays.switch',display:display.id})}>{display.name} · {display.width} × {display.height}{display.current?' · 当前':''}</button>)}</div>}
    </fieldset>}
    {(features?.liveQuality || automatic) && <fieldset><legend>会话码率</legend>
      {automatic && <Toggle title="自动码率" value={automatic.requested} disabled={submitting || session.stopping}
        onChange={value => void act({action:'session.tuning.automatic',value})}/>}
      {automatic && <p className="desk-note" role="status">{automatic.message}{automatic.pending ? ' · 等待主机确认' : ''}</p>}
      {(automatic?.available || typeof tuning?.values.percent === 'number') ? <label className="desk-setting"><strong>手动码率比例</strong><select aria-label="会话码率档位" disabled={busy || automatic?.pending || automatic?.requested}
        value={automatic?.available && automatic.appliedKbps != null && automatic.ceilingKbps
          ? Math.round(automatic.appliedKbps * 100 / automatic.ceilingKbps) : tuning?.values.percent ?? 100}
        onChange={event => void act({action:'session.tuning.bitrate',percent:Number(event.target.value)})}>
        {[...new Set([100,80,60,40,20,automatic?.available && automatic.appliedKbps != null && automatic.ceilingKbps
          ? Math.round(automatic.appliedKbps * 100 / automatic.ceilingKbps) : tuning?.values.percent ?? 100])].sort((a,b)=>b-a).map(percent => <option value={percent} key={percent}>{percent}%</option>)}</select></label>
        : <p className="desk-note">码率状态待确认</p>}
      {automatic?.appliedKbps != null ? <p className="desk-note">当前生效 · {Number((automatic.appliedKbps / 1000).toFixed(2))} Mbps</p>
        : automatic ? <p className="desk-note">当前生效码率待确认</p>
        : typeof tuning?.values.encoderKbps === 'number' && <p className="desk-note">主机目标 · {tuning.values.encoderKbps / 1000} Mbps</p>}
      {automatic?.requested && <p className="desk-note">保持分辨率和帧率。网络稳定后逐步恢复画质；下限 {automatic.floorKbps / 1000} Mbps。</p>}
    </fieldset>}
    {features?.clipboard && <fieldset><legend>剪贴板</legend><div className="desk-actions">
      <button type="button" className="desk-command" disabled={busy} onClick={() => void act({action:'session.clipboard.send'})}><ClipboardCopy size={16} aria-hidden="true"/>发送本机文字</button>
      <button type="button" className="desk-command" disabled={busy} onClick={() => void act({action:'session.clipboard.receive'})}><ClipboardPaste size={16} aria-hidden="true"/>接收远端文字</button>
    </div>{session.clipboard?.done && <p className="desk-note" role="status">{session.clipboard.done}</p>}</fieldset>}
    {features?.ime && <fieldset><legend>文字输入</legend>{typeof session.textInput === 'boolean'
      ? <Toggle title="系统输入法文字模式" icon={Keyboard} value={session.textInput} disabled={busy} onChange={value => void act({action:'session.ime',value})}/>
      : <p className="desk-note">输入模式待确认</p>}<p className="desk-note">在原生远程窗口中使用当前系统输入法。</p></fieldset>}
    {busy && <p className="desk-note" role="status">正在等待设备确认…</p>}
    {error && <p className="error-note" role="alert">{error}</p>}
    {!automatic && !features?.clipboard && !features?.displays && !features?.ime && !canRead && <p className="desk-note">当前连接未提供可调整的会话能力。</p>}
  </section>;
}
