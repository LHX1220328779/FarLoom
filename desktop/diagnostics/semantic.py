"""Strict semantic summaries; never forward raw commands or input contents."""
import collections
import math
import re

TOKEN=re.compile(r'^[A-Za-z0-9_.:-]{1,128}$')
ACTIONS={'connect','reconnect','disconnect','focus','quality','mouse_button','drag','wheel','key','chord',
         'ime_composition','text_commit','file_transfer','clipboard_transfer'}
STAGES={'controller_produced','controller_sent','host_received','system_injected','result','capture','encode','decode','present','failed','cancelled'}
SOURCES={'core','controller','viewer','host'}
SERVICE_PHASES={'unconfigured','checking','ready','error'}
SERVICE_STAGES={'configuration','capabilities','identity','register','presence'}
SERVICE_ERRORS={'','configuration_failed','dns_failed','connect_failed','request_timeout','tls_failed',
                'certificate_failed','ca_failed','protocol_mismatch','identity_rejected','authorization_failed',
                'rate_limited','service_unavailable','initialization_failed'}
ERRORS={'viewer_path_permissions','viewer_missing','viewer_start_failed','connection_failed','connection_incomplete',
        'code_unavailable','host_offline','grant_expired','directory_unavailable','timeout','input_stall','media_stall','unknown',
        'viewer_launch_failed','authorization_code','authorization_failed','connection_timeout','decode_failed','media_failed',
        'service_unavailable','operation_failed'}
MEDIA={'sample_sequence','render_fps','decoded_fps','rendered_frames','submitted_decode_units','mailbox_dropped_frames',
       'sample_duration_ms','last_decoded_age_ms','network_drop_pct','decode_us','encode_us','capture_us','present_us',
       'queue_us','control_rtt_ms','actual_bps','width','height','fps','physical_scanout_fps','unique_content_fps','actual_visible_content_fps',
       'paint_calls','texture_redraws'}
INPUT={'produced_count','sent_count','send_failed_count','host_received_count','system_injected_count','release_count',
       'mouse_button_count','move_count','drag_count','wheel_count','key_count','chord_count','ime_composition_count',
       'text_commit_count','focused','enabled','held','delivery_confirmed','text_mode'}
ALIASES={'account.connect':'connect','account.disconnect':'disconnect','session.disconnect':'disconnect',
         'session.resume':'reconnect','session.focus':'focus','quality.apply':'quality',
         'session.text':'text_commit','clipboard.send':'clipboard_transfer','file.transfer':'file_transfer'}


def token(value):
    return value if isinstance(value,str) and TOKEN.fullmatch(value) else None


def numbers(value,allowed):
    if not isinstance(value,dict):return {}
    return {k:v for k,v in value.items() if k in allowed and
            (v is None or isinstance(v,(bool,int)) or isinstance(v,float) and math.isfinite(v))}


def event(value):
    if not isinstance(value,dict):return None
    kind=value.get('kind')
    if kind is None:kind='operation_stage' if 'action' in value else 'diagnostic_snapshot'
    if kind not in ('operation_stage','diagnostic_snapshot'):return None
    result={'kind':kind,'source':value.get('source') if value.get('source') in SOURCES else 'core',
            'session_id':token(value.get('session_id')),'operation_id':token(value.get('operation_id'))}
    if kind=='operation_stage':
        action=ALIASES.get(value.get('action'),value.get('action'))
        if action not in ACTIONS:return None
        stage=value.get('stage','controller_produced')
        if stage not in STAGES:return None
        result.update(action=action,stage=stage,operation_id=token(value.get('operation_id')))
        for key in ('linked_operation_id','frame_id'):
            if key in value:result[key]=token(value[key])
        result.update(numbers(value,{'count','bytes','characters','duration_us','queue_us','sequence','control_id','monotonic_us','ok'}))
    if value.get('error_code'):result['error_code']=value['error_code'] if value['error_code'] in ERRORS else 'unknown'
    for key in ('account_phase','session_phase','phase'):
        if token(value.get(key)):result[key]=value[key]
    result.update(numbers(value,{'failed','rendered','host_ready','monotonic_us'}))
    if kind=='diagnostic_snapshot':
        for key,allowed in (('servicePhase',SERVICE_PHASES),('serviceStage',SERVICE_STAGES),('serviceErrorCode',SERVICE_ERRORS)):
            if isinstance(value.get(key),str) and value[key] in allowed:result[key]=value[key]
        result['media']=numbers(value.get('media'),MEDIA)
        result['input']=numbers(value.get('input'),INPUT)
    return result


class Summary:
    def __init__(self):
        self.counts=collections.Counter();self.latest={};self.last_session=None
        self.observed_stages=set();self.rejected=0;self.total=0

    def add(self,row):
        self.total+=1
        if row.get('session_id'):self.last_session=row['session_id']
        if row['kind']=='operation_stage':
            self.counts[row['action']+':'+row['stage']]+=row.get('count',1)
            self.observed_stages.add(row['stage'])
        else:self.latest[row['source']]=row

    def snapshot(self):
        counts=[{'action':key.split(':',1)[0],'stage':key.split(':',1)[1],'count':count} for key,count in self.counts.items()]
        return {'session_id':self.last_session,'events_seen':self.total,'rejected_records':self.rejected,
                'counts':counts,'latest':dict(self.latest),'observed_stages':sorted(self.observed_stages),
                'arbitrary_application_result':None,'linked_response_frame':None}
