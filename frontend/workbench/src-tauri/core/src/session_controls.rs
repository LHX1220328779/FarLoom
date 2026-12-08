//! Low-frequency native controls. No clipboard text is included in snapshots.
use super::Session;
use super::transport_feedback::TransportObservation;
use serde_json::{json, Value};
use std::{sync::{Arc, atomic::{AtomicBool, Ordering}}, thread::{self, JoinHandle}, time::{Duration, Instant}};

enum Reply { State(Value, Option<Value>), Clipboard(Value) }
struct Pending { kind: String, target: Value, id: String, permission: String, deadline: Instant }
pub(super) struct Controls {
    pub viewer_caps: Value,
    pub software: bool,
    pub sample: Value,
    transport: TransportObservation,
    pub text_input: bool,
    local_audio: bool,
    audio_state: String,
    read: bool,
    attempted: bool,
    host: Value,
    clipboard_caps: Value,
    display_open: bool,
    pending: Option<Pending>,
    error: String,
    clipboard_done: String,
    job: Option<JoinHandle<Result<Reply, String>>>,
    cancelled: Arc<AtomicBool>,
    native_clipboard: Option<Value>,
    refresh_at: Option<Instant>,
    settle_until: Option<Instant>,
}
impl Controls {
    pub fn new() -> Self { Self { viewer_caps: Value::Null, software:true, sample:Value::Null,
        transport:TransportObservation::new(),
        text_input:false, local_audio:true, audio_state:String::new(), read:false, attempted:false,
        host:json!({}), clipboard_caps:Value::Null, display_open:false, pending:None,
        error:String::new(), clipboard_done:String::new(), job:None,
        cancelled:Arc::new(AtomicBool::new(false)), native_clipboard:None, refresh_at:None, settle_until:None } }
    pub fn cancel(&mut self) {
        self.cancelled.store(true, Ordering::Release);
        self.transport.end();
        self.pending = None; self.native_clipboard = None; self.refresh_at = None;
        self.settle_until = None;
    }
    pub fn reset(&mut self) {
        self.cancel();
        // A previous job owns only a cancelled launch authority; collect before
        // replacing the state so it cannot publish into the next generation.
        if let Some(job) = self.job.take() { let _ = job.join(); }
        *self = Self::new();
    }
    pub fn features(&self) -> Value {
        let controls = self.viewer_caps["controls"].as_array();
        let has = |name: &str| controls.is_some_and(|a| a.iter().any(|v| v == name));
        json!({"files":false,"embedded":false,"ime":has("set_text_input"),
            "localAudio":has("set_local_audio"),
            "hostAudio":has("set_host_audio") && self.host["capabilities"]["host_audio"] == true,
            "liveQuality":has("set_bitrate") && self.host["capabilities"]["bitrate"] == true,
            "displays":has("switch_display") && self.host["capabilities"]["display_slots"].as_array().is_some_and(|a| !a.is_empty()),
            "clipboard":has("clipboard_read") && has("clipboard_write") && self.clipboard_caps["read"] == true && self.clipboard_caps["write"] == true})
    }
    pub fn transport(&self) -> Value { self.transport.snapshot() }
    pub fn poll_transport(&mut self) -> bool { self.transport.poll() }
    pub fn tuning(&self) -> Value { json!({"read":self.read,"pending":self.pending.as_ref().map(|p|p.kind.as_str()).unwrap_or(""),
        "error":self.error,"localAudio":self.local_audio,"audioState":self.audio_state,
        "values":self.host.get("values").cloned().unwrap_or(json!({})),"sample":self.sample}) }
    pub fn displays(&self) -> Value { json!({"open":self.display_open,"busy":self.job.is_some() || self.pending.is_some(),
        "outputs":self.host.get("outputs").cloned().unwrap_or(json!([])),"error":self.error,
        "target":self.pending.as_ref().filter(|p|p.kind=="display").map(|p|p.target.clone()).unwrap_or(json!(""))}) }
    pub fn clipboard(&self) -> Value { json!({"pending":self.pending.as_ref().filter(|p|p.kind.starts_with("clipboard")).map(|p|p.kind.as_str()).unwrap_or(""),
        "error":self.error,"done":self.clipboard_done}) }
    pub fn event(&mut self, event: &Value) {
        let kind = event["event"].as_str().unwrap_or("");
        if kind == "transport_feedback" { self.transport.receive(&event["feedback"]); }
        if matches!(kind, "stopping" | "failed" | "cancelled" | "disconnected") { self.transport.end(); }
        if kind == "audio_state" {
            if let Some(value) = event["local_audio"].as_bool() { self.local_audio = value; }
            if let Some(value) = event["state"].as_str() { self.audio_state = value.into(); }
        }
        if kind == "text_input_state" { if let Some(enabled) = event["enabled"].as_bool() { self.text_input = enabled; } }
        if kind == "decoder_state" { self.sample = event.clone(); self.software = event["hardware_decoder"] != true; }
        let Some(p) = &self.pending else { return };
        if event["control_id"] != p.id { return; }
        match kind {
            "control_rejected" => { self.error = "原生查看器未接受操作，请重新读取状态后重试".into(); self.pending = None; }
            "audio_state" if p.kind == "localAudio" => { self.pending = None; }
            "text_input_state" if p.kind == "ime" => { self.text_input = event["enabled"] == true; self.pending = None; }
            "media_control_sent" => {
                if event["queued"] == true { self.refresh_at = Some(Instant::now() + Duration::from_millis(150)); }
                else { self.error = "主机控制指令未发送，请重试".into(); self.pending = None; }
            }
            "clipboard_result" if event["permission_id"] == p.permission => {
                if event["ok"] != true { self.error = "系统剪贴板操作失败，请重试".into(); self.pending = None; }
                else if event["operation"] == "read" && p.kind == "clipboardSend" {
                    if event["text"].as_str().is_some_and(|t| t.len() <= 16384 && !t.contains('\0')) { self.native_clipboard = Some(event["text"].clone()); }
                    else { self.error = "剪贴板必须是16KB以内的纯文本".into(); self.pending = None; }
                } else if event["operation"] == "write" && p.kind == "clipboardReceive" {
                    self.clipboard_done = "远端文本已复制到本机剪贴板".into(); self.pending = None;
                }
            }
            _ => {}
        }
    }
}
impl Drop for Controls { fn drop(&mut self) { self.cancel(); if let Some(job) = self.job.take() { let _ = job.join(); } } }

impl Session {
    fn query_controls(&mut self) -> Result<(), String> {
        if self.controls.job.is_some() { return Err("控制状态正在读取".into()); }
        let mut channel = self.file_channel()?;
        let cancel = self.controls.cancelled.clone();
        let discover = !self.controls.attempted;
        if discover { self.controls.settle_until = Some(Instant::now()+Duration::from_secs(8)); }
        self.controls.attempted = true;
        self.controls.job = Some(thread::Builder::new().name("farloom-session-controls".into()).spawn(move || {
            let state = channel.media_state(&cancel)?;
            let clipboard = if discover { channel.clipboard(&json!({"op":"capabilities"}), &cancel).ok()
                .filter(|c| c["version"] == 1 && c["generation"].as_str().is_some_and(|g| !g.is_empty() && g.len() <= 128) && c["maxTextBytes"] == 16384) } else { None };
            Ok(Reply::State(state, clipboard))
        }).map_err(|_| "无法读取会话控制状态")?);
        Ok(())
    }
    fn clipboard_job(&mut self, text: Option<Value>) -> Result<(), String> {
        let p = self.controls.pending.as_ref().ok_or("剪贴板操作已取消")?;
        let mut channel = self.file_channel()?;
        let mut body = json!({"op":if text.is_some(){"write"}else{"read"},"generation":self.controls.clipboard_caps["generation"],"request_id":p.permission,"consent":true});
        if let Some(text) = text { body["text"] = text; }
        let cancel = self.controls.cancelled.clone();
        self.controls.job = Some(thread::Builder::new().name("farloom-session-clipboard".into()).spawn(move || {
            channel.clipboard(&body, &cancel).map(Reply::Clipboard)
        }).map_err(|_| "无法创建剪贴板任务")?);
        Ok(())
    }
    pub fn control_action(&mut self, action: &str, frame: &Value) -> Result<(), String> {
        if !self.rendered || self.stopping || self.failed { return Err("请先连接远程画面".into()); }
        if action == "session.displays.close" { self.controls.display_open = false; return Ok(()); }
        if self.controls.pending.is_some() || self.controls.job.is_some() { return Err("上一控制操作尚未完成".into()); }
        self.controls.error.clear(); self.controls.clipboard_done.clear();
        if matches!(action, "session.tuning.refresh" | "session.displays.open" | "session.displays.refresh") {
            self.controls.display_open |= action == "session.displays.open";
            return self.query_controls();
        }
        let features = self.controls.features();
        let value = || frame["value"].as_bool().ok_or("开关值无效");
        let (feature, kind, command, fields, target) = match action {
            "session.audio.local" => ("localAudio", "localAudio", "set_local_audio", json!({"value":value()?}), frame["value"].clone()),
            "session.audio.host" => ("hostAudio", "hostAudio", "set_host_audio", json!({"value":value()?}), frame["value"].clone()),
            "session.ime" => ("ime", "ime", "set_text_input", json!({"value":value()?}), frame["value"].clone()),
            "session.displays.switch" => {
                let id = frame["display"].as_str().ok_or("显示身份无效")?;
                let d = self.controls.host["outputs"].as_array().and_then(|a| a.iter().find(|d|d["id"]==id)).ok_or("显示目录已变化，请刷新")?;
                ("displays", "display", "switch_display", json!({"slot":d["index"]}), json!(id))
            }
            "session.tuning.bitrate" => {
                let percent = frame["percent"].as_u64().filter(|p| (1..=100).contains(p)).ok_or("码率比例无效")?;
                ("liveQuality", "bitrate", "set_bitrate", json!({"percent":percent}), json!(percent))
            }
            "session.clipboard.send" | "session.clipboard.receive" => {
                if features["clipboard"] != true { return Err("当前主机或查看器不支持双向文本剪贴板".into()); }
                let mut bytes = [0u8;16];
                if unsafe { libc::getrandom(bytes.as_mut_ptr().cast(), bytes.len(), 0) } != 16 { return Err("无法生成本次剪贴板授权".into()); }
                let permission: String = bytes.iter().map(|b|format!("{b:02x}")).collect();
                let send = action.ends_with("send");
                let id = if send { self.viewer.as_mut().unwrap().control_fields("clipboard_read", json!({"permission_id":permission}))? } else { String::new() };
                self.controls.pending = Some(Pending { kind:if send{"clipboardSend"}else{"clipboardReceive"}.into(), target:Value::Null,
                    id, permission, deadline:Instant::now()+Duration::from_secs(12) });
                if !send { if let Err(e) = self.clipboard_job(None) { self.controls.pending = None; return Err(e); } }
                return Ok(());
            }
            _ => return Err("会话控制尚不支持".into()),
        };
        if features[feature] != true { return Err("当前会话尚不支持该能力".into()); }
        let id = self.viewer.as_mut().unwrap().control_fields(command, fields)?;
        self.controls.pending = Some(Pending { kind:kind.into(), target, id, permission:String::new(), deadline:Instant::now()+Duration::from_secs(7) });
        Ok(())
    }
    pub fn poll_controls(&mut self) -> bool {
        let mut changed = false;
        if self.controls.job.as_ref().is_some_and(|j|j.is_finished()) {
            changed = true;
            let reply = self.controls.job.take().unwrap().join().unwrap_or_else(|_|Err("会话控制任务异常结束".into()));
            if self.rendered && !self.stopping && !self.controls.cancelled.load(Ordering::Acquire) {
                match reply {
                    Ok(Reply::State(state, clipboard)) => {
                        self.controls.host = state; self.controls.read = true;
                        if let Some(c) = clipboard { self.controls.clipboard_caps = c; }
                        if self.controls.viewer_caps["host_capabilities_required"] == true {
                            if let Err(e) = self.viewer.as_mut().unwrap().control_fields("update_host_capabilities",json!({"host_capabilities":self.controls.host["capabilities"]})) { self.controls.error = e; }
                        }
                        if let Some(p) = &self.controls.pending {
                            let confirmed = match p.kind.as_str() {
                                "display" => self.controls.host["outputs"].as_array().is_some_and(|a|a.iter().any(|d|d["id"]==p.target && d["current"]==true)),
                                "hostAudio" => self.controls.host["values"]["hostAudio"] == p.target,
                                "bitrate" => self.controls.host["values"]["percent"] == p.target, _ => false,
                            };
                            if confirmed { self.controls.pending = None; }
                            else { self.controls.refresh_at = Some(Instant::now()+Duration::from_millis(250)); }
                        } else if self.controls.host["settling"] == true && self.controls.settle_until.is_some_and(|t|Instant::now()<t) {
                            self.controls.refresh_at = Some(Instant::now()+Duration::from_millis(250));
                        }
                    }
                    Ok(Reply::Clipboard(reply)) => {
                        if let Some(p) = &mut self.controls.pending {
                            if reply["request_id"] == p.permission && p.kind == "clipboardReceive" {
                                match self.viewer.as_mut().unwrap().control_fields("clipboard_write",json!({"permission_id":p.permission,"text":reply["text"]})) {
                                    Ok(id) => p.id = id,
                                    Err(e) => { self.controls.error = e; self.controls.pending = None; }
                                }
                            } else if reply["request_id"] == p.permission && p.kind == "clipboardSend" {
                                self.controls.clipboard_done = "本机文本已复制到远端剪贴板".into(); self.controls.pending = None;
                            }
                        }
                    }
                    Err(e) => { self.controls.error = e; self.controls.pending = None; self.controls.refresh_at = None; }
                }
            }
        }
        if !self.rendered || self.stopping || self.failed { return changed; }
        if self.controls.pending.as_ref().is_some_and(|p|Instant::now() >= p.deadline) {
            self.controls.error = "操作超时，结果未确认；请读取状态后重试".into();
            self.controls.pending = None; self.controls.native_clipboard = None; self.controls.refresh_at = None; changed = true;
        }
        if self.controls.job.is_none() {
            if let Some(text) = self.controls.native_clipboard.take() {
                if let Err(e) = self.clipboard_job(Some(text)) { self.controls.error = e; self.controls.pending = None; }
                changed = true;
            } else if !self.controls.attempted || self.controls.refresh_at.is_some_and(|t|Instant::now() >= t) {
                self.controls.refresh_at = None;
                if let Err(e) = self.query_controls() { self.controls.error = e; }
                changed = true;
            }
        }
        changed
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn clipboard_requires_current_permission_and_never_publishes_content() {
        let mut c = Controls::new();
        c.pending = Some(Pending { kind:"clipboardSend".into(),target:Value::Null,id:"native-1".into(),
            permission:"current-action".into(),deadline:Instant::now()+Duration::from_secs(5) });
        let mut event=json!({"event":"clipboard_result","control_id":"native-1","permission_id":"old-action","operation":"read","ok":true,"text":"private text 中文"});
        c.event(&event);assert!(c.native_clipboard.is_none());
        event["permission_id"]="current-action".into();c.event(&event);
        assert_eq!(c.native_clipboard.as_ref().unwrap(),"private text 中文");
        for state in [c.tuning(),c.clipboard(),c.features(),c.displays()] { assert!(!state.to_string().contains("private text")); }
        c.cancel();c.event(&event);assert!(c.native_clipboard.is_none());
    }
    #[test]
    fn unsupported_native_or_host_controls_stay_unavailable() {
        let mut c=Controls::new();
        assert_eq!(c.features()["ime"],false);
        c.viewer_caps=json!({"controls":["set_text_input","set_local_audio","switch_display","set_host_audio","set_bitrate"]});
        assert_eq!(c.features()["ime"],true);
        assert_eq!(c.features()["displays"],false);
        c.host=json!({"capabilities":{"display_slots":[0],"host_audio":true,"bitrate":true}});
        assert_eq!(c.features()["displays"],true);
        assert_eq!(c.features()["clipboard"],false);
    }
}
