//! Normal-session adaptive bitrate. Bound video traffic against the configured
//! budget independently of FEC/ACK pressure. Neither measures path capacity.
use super::Session;
use serde_json::{json, Value};
use std::io::Write;
use std::net::{IpAddr, SocketAddr};
use std::{sync::{Arc, Mutex, atomic::{AtomicBool, Ordering}}, thread::{self, JoinHandle}, time::Instant};

fn counter(v: &Value) -> Option<u64> { v.as_str()?.parse().ok() }
fn monotonic_us() -> u64 {
    let mut t = libc::timespec { tv_sec: 0, tv_nsec: 0 };
    if unsafe { libc::clock_gettime(libc::CLOCK_MONOTONIC, &mut t) } == 0 {
        t.tv_sec as u64 * 1_000_000 + t.tv_nsec as u64 / 1000
    } else { 0 }
}
#[derive(Clone)]
struct Host {
    raw: Value, stream: String, epoch: u64, revision: u64, command: u64,
    applied: u64, actual: Option<u64>, ceiling: u64, supported: bool, state: String,
}
impl Host {
    fn parse(v: &Value) -> Option<Self> {
        if v["version"] != 1 { return None; }
        Some(Self {raw:v.clone(),stream:v["stream_epoch"].as_str()?.into(),epoch:counter(&v["encoder_epoch"])?,
            revision:counter(&v["revision"])?,command:counter(&v["command"])?,applied:counter(&v["applied_command"])?,
            actual:if v["actual_known"]==true {v["actual_bps"].as_u64().filter(|v|*v>0)} else {None},
            ceiling:v["ceiling_bps"].as_u64()?,supported:v["kind"]=="encoder_applied" && v["control_version"]==1,
            state:v["state"].as_str()?.into()})
    }
}
struct Pending { stream: String, epoch: u64, before_revision: u64, target: u64, command: Option<u64>, at: u64 }
#[derive(Clone, Copy)]
enum HealthStart { NextQuery(Option<u64>), After(u64) }

// The controller pins the viewer to the selected numeric endpoint. Only retain
// the base IP + UDP header length. Tunnel and link-layer costs are unknown.
fn datagram_headers(address: &str) -> Option<u64> {
    let ip = address.parse::<IpAddr>().ok().or_else(|| address.parse::<SocketAddr>().ok().map(|a| a.ip()))?;
    Some(if ip.is_ipv4() { 20 + 8 } else { 40 + 8 })
}

#[derive(Default)]
struct VideoBudget {
    headers: Option<u64>,
    rates: [u64; 3],
}
impl VideoBudget {
    fn reset(&mut self) { self.rates = [0; 3]; }

    fn received_ip_bps(&self, video: &Value, duration: u64) -> Option<u64> {
        // V1 counts copied UDP payload, including encrypted headers, padding,
        // parity and late/duplicate packets. Never add settled parity again.
        if video["receive_scope"] != "socket_copied_udp_payload_including_rejected_and_duplicate" {
            return None;
        }
        let interval = &video["interval"];
        let packets = counter(&interval["received_datagrams"])?;
        let bytes = counter(&interval["received_socket_bytes"])?;
        if packets == 0 || bytes == 0 { return None; }
        bytes.checked_add(packets.checked_mul(self.headers?)?)?.checked_mul(8_000_000)?.checked_div(duration)
    }

    fn median(&self) -> Option<u64> {
        let mut rates = self.rates;
        rates.sort_unstable();
        (rates[0] > 0).then_some(rates[1])
    }

    fn video_limit(total: u64) -> u64 {
        // Match the desktop stereo request in RtspConnection.c and Sunshine's
        // RTSP audio allowance. This is a reserve, not measured audio traffic.
        // Start from the user's total, never the already-adjusted host ceiling.
        let audio: u64 = if total >= 15_000_000 { 512_000 } else { 192_000 };
        total - audio.min(total / 5)
    }

    fn observe(&mut self, video: &Value, duration: u64, total: u64, current: u64) -> Option<u64> {
        self.rates.rotate_left(1);
        self.rates[2] = self.received_ip_bps(video, duration).unwrap_or(0);
        let usage = self.median()?;
        // Scale only the confirmed encoder target by the observed budget
        // ratio. A low receive rate never authorizes an increase on its own.
        Self::video_limit(total).checked_mul(current)?.checked_div(usage)
    }

    fn correction(target: u64, current: u64, floor: u64) -> Option<u64> {
        // Do not send an IDR for sub-percent rounding noise. Limit an
        // accounting-only correction to the ordinary 15% pressure step.
        (current > floor && target < current - current / 100)
            .then(|| target.max(current * 85 / 100).max(floor))
    }
}

pub(super) struct Policy {
    enabled: bool, floor: u64, saved_ceiling: u64, host: Option<Host>, pending: Option<Pending>,
    phase: &'static str, message: String, feedback_ok: bool, pressure: u32, healthy_us: u64, covered_end: Option<u64>,
    cooldown_until: u64, feedback_epoch: String, sequence: Option<u64>, rtt_sequence: Option<u64>, rtt_baseline: Option<f64>,
    manual_target: Option<u64>,
    host_at: u64,
    budget: VideoBudget,
    recovery_qualified: bool, health_start: Option<HealthStart>,
}
impl Policy {
    fn new() -> Self { Self {enabled:false,floor:4_000_000,saved_ceiling:20_000_000,host:None,pending:None,
        phase:"discovering",message:"正在读取主机码率能力".into(),feedback_ok:false,pressure:0,healthy_us:0,covered_end:None,
        cooldown_until:0,feedback_epoch:String::new(),sequence:None,rtt_sequence:None,rtt_baseline:None,manual_target:None,host_at:0,
        budget:VideoBudget::default(),recovery_qualified:false,health_start:None} }
    fn configure(&mut self, quality: &Value) {
        self.enabled=quality["auto_bitrate"].as_bool().unwrap_or(false);
        self.saved_ceiling=quality["bitrate_kbps"].as_u64().unwrap_or(20000)*1000;
        self.floor=quality["auto_bitrate_floor_kbps"].as_u64().unwrap_or(4000).max(1)*1000;
    }
    fn mode(&mut self, enabled: bool, now: u64) {
        self.budget.reset();
        self.enabled=enabled;self.pressure=0;self.healthy_us=0;self.covered_end=None;self.cooldown_until=now+3000;
        self.recovery_qualified=false;self.health_start=None;
        // Disabling stops decisions and retains the current applied target. Manual
        // selection can then change it; neither operation reconnects or changes FPS.
        self.phase=if enabled{"waiting_feedback"}else{"manual"};
        self.message=if enabled{"等待当前网络反馈"}else{"手动码率"}.into();
    }
    fn host(&mut self, value: &Value, now: u64) {
        let Some(next)=Host::parse(value) else { self.unavailable("主机码率确认暂不可用");return; };
        if self.host.as_ref().is_some_and(|old| old.stream!=next.stream || old.epoch!=next.epoch ||
            old.applied!=next.applied || old.actual!=next.actual || old.revision!=next.revision) {
            self.budget.reset();
        }
        if self.host.as_ref().is_some_and(|old|old.stream!=next.stream || old.epoch!=next.epoch) {
            self.pending=None;self.pressure=0;self.healthy_us=0;self.covered_end=None;self.cooldown_until=now+3000;
            self.sequence=None;self.rtt_sequence=None;self.rtt_baseline=None;
            self.recovery_qualified=false;self.health_start=None;
        }
        if let Some(p)=&self.pending {
            if p.stream==next.stream && p.epoch==next.epoch && next.revision>p.before_revision {
                if p.command.is_some_and(|c|next.applied==c) && next.actual==Some(p.target) && next.state=="applied" {
                    self.pending=None;self.cooldown_until=now+3000;self.pressure=0;self.healthy_us=0;self.covered_end=None;
                    // Establish a native-clock fence from the first query after
                    // this real ACK. A cached pre-ACK window is not new health.
                    self.health_start=Some(HealthStart::NextQuery(None));
                } else if p.command==Some(next.command) && matches!(next.state.as_str(),"rejected"|"unsupported"|"unknown") {
                    self.pending=None;self.cooldown_until=now+5000;
                    self.unavailable("主机未应用本次调整，保留已确认目标");
                }
            }
        }
        self.host=Some(next);
        self.host_at=now;
    }
    fn unavailable(&mut self, message: &str) {
        self.budget.reset();
        self.phase="unavailable";self.message=message.into();self.feedback_ok=false;
        self.pressure=0;self.healthy_us=0;self.covered_end=None;
        self.recovery_qualified=false;self.health_start=None;
    }
    fn accept_reply(&mut self, reply:&Value, now:u64) {
        if let Some(command)=counter(&reply["queued_command"]) {
            if let Some(p)=&mut self.pending { p.command=Some(command);self.phase="awaiting_host";self.message="已发送，等待主机应用".into(); }
        } else if reply["ok"]!=true {
            self.pending=None;self.cooldown_until=now+3000;self.unavailable("主机状态已变化，正在重新读取");
        }
        if reply.get("snapshot").is_some() { self.host(&reply["snapshot"],now); }
    }
    fn queue(&mut self,target:u64,now:u64,reason:&str)->Option<Value> {
        let h=self.host.as_ref()?;
        if self.pending.is_some() || !h.supported || h.actual.is_none() {return None;}
        let target=target.clamp(1000,h.ceiling.min(self.saved_ceiling).max(1000));
        if h.actual==Some(target) {return None;}
        self.pending=Some(Pending {stream:h.stream.clone(),epoch:h.epoch,before_revision:h.revision,target,command:None,at:now});
        self.phase="sending";self.message=reason.into();self.healthy_us=0;self.covered_end=None;
        self.health_start=None;
        Some(json!({"op":"set","stream_epoch":h.stream,"encoder_epoch":h.epoch.to_string(),
            "expected_revision":h.revision.to_string(),"target_bps":target}))
    }
    fn observe(&mut self,snapshot:&Value,now:u64)->Option<Value> {
        if let Some(p)=&self.pending {
            if now.saturating_sub(p.at)>8000 {self.phase="unconfirmed";self.feedback_ok=false;self.message="调整结果待确认，自动调整已暂停".into();}
            return None;
        }
        let Some(h)=&self.host else{return None;};
        if !self.enabled && self.manual_target.is_none() {self.phase="manual";self.message="手动码率".into();return None;}
        if now.saturating_sub(self.host_at)>3000 {self.unavailable("等待主机确认当前码率");return None;}
        if !h.supported {self.unavailable("当前主机不支持自动码率，使用手动码率");return None;}
        let Some(current)=h.actual else{self.unavailable("当前生效码率待主机确认");return None;};
        let ceiling=h.ceiling.min(self.saved_ceiling);
        if let Some(target)=self.manual_target.take() {return self.queue(target,now,"正在应用手动码率");}
        if !self.enabled {self.phase="manual";self.message="手动码率".into();return None;}
        let f=&snapshot["feedback"];let v=&f["video"];let rtt=&f["control_rtt"];
        let core_age=counter(&snapshot["core_received_age_us"]);
        let video_age=counter(&v["age_us"]);
        if snapshot["delivery_state"]!="received" || f["status"]!="ok" ||
            !core_age.is_some_and(|a|a<=2_000_000) {
            self.unavailable("网络反馈暂不可用，保持当前码率");return None;
        }
        let Some(epoch)=f["counter_epoch"].as_str() else {return None;};
        if epoch!=self.feedback_epoch {
            self.budget.reset();
            self.feedback_epoch=epoch.into();self.sequence=None;self.rtt_sequence=None;self.rtt_baseline=None;
            self.pressure=0;self.healthy_us=0;self.covered_end=None;
            self.recovery_qualified=false;self.health_start=None;
        }
        // ACK samples remain useful while the video receiver cannot close a
        // complete FEC window. Do not require decoded progress or invent loss.
        let mut rtt_pressure=false;let mut rtt_stable=None;let mut severe_rtt=false;
        if rtt["sample_valid"]==true && rtt["age_valid"]==true &&
            counter(&rtt["age_us"]).is_some_and(|a|a<=2_000_000) {
            if let (Some(ms),Some(seq))=(rtt["smoothed_ms"].as_f64(),counter(&rtt["sequence"])) {
                let base=self.rtt_baseline.unwrap_or(ms).min(ms);self.rtt_baseline=Some(base);
                let fresh=self.rtt_sequence!=Some(seq);self.rtt_sequence=Some(seq);
                rtt_stable=Some(ms<=base+20.0f64.max(base*0.25));
                rtt_pressure=fresh && rtt_stable==Some(false);
                // Use the actual current ACK for the emergency path: the EWMA
                // can still be 20 ms when this ACK already took 101 ms.
                let current_sample=rtt["sample_ms"].as_f64().unwrap_or(ms);
                severe_rtt=fresh && current_sample>=base+80.0f64.max(base);
            }
        }
        let floor=self.floor.min(ceiling).max(1000);
        if rtt_pressure || severe_rtt {self.recovery_qualified=false;self.healthy_us=0;}
        if severe_rtt && now>=self.cooldown_until && current>floor {
            self.feedback_ok=true;
            // One bounded emergency reduction for a large measured queue delay.
            // This is a control trial, not an estimate of link capacity.
            return self.queue((current/2).max(floor),now,"网络明显拥塞，正在降低码率");
        }
        // Transit age is unmeasured. Check BOTH the native reported age and Core
        // post-receipt age; this is not a claim about exact end-to-end sample age.
        if !video_age.is_some_and(|a|a<=2_000_000) ||
            v["window_valid"]!=true || v["counts_valid"]!=true || v["settled_subset_valid"]!=true ||
            v["age_valid"]!=true || v["stopped"]==true {
            self.unavailable("网络反馈暂不可用，保持当前码率");return None;
        }
        let (Some(sequence),Some(duration))=(counter(&v["sequence"]),counter(&v["window_duration_us"])) else{return None;};
        if !(500_000..=3_000_000).contains(&duration) {self.unavailable("等待新的网络反馈");return None;}
        self.feedback_ok=true;self.phase="automatic";self.message="自动码率".into();
        if let Some(HealthStart::NextQuery(previous))=self.health_start {
            if let Some(queried)=counter(&f["queried_at_us"]) {
                self.health_start=Some(if previous.is_some_and(|old|queried>old) {HealthStart::After(queried)}
                    else {HealthStart::NextQuery(Some(queried))});
            }
        }
        if self.sequence==Some(sequence) {return None;}
        self.sequence=Some(sequence);
        let (Some(start),Some(end))=(counter(&v["window_start_us"]),counter(&v["window_end_us"])) else {
            self.unavailable("等待完整的网络采样窗口");return None;
        };
        if end.saturating_sub(start)!=duration {self.unavailable("等待新的网络采样窗口");return None;}
        if self.covered_end!=Some(start) {
            self.budget.reset();
            if self.covered_end.is_some() {self.recovery_qualified=false;}
            self.pressure=0;self.healthy_us=0;
        }
        self.covered_end=Some(end);
        let new_health=match self.health_start {
            None=>true,Some(HealthStart::After(queried))=>start>=queried,Some(HealthStart::NextQuery(_))=>false,
        };
        if new_health {self.health_start=None;}
        let interval=&v["interval"];
        let (Some(expected),Some(missing),Some(unrecovered))=(counter(&interval["settled_expected_data"]),
            counter(&interval["settled_missing_original_data"]),counter(&interval["settled_unrecovered_data"])) else{self.budget.reset();return None;};
        if expected<32 {self.budget.reset();self.recovery_qualified=false;self.healthy_us=0;self.pressure=0;self.message="自动码率 · 等待足够网络样本".into();return None;}
        let budget_target = if new_health && h.state=="applied" && h.command==h.applied {
            self.budget.observe(v, duration, self.saved_ceiling, current)
        } else {
            self.budget.reset();
            None
        };
        let subset_missing=missing as f64/expected as f64;
        let pressured=subset_missing>=0.02 || unrecovered>0 || rtt_pressure;
        self.pressure=if pressured{self.pressure+1}else{0};
        if pressured {self.recovery_qualified=false;self.healthy_us=0;}
        else if subset_missing<=0.003 && unrecovered==0 && rtt_stable==Some(true) {
            if new_health {self.healthy_us=self.healthy_us.saturating_add(duration);}
        } else {self.recovery_qualified=false;self.healthy_us=0;}
        if now<self.cooldown_until {return None;}
        if subset_missing>=0.10 && unrecovered>0 && current>floor {
            // A complete observed subset is already losing useful data. Waiting
            // for another second of the same evidence prolongs an ordinary stall.
            return self.queue((current/2).max(floor),now,"视频传输明显受压，正在降低码率");
        }
        if self.pressure>=2 && current>floor {
            let factor=if subset_missing>=0.10{75}else{85};
            return self.queue((current*factor/100).max(floor),now,"网络持续受压，正在降低码率");
        }
        if let Some(target) = budget_target.and_then(|t| VideoBudget::correction(t,current,floor)) {
            self.recovery_qualified=false;
            return self.queue(target,now,"视频传输超出预算，正在降低码率");
        }
        let recovery_ceiling = ceiling.min(budget_target.unwrap_or(ceiling));
        let recovery_wait=if self.recovery_qualified {3_000_000} else {10_000_000};
        // Avoid repeated encoder resets for tiny fluctuations at the budget
        // boundary. Still allow a final step all the way to the host ceiling.
        if self.healthy_us>=recovery_wait && current<recovery_ceiling &&
            (recovery_ceiling==ceiling || recovery_ceiling-current>=current/100) {
            // A conservative trial, not a bandwidth-capacity estimate.
            let request=self.queue((current+(current/20).clamp(100_000,1_000_000)).min(recovery_ceiling),now,"网络稳定，正在小步恢复画质");
            if request.is_some() {self.recovery_qualified=true;}
            return request;
        }
        if current<=floor && pressured {self.message="自动码率已到下限".into();}
        None
    }
    fn snapshot(&self)->Value {
        let h=self.host.as_ref();
        json!({"requested":self.enabled,"active":self.enabled && self.phase!="unconfirmed" && self.feedback_ok && h.is_some_and(|h|h.supported&&h.actual.is_some()),
            "available":h.is_some_and(|h|h.supported&&h.actual.is_some()),"phase":self.phase,"message":self.message,
            "pending":self.pending.is_some(),"appliedKbps":h.and_then(|h|h.actual).map(|b|b as f64/1000.0),
            "ceilingKbps":h.map(|h|h.ceiling.min(self.saved_ceiling)/1000),"floorKbps":self.floor/1000,
            "confirmation":h.map(|h|&h.raw)})
    }
}

pub(super) struct Automatic {
    policy: Policy, job: Option<JoinHandle<Result<Value,String>>>, cancel:Arc<AtomicBool>,
    embedded_auto: bool,
    origin:Instant, next_read:u64, unsupported:bool, trace:bool,
    job_cancel:Arc<AtomicBool>, job_status:bool, deferred:Option<Value>,
    channel:Arc<Mutex<Option<farloom_controller::FileChannel>>>,
}
impl Automatic {
    pub fn new()->Self {Self {policy:Policy::new(),job:None,cancel:Arc::new(AtomicBool::new(false)),origin:Instant::now(),next_read:0,unsupported:false,
        embedded_auto:std::env::var_os("FARLOOM_GTWALL_AUTO_BITRATE").is_some_and(|s|s=="1"),
        job_cancel:Arc::new(AtomicBool::new(false)),job_status:false,deferred:None,
        channel:Arc::new(Mutex::new(None)),
        trace:std::env::var_os("FARLOOM_BITRATE_TRACE").is_some_and(|s|s=="1")}}
    pub fn configure(&mut self,quality:&Value){self.policy.configure(quality);}
    fn apply_embedded_preference(&mut self, embedded_account: bool) {
        // GTWall's assistance form has no quality control. Consume an explicit
        // process opt-in at first render only. Never overwrite a later manual
        // selection, the saved profile, or the standalone Workbench setting.
        if std::mem::take(&mut self.embedded_auto) && embedded_account {
            self.policy.enabled = true;
        }
    }
    pub fn snapshot(&self)->Value{
        let mut s=self.policy.snapshot();
        if self.now().saturating_sub(self.policy.host_at)>3000 {
            s["active"]=false.into();s["available"]=false.into();s["appliedKbps"]=Value::Null;
        }
        s
    }
    pub fn cancel(&mut self){self.cancel.store(true,Ordering::Release);self.job_cancel.store(true,Ordering::Release);
        self.channel.lock().unwrap_or_else(|e|e.into_inner()).take();
        self.deferred=None;self.policy.pending=None;self.policy.feedback_ok=false;self.policy.host=None;}
    pub fn reset(&mut self){self.cancel();if let Some(job)=self.job.take(){let _=job.join();}*self=Self::new();}
    fn cancel_unsent(&mut self) {
        if self.deferred.take().is_some() {self.policy.pending=None;}
    }
    fn read_pressure(&mut self,snapshot:&Value,now:u64)->bool {
        if self.job.is_some() && self.job_status && self.deferred.is_none() {
            if let Some(request)=self.policy.observe(snapshot,now) {
                let urgent=self.policy.host.as_ref().and_then(|h|h.actual)
                    .is_some_and(|actual|request["target_bps"].as_u64().is_some_and(|target|target<actual));
                self.deferred=Some(request);
                if urgent {self.job_cancel.store(true,Ordering::Release);}
                return true;
            }
        }
        false
    }
    fn now(&self)->u64{self.origin.elapsed().as_millis() as u64}
    fn trace(&self){if self.trace {
        let mut value=self.snapshot();value["clock"]="CLOCK_MONOTONIC_us".into();
        value["observed_us"]=monotonic_us().to_string().into();
        value["recovery_qualified"]=self.policy.recovery_qualified.into();
        value["healthy_coverage_us"]=self.policy.healthy_us.to_string().into();
        value["video_budget"]=json!({"configured_bps":self.policy.saved_ceiling,
            "video_ip_limit_bps":VideoBudget::video_limit(self.policy.saved_ceiling),
            "udp_ip_header_bytes":self.policy.budget.headers,
            "received_video_ip_median_bps":self.policy.budget.median(),
            "video_sequence":self.policy.sequence.map(|n|n.to_string())});
        let _=writeln!(std::io::stderr().lock(),"FARLOOM_BITRATE_STATE {}",value);
    }}
    fn spawn(&mut self,channel:farloom_controller::FileChannel,body:Value)->Result<(),String>{
        self.job_cancel=Arc::new(AtomicBool::new(false));
        self.job_status=body["op"]=="status";
        let cancel=self.job_cancel.clone();
        let trace=self.trace;
        let cached=self.channel.clone();
        let session_cancel=self.cancel.clone();
        self.job=Some(thread::Builder::new().name("farloom-bitrate".into()).spawn(move||{
            // One launch-bound channel moves into this sole job. The mutex is
            // never held during network I/O, so disconnect can cancel promptly.
            let mut channel=cached.lock().unwrap_or_else(|e|e.into_inner()).take()
                .filter(|old|old.active() && old.request()==channel.request()).unwrap_or(channel);
            let started=if trace {monotonic_us()} else {0};
            let result=channel.bitrate(&body,&cancel);
            if trace {
                let reply=result.as_ref().ok();
                let _=writeln!(std::io::stderr().lock(),"FARLOOM_BITRATE_HTTP {}",json!({
                    "clock":"CLOCK_MONOTONIC_us","started_us":started.to_string(),"ended_us":monotonic_us().to_string(),
                    "op":body["op"],"target_bps":body.get("target_bps"),"ok":result.is_ok(),
                    "queued_command":reply.and_then(|r|r.get("queued_command")),
                    "snapshot":reply.and_then(|r|r.get("snapshot"))}));
            }
            // A cancelled/failed operation cannot return a connection to the
            // session. In particular, a preempted status is fully collected
            // before the deferred set can establish its next connection.
            let mut idle=cached.lock().unwrap_or_else(|e|e.into_inner());
            if result.is_ok() && !cancel.load(Ordering::Acquire)
                && !session_cancel.load(Ordering::Acquire) && channel.active() {
                *idle=Some(channel);
            }
            result
        }).map_err(|_|"无法创建码率调整任务")?);
        Ok(())
    }
}
impl Drop for Automatic {fn drop(&mut self){self.cancel();if let Some(job)=self.job.take(){let _=job.join();}}}
impl Session {
    pub fn auto_bitrate_action(&mut self,action:&str,frame:&Value)->Result<(),String>{
        if !self.rendered || self.stopping || self.failed {return Err("请先连接远程画面".into());}
        let now=self.automatic.now();
        if action=="session.tuning.automatic" {
            let enabled=frame["value"].as_bool().ok_or("自动码率开关无效")?;
            self.automatic.cancel_unsent();
            self.automatic.policy.mode(enabled,now);
            return Ok(());
        }
        if !self.automatic.policy.host.as_ref().is_some_and(|h|h.supported) {
            if self.automatic.unsupported {
                self.automatic.policy.mode(false,now);
                return self.control_action(action,frame); // preserve existing old-host manual operation
            }
            return Err("当前主机码率能力尚未就绪，请稍后读取状态".into());
        }
        let percent=frame["percent"].as_u64().filter(|v|(1..=100).contains(v)).ok_or("码率比例无效")?;
        self.automatic.cancel_unsent();
        self.automatic.policy.mode(false,now);
        let ceiling=self.automatic.policy.host.as_ref().unwrap().ceiling.min(self.automatic.policy.saved_ceiling);
        self.automatic.policy.manual_target=Some((ceiling*percent/100).max(1000));
        Ok(())
    }
    pub fn poll_auto_bitrate(&mut self)->bool {
        if self.stopping || self.failed {self.automatic.cancel();return false;}
        if !self.rendered {return false;}
        if self.automatic.cancel.load(Ordering::Acquire) {return false;}
        let embedded_account = self.x11_parent.is_some() && self.is_account();
        self.automatic.apply_embedded_preference(embedded_account);
        if self.automatic.policy.budget.headers.is_none() {
            self.automatic.policy.budget.headers=self.record().and_then(|r|r["address"].as_str()).and_then(datagram_headers);
        }
        let now=self.automatic.now();let mut changed=false;
        if self.automatic.job.as_ref().is_some_and(|j|j.is_finished()) {
            let preempted_status=self.automatic.job_status && self.automatic.job_cancel.load(Ordering::Acquire);
            let reply=self.automatic.job.take().unwrap().join().unwrap_or_else(|_|Err("码率任务未完成".into()));
            if !preempted_status {match reply {
                Ok(reply)=>self.automatic.policy.accept_reply(&reply,now),
                Err(error)=>{
                    self.automatic.unsupported=error=="files_unsupported";
                    self.automatic.policy.unavailable(if self.automatic.unsupported{"当前主机不支持自动码率，手动连接可继续"}else{"码率状态暂不可用，保持当前设置"});
                }
            }}
            // A queued response is not a driver ACK. While awaiting that ACK,
            // poll at the existing monitor cadence instead of adding a second.
            self.automatic.next_read=now+if self.automatic.policy.pending.is_some(){250}else{1000};changed=true;
        }
        // A slow read-only HTTPS poll must not prevent acting on a current ACK.
        // Cancel only that status read, collect it, then send the one reserved
        // command. A set request is never cancelled or replayed by this path.
        changed|=self.automatic.read_pressure(&self.controls.transport(),now);
        if self.automatic.job.is_some() || self.automatic.unsupported {
            if changed {self.automatic.trace();}return changed;
        }
        let before=self.automatic.policy.snapshot();
        let request=self.automatic.deferred.take().or_else(||self.automatic.policy.observe(&self.controls.transport(),now));
        changed|=before!=self.automatic.policy.snapshot();
        let body=if let Some(body)=request {Some(body)} else if now>=self.automatic.next_read {Some(json!({"op":"status"}))}else{None};
        if let Some(body)=body {
            match self.file_channel().and_then(|channel|self.automatic.spawn(channel,body)) {
                Ok(())=>{},Err(error)=>{self.automatic.policy.unavailable(&error);self.automatic.next_read=now+2000;}
            }
            changed=true;
        }
        if changed {self.automatic.trace();}
        changed
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;
    fn host(bps:u64,command:u64,revision:u64)->Value {json!({"version":1,"control_version":1,"kind":"encoder_applied","stream_epoch":"normal-session",
        "encoder_epoch":"1","revision":revision.to_string(),"command":command.to_string(),"applied_command":command.to_string(),
        "state":"applied","actual_known":true,"actual_bps":bps,"ceiling_bps":20_000_000})}
    fn feedback(sequence:u64,missing:u64)->Value {json!({"delivery_state":"received","core_received_age_us":"2000","transit_age_us":null,
        "feedback":{"status":"ok","counter_epoch":"1","queried_at_us":(sequence*1_000_000).to_string(),"video":{"sequence":sequence.to_string(),"window_valid":true,"counts_valid":true,
        "settled_subset_valid":true,"age_valid":true,"age_us":"5000","window_duration_us":"1000000",
        "window_start_us":((sequence-1)*1_000_000).to_string(),"window_end_us":(sequence*1_000_000).to_string(),"stopped":false,
        "interval":{"settled_expected_data":"1000","settled_missing_original_data":missing.to_string(),"settled_unrecovered_data":"0"}},
        "control_rtt":{"sample_valid":true,"age_valid":true,"age_us":"3000","sequence":sequence.to_string(),"smoothed_ms":15}}})}
    #[test]
    fn normal_pressure_reduce_stable_recovery_and_manual_switch(){
        let mut p=Policy::new();p.configure(&json!({"auto_bitrate":true,"bitrate_kbps":20000,"auto_bitrate_floor_kbps":4000}));
        p.host(&host(20_000_000,0,1),0);
        assert!(p.observe(&feedback(1,40),1000).is_none());
        let request=p.observe(&feedback(2,40),2000).unwrap();assert_eq!(request["target_bps"],17_000_000);
        p.accept_reply(&json!({"ok":true,"queued_command":"1","snapshot":host(17_000_000,1,4)}),2100);
        assert!(p.pending.is_none());assert_eq!(p.snapshot()["appliedKbps"],17000.0);
        let mut recovery=None;
        for second in 3..=14 {
            p.host(&host(17_000_000,1,4),second*1000);
            if let Some(request)=p.observe(&feedback(second,0),second*1000){recovery=Some(request);break;}
        }
        assert_eq!(recovery.unwrap()["target_bps"],17_850_000);
        p.accept_reply(&json!({"ok":true,"queued_command":"2","snapshot":host(17_850_000,2,7)}),14100);
        p.mode(false,15000);assert!(p.observe(&feedback(15,100),15000).is_none());assert_eq!(p.snapshot()["phase"],"manual");
    }
    #[test]
    fn recovery_waits_for_observed_windows_and_current_ack_samples(){
        let mut p=Policy::new();p.configure(&json!({"auto_bitrate":true,"bitrate_kbps":20000}));
        for second in 1..=12 {
            p.host(&host(10_000_000,0,1),second*1000);
            let mut f=feedback(second,0);f["feedback"]["control_rtt"]=Value::Null;
            assert!(p.observe(&f,second*1000).is_none());
        }
        for second in [13,14,15,18,19,20] {
            p.host(&host(10_000_000,0,1),second*1000);
            assert!(p.observe(&feedback(second,0),second*1000).is_none());
        }
        assert_eq!(p.healthy_us,3_000_000);
    }
    #[test]
    fn recorded_embedded_opt_in_yields_to_manual_selection() {
        let rows:Value=serde_json::from_str(include_str!("../tests/auto-pressure-05.json")).unwrap();
        let mut a=Automatic::new();
        a.configure(&json!({"auto_bitrate":false,"bitrate_kbps":20000}));
        a.embedded_auto=true;
        a.apply_embedded_preference(true);
        assert_eq!(a.policy.snapshot()["requested"],true);
        let mut h=host(14_988_000,0,2);
        h["ceiling_bps"]=14_988_000.into();
        a.policy.host(&h,0);
        assert!(a.policy.observe(&rows[0]["snapshot"],0).is_none());
        a.policy.mode(false,1000);
        a.apply_embedded_preference(true);
        assert_eq!(a.policy.snapshot()["requested"],false);
        a.policy.host(&h,5000);
        assert!(a.policy.observe(&rows[2]["snapshot"],5000).is_none());
        a.policy.manual_target=Some(14_988_000*80/100);
        let request=a.policy.observe(&rows[2]["snapshot"],5001).unwrap();
        assert_eq!(request["target_bps"],11_990_400);
        assert_eq!(a.policy.snapshot()["appliedKbps"],14988.0);
    }
    #[test]
    fn recorded_video_budget_counts_received_parity_only_once() {
        let rows:Value=serde_json::from_str(include_str!("../tests/auto-pressure-05.json")).unwrap();
        // The fixture contains transport observations only. Evaluate the
        // accounting independently of the emergency ACK on the third record.
        let mut budget=VideoBudget {headers:Some(28), ..Default::default()};
        let mut targets=rows.as_array().unwrap().iter().take(3).map(|row| {
            let v=&row["snapshot"]["feedback"]["video"];
            budget.observe(v,counter(&v["window_duration_us"]).unwrap(),20_000_000,14_988_000)
        });
        assert_eq!(targets.next(),Some(None));
        assert_eq!(targets.next(),Some(None));
        // Median is window 18: 2,491,840 payload bytes in 2,396 datagrams,
        // with 420 expected parity packets over 1,000,330 us. IPv4 accounting.
        let target=targets.next().unwrap().unwrap();
        assert_eq!(VideoBudget::correction(target,14_988_000,4_000_000),Some(14_272_702));
        assert_eq!(budget.median(),Some(20_464_670));
        budget.reset();
        assert_eq!(budget.median(),None);
    }
    #[test]
    fn recorded_bandwidth_drop_reacts_to_current_ack_before_waiting_for_fec_loss(){
        let rows:Value=serde_json::from_str(include_str!("../tests/auto-pressure-05.json")).unwrap();
        let mut p=Policy::new();p.configure(&json!({"auto_bitrate":true,"bitrate_kbps":20000,"auto_bitrate_floor_kbps":4000}));
        p.budget.headers=Some(28);
        let mut h=host(14_988_000,0,2);h["ceiling_bps"]=14_988_000.into();
        p.host(&h,0);
        assert!(p.observe(&rows[0]["snapshot"],0).is_none());
        assert!(p.observe(&rows[1]["snapshot"],1000).is_none());
        // This actual sample still has zero FEC missing data, but RTT has risen
        // from 1 to 117 ms. The old two-window policy waited for the next one.
        let pressure=&rows[2]["snapshot"];
        assert_eq!(pressure["feedback"]["control_rtt"]["smoothed_ms"],117);
        assert_eq!(pressure["feedback"]["video"]["interval"]["settled_missing_original_data"],"0");
        let request=p.observe(pressure,2000).unwrap();
        assert_eq!(request["target_bps"],7_494_000);
        assert!(p.observe(&rows[3]["snapshot"],3000).is_none()); // one command awaits real ACK
        let mut applied=host(7_494_000,1,4);applied["ceiling_bps"]=14_988_000.into();
        p.accept_reply(&json!({"ok":true,"queued_command":"1","snapshot":applied}),3100);
        assert!(p.pending.is_none());assert_eq!(p.snapshot()["appliedKbps"],7494.0);
        assert_eq!(p.budget.rates,[0;3]);
        // Existing cooldown is retained, even if an old pressure window arrives.
        assert!(p.observe(&rows[4]["snapshot"],4000).is_none());
        p.mode(false,4100);assert!(p.observe(&rows[5]["snapshot"],4200).is_none());
        assert_eq!(p.snapshot()["phase"],"manual");
    }
    #[test]
    fn ack_pressure_survives_incomplete_video_window_and_respects_selected_floor(){
        let mut p=Policy::new();p.configure(&json!({"auto_bitrate":true,"bitrate_kbps":20000,"auto_bitrate_floor_kbps":9000}));
        p.host(&host(14_988_000,0,2),0);
        assert!(p.observe(&feedback(1,0),1000).is_none());
        let mut f=feedback(2,0);f["feedback"]["video"]["window_valid"]=false.into();
        f["feedback"]["control_rtt"]["smoothed_ms"]=150.into();
        let request=p.observe(&f,2000).unwrap();
        assert_eq!(request["target_bps"],9_000_000);
        assert!(request.get("width").is_none() && request.get("fps").is_none());
    }
    #[test]
    fn current_ack_preempts_slow_status_and_manual_can_cancel_unsent_adjustment(){
        let mut a=Automatic::new();a.policy.configure(&json!({"auto_bitrate":true,"bitrate_kbps":20000}));
        a.policy.host(&host(14_988_000,0,2),0);
        let mut baseline=feedback(1,0);baseline["feedback"]["control_rtt"]["smoothed_ms"]=1.into();
        assert!(a.policy.observe(&baseline,1000).is_none());
        let cancelled=a.job_cancel.clone();a.job_status=true;
        a.job=Some(thread::spawn(move||{
            let deadline=Instant::now()+Duration::from_secs(1);
            while !cancelled.load(Ordering::Acquire) && Instant::now()<deadline {thread::sleep(Duration::from_millis(5));}
            Err("read cancelled".into())
        }));
        let mut pressure=feedback(2,0);pressure["feedback"]["control_rtt"]["sample_ms"]=101.into();
        pressure["feedback"]["control_rtt"]["smoothed_ms"]=20.into();
        assert!(a.read_pressure(&pressure,2000));
        assert!(a.job_cancel.load(Ordering::Acquire));
        assert_eq!(a.deferred.as_ref().unwrap()["target_bps"],7_494_000);
        assert!(a.policy.pending.as_ref().unwrap().command.is_none());
        assert!(a.job.take().unwrap().join().unwrap().is_err());
        a.cancel_unsent();a.policy.mode(false,2100);
        assert!(a.deferred.is_none() && a.policy.pending.is_none());
        assert!(a.policy.observe(&pressure,2200).is_none());
    }
    #[test]
    fn recorded_recovery_requires_first_ten_seconds_then_new_three_after_ack(){
        // Exact feedback records from both ordinary runs. ACKs below exercise
        // only Policy state transitions; they are not a new runtime result.
        let trials:Value=serde_json::from_str(include_str!("../tests/recovery-gate-recorded.json")).unwrap();
        for trial in trials.as_array().unwrap() {
            let samples=trial["healthy"].as_array().unwrap();
            let origin=counter(&samples[0]["observed_us"]).unwrap();
            let mut p=Policy::new();p.configure(&json!({"auto_bitrate":true,"bitrate_kbps":20000,"auto_bitrate_floor_kbps":4000}));
            p.budget.headers=Some(28);
            let mut current=4_000_000;let mut command=0;let mut revision=2;let mut first_at=0;let mut second_at=0;
            let mut first_coverage=0;let mut following_coverage=0;
            for f in samples {
                let now=(counter(&f["observed_us"]).unwrap()-origin)/1000;
                p.host(&host(current,command,revision),now);
                let before=p.healthy_us;
                if let Some(request)=p.observe(f,now) {
                    assert_eq!(request["target_bps"],current+current/20);
                    let coverage=before+counter(&f["feedback"]["video"]["window_duration_us"]).unwrap();
                    if command==0 {first_coverage=coverage;first_at=now;} else {following_coverage=coverage;second_at=now;}
                    assert!(p.pending.is_some());
                    assert!(p.observe(f,now+1).is_none());
                    current=request["target_bps"].as_u64().unwrap();command+=1;revision+=2;
                    p.accept_reply(&json!({"ok":true,"queued_command":command.to_string(),"snapshot":host(current,command,revision)}),now+10);
                    let _=p.observe(f,now+11);assert_eq!(p.healthy_us,0); // cached window is not post-ACK health
                    if command==2 {break;}
                }
            }
            assert_eq!(command,2);
            assert!((10_000_000..12_000_000).contains(&first_coverage));
            assert!((3_000_000..5_000_000).contains(&following_coverage));
            assert!(second_at-first_at>=3000 && second_at-first_at<10_000);
            assert!(p.recovery_qualified);
            // A real pressure record from the same run invalidates the fast
            // qualification before considering any video-window discontinuity.
            let pressure=&trial["pressure"];
            // The replay keeps actual feedback bytes; only local arrival time
            // moves forward to model the next ordinary pressure episode.
            p.host(&host(current,command,revision),second_at+1000);
            assert!(p.observe(pressure,second_at+1000).is_none());
            assert!(!p.recovery_qualified && p.healthy_us==0);
            p.mode(false,second_at+1100);
            assert!(p.observe(pressure,second_at+1200).is_none());
            assert!(p.pending.is_none() && !p.recovery_qualified);
        }
    }
}
