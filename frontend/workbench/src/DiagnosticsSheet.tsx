import { useState } from 'react';
import { Activity, Check, FileText, Play, RefreshCw, Square } from 'lucide-react';
import { Sheet } from './controls';
import { chooseDiagnosticConfig, send, snapshot } from './host';
import type { Command, State } from './host';
import './diagnostics.css';

const time = (n?:number|null) => n ? new Date(n).toLocaleString('zh-CN', {hour12:false}) : '未采集';
const number = (n?:number|null, unit='') => typeof n === 'number' ? `${Math.round(n*100)/100}${unit}` : '未采集';
const phases:Record<string,string> = {stopped:'未采集',checking:'正在检查配置',starting:'正在启动',running:'正在采集',stopping:'正在收尾',
  needs_configuration:'等待诊断配置',configuration_ambiguous:'请选择诊断配置',configuration_error:'配置暂不可用',error:'采集未完成'};
const stages:Record<string,string> = {controller_produced:'主控已接受操作',controller_sent:'主控已发送',host_received:'被控已接收',
  system_injected:'被控系统已执行',result:'阶段已更新',capture:'已采集',encode:'已编码',decode:'已解码',present:'已返回首帧',failed:'操作未完成',cancelled:'操作已取消'};
const actions:Record<string,string> = {connect:'连接',reconnect:'重连',disconnect:'断开',focus:'返回远控',quality:'画质调整',
  ime_composition:'文本输入模式',clipboard_transfer:'剪贴板传输',file_transfer:'文件传输'};
const reasons:Record<string,string> = {viewer_path_permissions:'查看器组件路径或权限异常',viewer_missing:'查看器组件缺失',viewer_launch_failed:'查看器启动失败',
  authorization_code:'授权码未被接受',authorization_failed:'授权未完成',connection_timeout:'连接等待超时',decode_failed:'解码未完成',
  media_failed:'远程画面或媒体中断',service_unavailable:'服务暂不可用',operation_failed:'操作未完成'};

export function DiagnosticsSheet({state,close,reduced}: {state:State;close:()=>void;reduced:boolean}) {
  const d=state.diagnostics!;
  const [pending,setPending]=useState(false),[error,setError]=useState(''),[notice,setNotice]=useState('');
  const [url,setUrl]=useState('');
  const busy=pending || d.busy;
  async function act(command:Command) {
    setPending(true);setError('');setNotice('');
    try {
      const ok=await send(command);
      if(!ok) setError(snapshot()?.error || '操作未完成，请查看诊断状态。');
      else if(command.action==='diagnostics.notification') {setUrl('');setNotice(command.url?'通知地址已保存':'通知已关闭');}
    } catch {setError('诊断操作未完成，请重试。');} finally {setPending(false);}
  }
  async function choose() {
    setPending(true);setError('');
    try {await chooseDiagnosticConfig();} catch(e) {setError(e instanceof Error?e.message:'无法读取诊断配置');}
    finally {setPending(false);}
  }
  const current=d.current, input=current?.input, media=current?.media;
  const services=d.ime?.processes?.filter(p=>['fcitx','fcitx5','ibus-daemon'].includes(p.process)) ?? [];
  const events=(d.events??[]).filter(e=>e.kind==='operation_stage').slice(-14).reverse();
  return <Sheet title="诊断与日志" dismiss={close} reduced={reduced} compact={false}>
    <div className="diagnostics-panel">
      <div className="diagnostics-status" role="status"><Activity size={21} aria-hidden="true"/><div>
        <strong>{phases[d.phase] ?? '诊断状态待确认'}</strong>
        <p>{d.active ? (d.mode==='detail'?'详细诊断 · 最多120秒':'低频摘要 · 约每秒更新') : '查看连接过程、上报状态和本机输入法信息'}</p>
      </div></div>
      <div className="diagnostics-actions">
        {d.active ? <button className="pill secondary" disabled={busy} onClick={()=>void act({action:'diagnostics.stop'})}><Square size={16}/>停止采集</button> : <>
          <button className="pill primary" disabled={busy || !d.available} onClick={()=>void act({action:'diagnostics.start',mode:'summary'})}><Play size={16}/>启用诊断</button>
          <button className="pill secondary" disabled={busy || !d.available} onClick={()=>void act({action:'diagnostics.start',mode:'detail'})}>详细诊断120秒</button>
        </>}
      </div>
      <p className="inline-note">{d.lifecycle}</p>
      {(error || d.error) && <p className="error-note" role="alert">{error || d.error}</p>}
      {notice && <p role="status" className="inline-note">{notice}</p>}
      <section aria-label="诊断传输状态"><h3>采集与上报</h3><dl className="diagnostics-grid">
        <dt>当前版本</dt><dd>{state.update?.current || '未采集'}</dd>
        <dt>本端最近采集</dt><dd>{time(d.observedAt)}</dd>
        <dt>最近上报确认</dt><dd>{time(d.lastAckAt)}</dd>
        <dt>已确认批次</dt><dd>{number(d.batches)}</dd>
        {(['host','controller'] as const).map(role=><div className="diagnostics-pair" key={role}>
          <dt>{role==='host'?'被控端':'主控端'}最近到达</dt><dd>{time(d.roles?.[role]?.last_received_at_ms)}{d.roles?.[role]?.version ? ` · ${d.roles[role].version}`:''}</dd>
        </div>)}
      </dl><p className="inline-note">上报确认仅表示诊断到达，不代表远程连接或输入执行成功。</p></section>
      {!d.configured && <div className="diagnostics-config"><p>启用时会复用本次已使用的私有诊断配置。</p><div className="diagnostics-actions">
        <button className="pill secondary" disabled={busy || d.active} onClick={()=>void act({action:'diagnostics.refresh'})}><RefreshCw size={16}/>重新检查</button>
        <button className="pill secondary" disabled={busy || d.active} onClick={()=>void choose()}>选择已有配置</button>
      </div></div>}
      <section><h3>连接过程</h3><dl className="diagnostics-grid">
        <dt>授权阶段</dt><dd>{({idle:'空闲',authorizing:'正在请求授权',waiting_host:'等待被控确认',authorized:'授权已确认',connected:'已连接',cancelled:'已取消',failed:'授权未完成'} as Record<string,string>)[current?.account_phase??''] || '未采集'}</dd>
        <dt>画面状态</dt><dd>{current?.rendered ? '已观察到首帧' : current?.session_phase==='connecting'?'正在连接':current?.session_phase==='failed'?'未完成连接':'未观察到当前画面'}</dd>
        <dt>被控输入接收 / 执行</dt><dd>{number(input?.host_received_count)} / {number(input?.system_injected_count)}</dd>
        <dt>呈现 / 解码</dt><dd>{number(media?.render_fps,' fps')} / {number(media?.decoded_fps,' fps')}</dd>
        <dt>最近解码距采样</dt><dd>{number(media?.last_decoded_age_ms,' ms')}</dd>
      </dl><p className="inline-note">呈现计数不是屏幕实际内容帧率；缺少关联的输入执行与返图耗时显示未采集。</p>
      {!!current?.error_code && <p className="error-note">{reasons[current.error_code] || '操作失败，详细原因未采集'}</p>}
      <details><summary><FileText size={16} aria-hidden="true"/>最近操作日志</summary>
        {events.length ? <ol className="diagnostics-events">{events.map((e,i)=><li key={`${e.operation_id}-${e.observed_at_ms}-${i}`}>
          <time>{time(e.observed_at_ms)}</time><strong>{actions[e.action??''] || '连接状态'} · {stages[e.stage??''] || '阶段更新'}</strong>
          {e.error_code && <span>{reasons[e.error_code] || '未分类错误'}</span>}
          <small>操作 {e.operation_id || '未关联'} · 会话 {e.session_id || '尚未建立'}</small>
        </li>)}</ol> : <p className="inline-note">尚无连接操作记录。</p>}
      </details></section>
      <section><h3>中文输入检查</h3><p className="inline-note">只读取本机输入法和启动环境，不读取键入内容，不切换输入法。</p>
        <button className="pill secondary" disabled={busy || d.imeBusy} onClick={()=>void act({action:'diagnostics.ime'})}>{d.imeBusy?'正在检查…':'检查本机输入法'}</button>
        {d.ime && <div className="diagnostics-ime"><p>{services.length?`已观察到 ${services.map(p=>p.process).join('、')}`:'未观察到 Fcitx 或 IBus 输入法进程'}。这不代表普通拼音输入已通过。</p>
          {services.length===0 && <p className="inline-note">请先从系统输入源菜单选择已有中文输入法，在本机应用确认能输入中文，再回远控验证。</p>}
          <details><summary>检查详情</summary><pre>{JSON.stringify(d.ime,null,2)}</pre></details>
        </div>}
      </section>
      <section><h3>自动分析通知</h3><p className="inline-note">{d.notificationConfigured ? `通知地址已保存 · ${d.notification?.phase==='sent'?'服务已确认发送':'尚无发送确认'}`:'自动分析通知未连接'}</p>
        <details><summary>可选通知设置</summary><p className="inline-note">从本次个人诊断的Orca卡片复制URL，粘贴到这里；不配置仍可正常采集。</p>
          <form onSubmit={e=>{e.preventDefault();void act({action:'diagnostics.notification',url:url.trim()});}}>
            <label htmlFor="diagnostics-webhook">Orca通知URL</label>
            <input id="diagnostics-webhook" type="password" value={url} onChange={e=>setUrl(e.target.value)} autoComplete="off" spellCheck={false}/>
            <div className="diagnostics-actions"><button className="pill secondary" disabled={busy || !url.trim()} type="submit"><Check size={16}/>保存通知设置</button>
              {d.notificationConfigured && <button className="pill secondary" disabled={busy} type="button" onClick={()=>void act({action:'diagnostics.notification',url:''})}>关闭通知</button>}
            </div>
          </form>
        </details>
      </section>
    </div>
  </Sheet>;
}
