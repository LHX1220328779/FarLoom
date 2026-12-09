"""Standalone outbound diagnostic collector; product stays out of network IO."""
import argparse
from collections import deque
import json
import os
from pathlib import Path
import queue
import re
import resource
import secrets
import signal
import socket
import sqlite3
import ssl
import subprocess
import sys
import threading
import time
from urllib.error import HTTPError
from urllib.request import HTTPSHandler, HTTPRedirectHandler, ProxyHandler, Request, build_opener
from common import LIMIT, SCHEMA, append, clean, clock, digest, native_line, save
from configuration import ConfigurationError, prepare, tls_context
from semantic import Summary, event as semantic_event
from notification import Notifier

HERE=Path(__file__).resolve().parent


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self,*args,**kwargs):return None


def processes(cache):
    rows=[];units=os.sysconf('SC_CLK_TCK')
    for proc in Path('/proc').iterdir():
        if not proc.name.isdigit():continue
        try:
            if proc.stat().st_uid!=os.getuid():continue
            exe=Path(os.readlink(proc/'exe'))
            if exe.name not in ('farloom-workbench','farloom-noqt-viewer','sunshine'):continue
            if 'farloom' not in str(exe):continue
            stat=(proc/'stat').read_text().rsplit(')',1)[1].split();when=time.monotonic_ns()
            identity=str(proc.name)+':'+stat[19];ticks=int(stat[11])+int(stat[12])
            previous=cache.get(identity);cache[identity]=(ticks,when)
            cpu=(ticks-previous[0])/units/((when-previous[1])/1e9)*100 if previous and when>previous[1] else None
            if str(exe) not in cache:cache[str(exe)]=digest(exe)
            maps=(proc/'maps').read_text()
            args=(proc/'cmdline').read_bytes().split(b'\0')
            settings={}
            for arg in args:
                key,sep,value=arg.partition(b'=')
                if sep and key in (b'capture',b'output_name',b'encoder',b'min_log_level'):
                    text=value.decode(errors='replace')
                    if re.fullmatch(r'[A-Za-z0-9_.:-]{1,64}',text):settings[key.decode()]=text
            rows.append({'component':exe.name,'pid':int(proc.name),'start_ticks':int(stat[19]),
                'sha256':cache[str(exe)],'cpu_one_core_percent':cpu,
                'rss_kib':int((proc/'statm').read_text().split()[1])*os.sysconf('SC_PAGE_SIZE')//1024,
                'nvidia_encoder_library_loaded':'libnvidia-encode.so' in maps,
                'cuda_library_loaded':'libcuda.so' in maps,'settings':settings})
        except (OSError,ValueError,UnicodeError):continue
    return sorted(rows,key=lambda row:row['pid'])


def provider_config_state():
    root=Path(os.environ.get('XDG_CONFIG_HOME') or Path.home()/'.config')/'farloom'
    explicit=os.environ.get('FARLOOM_ACCOUNT_PROVIDER_CONFIG')
    options=[Path(explicit)] if explicit else [root/'account-provider.json',Path('/etc/farloom/account.json')]
    found=next((p for p in options if p.is_file()),None)
    if found is None:return {'file_present':False,'parse_ok':None,'last_network_check':None,'source':'local_expected_configuration_paths'}
    try:
        data=json.loads(found.read_text())
        return {'file_present':True,'parse_ok':True,'device_provider':data.get('providerKind')=='device',
                'https_origin':str(data.get('origin','')).startswith('https://'),
                'ca_present':bool(data.get('caCertificate')),'last_network_check':None,
                'source':'local_expected_configuration_file_not_product_acceptance'}
    except (OSError,ValueError):return {'file_present':True,'parse_ok':False,'last_network_check':None}


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--config',type=Path)
    parser.add_argument('--runtime',type=Path)
    parser.add_argument('--state-file',type=Path)
    parser.add_argument('--core-events',type=Path)
    parser.add_argument('--notification-config',type=Path)
    parser.add_argument('--inspect-config',action='store_true')
    parser.add_argument('--migrate-config',action='store_true')
    parser.add_argument('--destination',type=Path)
    parser.add_argument('--mode',choices=('summary','detail'),default='summary')
    parser.add_argument('--duration-seconds',type=int,default=21600)
    parser.add_argument('--with-ui',action='store_true')
    args=parser.parse_args();os.umask(0o077)
    try:
        cfg,configuration_source=prepare(args.config,args.migrate_config,args.destination)
    except ConfigurationError as error:
        state={'schema':1,'ready':False,'phase':error.code if error.code in ('needs_configuration','configuration_ambiguous') else 'configuration_error',
               'error':error.code,'message':error.code,'mode':args.mode,'observed_at_ms':int(time.time()*1000),
               'sample':clock(),'last_ack_at_ms':None,'batches':0,
               'roles':{r:{'last_received_at_ms':None,'version':None,'known':False} for r in ('host','controller')},
               'summary':{},'detail_until':None,'notification':{'configured':False,'phase':'not_configured'}}
        if args.state_file:save(args.state_file,state)
        print(json.dumps(state,ensure_ascii=False));return 2
    if args.inspect_config or args.migrate_config:
        print(json.dumps({'schema':1,'ready':True,'phase':'ready','source':configuration_source,'role':cfg['role'],
                          'private_configuration_ready':True},ensure_ascii=False));return 0
    if args.runtime is None or args.state_file is None:parser.error('--runtime and --state-file are required')
    if not 1<=args.duration_seconds<=(120 if args.mode=='detail' else 21600):parser.error('duration is outside the selected mode limit')
    role=cfg['role'];run=cfg['run']
    manifest_path=args.runtime/'manifest.json'
    try:
        manifest=json.loads(manifest_path.read_text())
        runtime={'version':manifest.get('version'),'revision':manifest.get('development_revision'),
                 'manifest_sha256':digest(manifest_path)}
    except (OSError,ValueError):runtime={'version':None,'revision':None,'manifest_sha256':None}
    stream=secrets.token_hex(8)
    base=args.state_file.parent/'streams'
    out=base/(role+'-'+stream);out.mkdir(parents=True,exist_ok=False)
    stop=threading.Event();sender_stop=threading.Event();changed=threading.Event();incoming=queue.Queue(maxsize=256)
    queue_lock=threading.Lock();status_lock=threading.Lock()
    db=sqlite3.connect(out/'spool.sqlite',check_same_thread=False)
    db.execute('create table spool(sequence integer primary key,created_ns integer,payload text)');db.commit()
    transport={'acked_sequence':0,'sent_batches':0,'sent_bytes':0,'queued_batches':0,'dropped_batches':0,
               'dropped_events':0,'send_errors':0,'last_error':None,'last_ack':None,'last_rtt_ms':None,
               'last_queue_age_ms':None,'last_server_processing_ms':None,'retransmissions':0}
    context=tls_context(cfg)
    opener=build_opener(ProxyHandler({}),HTTPSHandler(context=context),NoRedirect())
    expiry=time.monotonic()+args.duration_seconds
    initial_cpu=time.process_time();initial_wall=time.monotonic()
    latest_ui={'available':False};latest_native={};version_cache={};previous_pids=[]
    event_sequence=0;batch_sequence=0;pending=[]
    ui=None;file_handles=[]
    semantic=Summary()
    notifier=Notifier(args.notification_config,role,runtime.get('version'),out)
    detail_until=int((time.time()+args.duration_seconds)*1000) if args.mode=='detail' else None
    receiver_observation={};last_summary={};ready_notified=False;transport_stale=False
    last_phase={};semantic_budget=96 if args.mode=='detail' else 16
    event_budget=120 if args.mode=='detail' else 48
    semantic_emitted=0;semantic_aggregated=0

    def status(phase='running'):
        with status_lock:delivery=dict(transport)
        roles={r:{'last_received_at_ms':None,'version':None,'known':False} for r in ('host','controller')}
        if role in roles and receiver_observation.get('utc_ns'):
            roles[role]={'last_received_at_ms':receiver_observation['utc_ns']/1e6,
                         'version':runtime.get('version'),'known':True}
        value={'schema':1,'phase':phase,'observed_at_ms':int(time.time()*1000),'sample':clock(),
            'last_ack_at_ms':delivery['last_ack']['utc_ns']/1e6 if delivery.get('last_ack') else None,
            'batches':delivery['sent_batches'],'message':phase,'error':delivery.get('last_error'),
            'mode':args.mode,'detail_until':detail_until,'remaining_seconds':max(0,expiry-time.monotonic()),
            'roles':roles,'runtime':runtime,'role':role,'stream':stream,'summary':last_summary,
            'delivery':delivery,'notification':notifier.snapshot(),'configuration_source':configuration_source,
            'coverage':{'core_semantics_observed':semantic.total>0,
                'host_received_observed':'host_received' in semantic.observed_stages,
                'system_injected_observed':'system_injected' in semantic.observed_stages,
                'response_frame_linked':False,'arbitrary_application_result':False,
                'actual_visible_content_fps':False,'cross_machine_one_way_latency':False}}
        save(args.state_file,value)

    status('starting')

    def event(kind,**fields):
        nonlocal event_sequence
        event_sequence+=1
        row=clean({'event_sequence':event_sequence,'kind':kind,**clock(),**fields})
        append(out/'events.jsonl',row);pending.append(row)
        return row

    def queue_event(row):
        try:incoming.put_nowait(row);changed.set()
        except queue.Full:
            with status_lock:transport['dropped_events']+=1

    def read_ui(child):
        for line in child.stdout:
            if stop.is_set():break
            try:queue_event(json.loads(line))
            except ValueError:pass

    def send_loop():
        last_try=0
        while not sender_stop.is_set():
            with queue_lock:row=db.execute('select sequence,created_ns,payload from spool order by sequence limit 1').fetchone()
            if not row:changed.wait(.1);changed.clear();continue
            seq,created,text=row;packet=json.loads(text)
            with status_lock:
                packet['sender']['delivery']=dict(transport)
                packet['sender']['queue_age_ms']=(time.monotonic_ns()-created)/1e6
                recent=[v for v in packet.get('events',[]) if isinstance(v.get('monotonic_ns'),int)]
                packet['sender']['oldest_event_to_send_ms']=(time.monotonic_ns()-min(v['monotonic_ns'] for v in recent))/1e6 if recent else None
            data=json.dumps(packet,separators=(',',':')).encode()
            request=Request(cfg['endpoint']+'/v1/batches',data=data,method='POST',
                            headers={'Content-Type':'application/json','Authorization':'Bearer '+cfg['token']})
            began=time.monotonic_ns();last_try=time.monotonic()
            try:
                with opener.open(request,timeout=2) as response:
                    ack=json.loads(response.read(4096))
                if ack.get('ack')!=seq:raise ValueError('ack_mismatch')
                ended=time.monotonic_ns()
                with queue_lock:db.execute('delete from spool where sequence=?',(seq,));db.commit()
                with status_lock:
                    transport.update(acked_sequence=seq,sent_batches=transport['sent_batches']+1,
                       sent_bytes=transport['sent_bytes']+len(data),last_error=None,last_ack=clock(),
                       last_rtt_ms=(ended-began)/1e6,last_queue_age_ms=(began-created)/1e6,
                       last_server_processing_ms=ack.get('server_processing_ms'))
                    receiver_observation.clear();receiver_observation.update(ack.get('received') or {})
                append(out/'acknowledgements.jsonl',{'sequence':seq,'rtt_ms':(ended-began)/1e6,
                    'queue_age_ms':(began-created)/1e6,'received':ack.get('received'),**clock()})
            except Exception as error:
                with status_lock:
                    transport['send_errors']+=1;transport['retransmissions']+=1
                    transport['last_error']=type(error).__name__+(':'+str(error.code) if isinstance(error,HTTPError) else '')
                append(out/'delivery-errors.jsonl',{'sequence':seq,'error_type':type(error).__name__,
                    'status':error.code if isinstance(error,HTTPError) else None,**clock()})
                sender_stop.wait(1)

    def collect_raw(path,offset,core=False):
        if path is None:return offset
        if not path.exists():return offset
        with path.open('rb') as handle:
            if path.stat().st_size<offset:offset=0
            handle.seek(offset);data=handle.read(128*1024)
            last=data.rfind(b'\n')
            if last<0:return offset
            for line in data[:last].splitlines():
                text=line.decode(errors='replace')
                parsed=native_line(text)
                if parsed is None and core and len(line)<=8192:
                    try:parsed=semantic_event(json.loads(text))
                    except (ValueError,TypeError):parsed=None
                    if parsed is None:semantic.rejected+=1
                if parsed:queue_event(parsed)
            return offset+last+1

    def stop_request(*unused):stop.set()
    signal.signal(signal.SIGTERM,stop_request);signal.signal(signal.SIGINT,stop_request)
    raw_path=None;raw_offset=0;core_offset=0;core_identity=None
    if cfg.get('native_log'):
        raw_path=Path(cfg['native_log']);raw_offset=raw_path.stat().st_size if raw_path.exists() else 0
    if args.with_ui:
        err=(out/'ui-probe-errors.log').open('wb');file_handles.append(err)
        ui=subprocess.Popen(['/usr/bin/python3','-B',str(HERE/'ui_probe.py')],stdout=subprocess.PIPE,stderr=err,text=True)
        threading.Thread(target=read_ui,args=(ui,),daemon=True).start()
    sender=threading.Thread(target=send_loop,daemon=True);sender.start()
    event('collector_started',role=role,product_launched=False,native_trace='core_allowlisted_events',
          missing_fields=['host_input_delivery_until_instrumented','actual_visible_content_fps','physical_scanout_fps','application_business_result'])
    print('诊断采集已启动；本地记录 '+str(out),flush=True)
    next_sample=next_send=0;rows=[]
    while not stop.is_set() and time.monotonic()<expiry:
        now=time.monotonic()
        while True:
            try:row=incoming.get_nowait()
            except queue.Empty:break
            kind=row.pop('kind','observation')
            if kind=='ui_state_change':latest_ui=row.get('state',{})
            if kind=='native_observation':latest_native[row.get('source','unknown')]=row.get('data',{})
            if kind in ('operation_stage','diagnostic_snapshot'):
                row['kind']=kind;semantic.add(row)
                session=row.get('session_id')
                if kind=='diagnostic_snapshot':
                    phase=row.get('session_phase',row.get('phase'))
                    if row.get('rendered') is True or phase in ('streaming','connected'):
                        if last_phase.get(session) not in ('streaming','connected'):
                            notifier.recover(session);notifier.offer('session_started',session,'streaming_observed')
                    last_phase[session]=phase
                reason=row.get('error_code')
                if row.get('stage')=='failed' or row.get('failed') is True:
                    reason=reason or 'unknown'
                    notice='viewer_launch_failed' if reason in ('viewer_path_permissions','viewer_missing','viewer_start_failed','viewer_launch_failed') else reason if reason in ('input_stall','media_stall') else 'connection_failed'
                    notifier.offer(notice,session or row.get('operation_id') or stream,reason)
                if semantic_emitted>=semantic_budget:
                    semantic_aggregated+=1
                    continue
                semantic_emitted+=1;row.pop('kind',None)
            event(kind,**row)
            if kind in ('ui_error','ui_semantic','ui_state_change'):next_send=min(next_send,now+.1)
        if now>=next_sample:
            rows=processes(version_cache);pids=[(r['pid'],r['start_ticks'],r['component']) for r in rows]
            if pids!=previous_pids:event('process_change',processes=rows);previous_pids=pids
            raw_offset=collect_raw(raw_path,raw_offset);next_sample=now+1
            if args.core_events:
                try:
                    info=args.core_events.stat();identity=(info.st_dev,info.st_ino)
                    if identity!=core_identity:core_offset=0;core_identity=identity
                except OSError:pass
                core_offset=collect_raw(args.core_events,core_offset,True)
        if now>=next_send:
            batch_sequence+=1
            summary={'processes':rows,'ui':latest_ui,'native':latest_native,
                'collection_mode':'software_managed_core_events','runtime':runtime,'semantic':semantic.snapshot(),
                'semantic_aggregated':semantic_aggregated,
                'device_service_configuration':provider_config_state(),
                'actual_visible_content_fps':None,'host_input_received':None,'host_input_desktop_execution':None,
                'native_ui_command_execution':None,'source_to_receiver_one_way_ms':None,
                'overhead':{'collector_cpu_seconds':time.process_time()-initial_cpu,
                 'collector_wall_seconds':now-initial_wall,'collector_max_rss_kib':resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,
                 'ui_cpu_seconds':ui_cpu(ui),'ui_note':'Separate helper; read-only AT-SPI at 1Hz, no screenshots or key text'},
                'limitations':'Loaded libraries support backend identity but do not prove encoder use; native confirmation is separate. UI accessibility is observed state, not command completion.'}
            last_summary=summary
            packet={'schema':SCHEMA,'run':run,'role':role,'stream':stream,'sequence':batch_sequence,
                    'sample':clock(),'events':pending[:event_budget],'summary':clean(summary),
                    'sender':{'software':'farloom-inapp-diagnostics-1','ui_available':latest_ui.get('available',False)}}
            if len(pending)>event_budget:
                with status_lock:transport['dropped_events']+=len(pending)-event_budget
            pending.clear();text=json.dumps(packet,separators=(',',':'))
            if len(text.encode())>LIMIT-8192:packet['events']=[];text=json.dumps(packet,separators=(',',':'))
            with queue_lock:
                db.execute('insert into spool values(?,?,?)',(batch_sequence,time.monotonic_ns(),text))
                count=db.execute('select count(*) from spool').fetchone()[0]
                if count>600:
                    db.execute('delete from spool where sequence in (select sequence from spool order by sequence limit ?)',(count-600,))
                    with status_lock:transport['dropped_batches']+=count-600
                db.commit()
            with status_lock:transport['queued_batches']=min(count,600);save(out/'sender-latest.json',{'run':run,'role':role,'stream':stream,**transport,**clock()})
            changed.set();next_send=now+1;semantic_emitted=0
            if notifier.refresh():ready_notified=False
            if transport.get('last_ack') and not ready_notified:
                notifier.offer('diagnostics_ready',semantic.last_session or stream,'upload_acknowledged')
                ready_notified=True
            ack=transport.get('last_ack')
            stale=ack is not None and time.monotonic_ns()-ack['monotonic_ns']>5_000_000_000
            if stale and not transport_stale:notifier.offer('collector_stale',semantic.last_session or stream,'upload_ack_stale')
            if transport_stale and not stale:notifier.recover(semantic.last_session or stream)
            transport_stale=stale
            status()
        stop.wait(.05)
    # A normal stop adds a final batch and gives the independent sender a brief drain.
    event('collector_stopped',application_controlled=False)
    batch_sequence+=1
    final={'schema':SCHEMA,'run':run,'role':role,'stream':stream,'sequence':batch_sequence,
           'sample':clock(),'events':pending[:event_budget],'summary':{'collector_stopped':True,'processes':rows},'sender':{'software':'farloom-inapp-diagnostics-1'}}
    with queue_lock:db.execute('insert into spool values(?,?,?)',(batch_sequence,time.monotonic_ns(),json.dumps(final)));db.commit()
    # Sender also gets the final record on a normal application-requested stop.
    changed.set();deadline=time.monotonic()+3
    while time.monotonic()<deadline:
        with queue_lock:remaining=db.execute('select count(*) from spool').fetchone()[0]
        if not remaining:break
        time.sleep(.05)
    stop.set();sender_stop.set();changed.set();sender.join(timeout=4)
    if ui:
        ui.terminate()
        try:ui.wait(timeout=2)
        except subprocess.TimeoutExpired:ui.kill();ui.wait()
    with queue_lock:remaining=db.execute('select count(*) from spool').fetchone()[0]
    notifier.offer('session_summary',semantic.last_session or stream,'diagnostics_stopped',{'semantic_events':semantic.total,'pending_batches':remaining})
    notifier.close();status('stopped')
    save(out/'stopped.json',{'role':role,'stream':stream,'pending_batches':remaining,'sender_thread_stopped':not sender.is_alive(),
          'ui_stopped':ui is None or ui.poll() is not None,'application_controlled':False,
          'cpu_seconds':time.process_time()-initial_cpu,'wall_seconds':time.monotonic()-initial_wall,**clock()})
    db.close()
    for handle in file_handles:handle.close()
    print('诊断采集已停止；未停止既有用户服务。待补传批次 '+str(remaining),flush=True)
    return 0


def ui_cpu(child):
    if child is None:return None
    try:
        fields=Path('/proc',str(child.pid),'stat').read_text().rsplit(')',1)[1].split()
        return (int(fields[11])+int(fields[12]))/os.sysconf('SC_CLK_TCK')
    except (OSError,ValueError):return None


if __name__=='__main__':raise SystemExit(main())
