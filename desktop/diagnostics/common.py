"""Small read-only diagnostic schema. Never forward arbitrary product text."""
import hashlib
import json
import math
import re
import time
from pathlib import Path

LIMIT = 65536
SCHEMA = 1


def clock():
    return {'utc_ns': time.time_ns(), 'monotonic_ns': time.monotonic_ns()}


def save(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_suffix(path.suffix + '.tmp')
    temp.write_text(json.dumps(data, ensure_ascii=False, separators=(',', ':')) + '\n')
    temp.replace(path)


def append(path, data):
    path = Path(path)
    if path.exists() and path.stat().st_size > 32 * 1024 * 1024:
        path.replace(path.with_suffix(path.suffix + '.previous'))
    with path.open('a') as stream:
        stream.write(json.dumps(data, ensure_ascii=False, separators=(',', ':')) + '\n')


def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(1024*1024), b''): h.update(block)
    return h.hexdigest()


def select(value, keys):
    return {key: value[key] for key in keys if key in value}


def clean(value, depth=0):
    """Second envelope filter. The collectors still build explicit allowlists."""
    if depth > 12: return None
    if isinstance(value, dict):
        return {k: clean(v, depth+1) for k,v in value.items()
                if isinstance(k,str) and not re.search(
                    r'password|authorization|token|secret|clipboard|key_text|input_text|caCertificate|tlsKey|cookie|credential|device_id|host_uuid', k, re.I)}
    if isinstance(value, list): return [clean(v,depth+1) for v in value[:256]]
    if isinstance(value, str): return value[:256]
    if isinstance(value, float): return value if math.isfinite(value) else None
    return value if value is None or isinstance(value,(bool,int)) else None


def native_line(line):
    prefixes = ('FARLOOM_TRANSPORT_OBSERVATION','FARLOOM_BITRATE_STATE','FARLOOM_BITRATE_HTTP','FARLOOM_BITRATE_WIRE')
    for prefix in prefixes:
        if not line.startswith(prefix+' '): continue
        try: value=json.loads(line[len(prefix)+1:])
        except ValueError: return None
        if prefix == 'FARLOOM_TRANSPORT_OBSERVATION':
            result=select(value,['delivery_state','core_received_age_us','transit_age_us','observed_us','clock','observed_clock'])
            feedback=value.get('feedback') or {}
            result['feedback']=select(feedback,['status','counter_epoch','control_rtt','video','network_loss_pct','received_socket_bps','available_capacity_bps'])
        elif prefix == 'FARLOOM_BITRATE_STATE':
            result=select(value,['active','available','appliedKbps','ceilingKbps','floorKbps','pending','phase','requested','observed_us'])
            result['confirmation']=select(value.get('confirmation') or {},[
                'actual_bps','actual_known','ceiling_bps','driver_status','encoder_epoch','kind','reason','revision','state','stream_epoch','applied_command'])
        elif prefix == 'FARLOOM_BITRATE_HTTP':
            result=select(value,['op','ok','started_us','ended_us','target_bps'])
            result['confirmation']=select(value.get('snapshot') or {},['actual_bps','actual_known','kind','reason','state','encoder_epoch','stream_epoch','driver_status'])
        else:
            result=select(value,['op','started_us','ended_us','request_id','connection_reused','deadline_elapsed','request_write_complete_us','response_complete_us'])
        return {'kind':'native_observation','source':prefix,'data':clean(result),**clock()}
    return None
