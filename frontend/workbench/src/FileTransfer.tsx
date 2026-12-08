import { useRef, useState } from 'react';
import { fileCommand } from './host';
import { FileUp, FolderUp, Download, RefreshCw } from 'lucide-react';

type Grant = { id: string; name: string; direction: 'send' | 'receive' };
export type FileTransferState = { phase: string; busy?: boolean; generation?: string; peer?: string; grants?: Grant[]; bytes?: number; total?: number; message?: string; error?: string };
export type HostFilesState = { busy?: boolean; message?: string; sessions?: { generation: string; peer: string }[] };
const bytes = (n = 0) => n < 1024 ? `${n} B` : n < 1048576 ? `${(n / 1024).toFixed(1)} KiB` : `${(n / 1048576).toFixed(1)} MiB`;
const active = (phase?: string) => phase === 'preparing' || phase === 'running';
const failureText = (error: unknown, fallback: string) => typeof error === 'string' && error ? error : error instanceof Error && error.message ? error.message : fallback;
const phases: Record<string,string> = {preparing:'准备传输',running:'正在传输',complete:'传输完成',skipped:'已跳过',uncertain:'结果待确认',cancelled:'已取消',failed:'传输失败',error:'传输失败',unsupported:'暂不支持'};

export function FileTransfer({ state, enabled }: { state?: FileTransferState; enabled: boolean }) {
  const [sendTarget, setSendTarget] = useState('');
  const [receiveSource, setReceiveSource] = useState('');
  const [conflict, setConflict] = useState('rename');
  const [failure, setFailure] = useState('');
  const pending = useRef(false);
  const [submitting, setSubmitting] = useState(false);
  const busy = active(state?.phase) || state?.busy === true;
  const targets = state?.grants?.filter(g => g.direction === 'receive') ?? [];
  const sources = state?.grants?.filter(g => g.direction === 'send') ?? [];
  const target = targets.find(g => g.id === sendTarget)?.id ?? targets[0]?.id;
  const source = sources.find(g => g.id === receiveSource)?.id ?? sources[0]?.id;
  async function act(action: string, grant?: string) {
    if (pending.current) return;
    pending.current = true; setSubmitting(true); setFailure('');
    try { await fileCommand({ action, grant, generation: state?.generation, conflict }); }
    catch (error) { setFailure(failureText(error, '未能打开文件操作，请重试。')); }
    finally { pending.current = false; setSubmitting(false); }
  }
  return <section className="file-transfer" aria-label="文件传输" aria-busy={busy || submitting} data-phase={state?.phase}>
    {state?.phase && phases[state.phase] && <strong>{phases[state.phase]}</strong>}
    <button className="submenu-action" disabled={!enabled || busy || submitting} onClick={() => void act('refresh')}><RefreshCw size={15} aria-hidden="true"/><span>{submitting?'正在处理…':'读取文件授权'}</span></button>
    {state?.phase !== 'unsupported' && <>
      <p className="file-hint">对方需在“本机被控 → 文件授权”选择允许发送的项目或接收位置。</p>
      {state?.peer && <small className="file-hint">当前连接 · {state.peer.slice(0, 8)}</small>}
      {!!targets.length && <><label>对方接收位置<select value={target} disabled={busy} onChange={e => setSendTarget(e.target.value)}>{targets.map(g => <option key={g.id} value={g.id}>{g.name}</option>)}</select></label>
        <div className="file-actions"><button className="submenu-action" disabled={!enabled || busy || submitting} onClick={() => void act('send_file', target)}><FileUp size={15} aria-hidden="true"/>发送文件</button>
          <button className="submenu-action" disabled={!enabled || busy || submitting} onClick={() => void act('send_folder', target)}><FolderUp size={15} aria-hidden="true"/>发送文件夹</button></div></>}
      {!!sources.length && <><label>对方发送项目<select value={source} disabled={busy} onChange={e => setReceiveSource(e.target.value)}>{sources.map(g => <option key={g.id} value={g.id}>{g.name}</option>)}</select></label>
        <button className="submenu-action" disabled={!enabled || busy || submitting} onClick={() => void act('receive', source)}><Download size={15} aria-hidden="true"/>选择位置并接收</button></>}
      {(!!targets.length || !!sources.length) && <label>遇到重名<select value={conflict} disabled={busy} onChange={e => setConflict(e.target.value)}><option value="rename">自动重命名</option><option value="skip">跳过整个项目</option></select></label>}
    </>}
    {(busy || (state?.bytes ?? 0) > 0) && <div className="file-progress"><progress aria-label="传输字节进度" max={state?.total && state.total > 0 ? state.total : undefined} value={state?.total && state.total > 0 ? state.bytes || 0 : undefined}/><span>{bytes(state?.bytes)}{state?.total && state.total > 0 ? ` / ${bytes(state.total)}` : ' · 总量待确认'}</span></div>}
    <p className={failure || state?.error?'error-note':'file-hint'} role={failure || state?.error?'alert':'status'}>{failure || state?.error || state?.message || '尚未读取文件授权。'}</p>
    {busy && <button className="submenu-action" disabled={submitting} onClick={() => void act('cancel')}>取消传输</button>}
    <small className="file-hint">中断后请重新传输；未完成的文件不会提交。</small>
  </section>;
}

export function HostFileAccess({ state }: { state?: HostFilesState }) {
  const [generation, setGeneration] = useState('');
  const [failure, setFailure] = useState('');
  const pending = useRef(false);
  const [submitting, setSubmitting] = useState(false);
  const busy = state?.busy || submitting;
  const sessions = state?.sessions ?? [];
  const selected = sessions.find(s => s.generation === generation)?.generation ?? sessions[0]?.generation;
  async function act(action: string) {
    if (pending.current) return;
    pending.current = true; setSubmitting(true); setFailure('');
    try { await fileCommand({ action, generation: selected }); }
    catch (error) { setFailure(failureText(error, '未能打开文件授权，请重试。')); }
    finally { pending.current = false; setSubmitting(false); }
  }
  return <section className="file-transfer" aria-label="本机文件授权">
    <button className="pill secondary" disabled={busy} onClick={() => void act('host_refresh')}>{submitting?'正在处理…':'读取当前会话'}</button>
    {!!sessions.length && <><label>允许传文件的会话<select value={selected} disabled={busy} onChange={e => setGeneration(e.target.value)}>{sessions.map(s => <option key={s.generation} value={s.generation}>当前连接 · {s.peer.slice(0, 8)}</option>)}</select></label>
      <div className="file-actions"><button className="pill secondary" disabled={busy} onClick={() => void act('host_receive')}>选择接收位置</button>
        <button className="pill secondary" disabled={busy} onClick={() => void act('host_send_file')}>选择发送文件</button>
        <button className="pill secondary" disabled={busy} onClick={() => void act('host_send_folder')}>选择发送文件夹</button></div>
      <button className="text-action" disabled={busy} onClick={() => void act('host_revoke')}>撤销此会话的文件授权</button></>}
    <p className={failure?'error-note':'file-hint'} role={failure?'alert':'status'}>{failure || state?.message || '仅允许访问你选择的项目，断开后授权失效。'}</p>
  </section>;
}
