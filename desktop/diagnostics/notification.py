"""One bounded asynchronous bridge to the user-configured Orca event URL."""
import datetime
import json
from pathlib import Path
import queue
import threading
import time
from urllib.error import HTTPError
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler,ProxyHandler,Request,build_opener
from common import save

KINDS={'session_started','connection_failed','viewer_launch_failed','input_stall','media_stall',
       'collector_stale','diagnostics_ready','session_summary'}


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self,*args,**kwargs):return None


class Notifier:
    def __init__(self,config,role,version,output):
        self.role=role;self.version=version;self.output=Path(output);self.url=None
        self.config=Path(config) if config else None;self.config_stamp=None
        self.state={'configured':False,'phase':'not_configured','sent':0,'last_sent_at_ms':None,'last_error':None}
        self.lock=threading.Lock();self.stop=threading.Event();self.queue=queue.Queue(maxsize=16)
        self.seen=set();self.thread=None
        self.refresh()
        if self.config:
            self.thread=threading.Thread(target=self.send_loop,daemon=True);self.thread.start()

    def refresh(self):
        if self.config:
            try:
                info=self.config.stat();stamp=(info.st_ino,info.st_mtime_ns,info.st_size)
                if stamp==self.config_stamp:return False
                value=json.loads(self.config.read_text()).get('webhook_url','')
                if value:
                    parsed=urlsplit(value)
                    if parsed.scheme not in ('https','http') or not parsed.hostname or parsed.username or parsed.password or parsed.fragment:raise ValueError()
                self.config_stamp=stamp;changed=(self.url or '')!=value;self.url=value or None
                if changed:self.seen.clear()
                with self.lock:self.state.update(configured=bool(value),phase='ready' if value else 'not_configured',last_error=None)
                return changed
            except FileNotFoundError:
                self.url=None
                with self.lock:self.state.update(configured=False,phase='not_configured')
            except (OSError,ValueError,TypeError):
                self.url=None
                with self.lock:self.state.update(configured=False,phase='configuration_error',last_error='notification_configuration_error')
        return False

    def snapshot(self):
        with self.lock:return dict(self.state)

    def recover(self,session):
        self.seen={key for key in self.seen if key[0]!=session}

    def offer(self,kind,session,reason,metrics=None):
        if kind not in KINDS:return
        key=(session,kind,reason)
        if key in self.seen:return
        self.seen.add(key)
        if len(self.seen)>256:self.seen={key}
        # reason comes from fixed semantic/UI categories, never raw error text.
        summary={'code':reason,**(metrics or {})}
        payload={'application':'farloom','kind':kind,'session':session or 'diagnostic-session',
                 'role':self.role if self.role in ('controller','host','receiver') else 'controller',
                 'version':self.version,'summary':json.dumps(summary,separators=(',',':'))[:512],
                 'observed_at':datetime.datetime.now(datetime.timezone.utc).isoformat()}
        save(self.output/'notification-latest.json',{'payload':payload,'configured':bool(self.url)})
        if self.url:
            try:self.queue.put_nowait(payload)
            except queue.Full:
                with self.lock:self.state['last_error']='notification_queue_full'

    def send_loop(self):
        opener=build_opener(ProxyHandler({}),NoRedirect())
        while not self.stop.is_set() or not self.queue.empty():
            try:payload=self.queue.get(timeout=.1)
            except queue.Empty:continue
            url=self.url
            if not url:continue
            request=Request(url,data=json.dumps(payload,separators=(',',':')).encode(),method='POST',
                            headers={'Content-Type':'application/json'})
            try:
                with opener.open(request,timeout=2) as response:response.read(1024)
                with self.lock:self.state.update(phase='sent',sent=self.state['sent']+1,last_sent_at_ms=int(time.time()*1000),last_error=None)
            except Exception as error:
                code='notification_http_'+str(error.code) if isinstance(error,HTTPError) else 'notification_delivery_failed'
                with self.lock:self.state.update(phase='delivery_error',last_error=code)

    def close(self):
        deadline=time.monotonic()+2
        while not self.queue.empty() and time.monotonic()<deadline:time.sleep(.02)
        while True:
            try:self.queue.get_nowait()
            except queue.Empty:break
        self.stop.set()
        if self.thread:self.thread.join(timeout=3)
