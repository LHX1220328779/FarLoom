//! Opaque authorization from the *successful native launch/resume* operation.
//! Not constructible from a JSON snapshot. No credential/endpoint getters.
use crate::{check, crypto::Identity, transport, wire::Endpoint, Controller, RequestIdentity, Result, Shared};
use serde_json::Value;
use std::sync::{atomic::{AtomicBool, Ordering}, Arc};
use std::time::Duration;

pub(crate) struct Credentials {
    pub identity: Identity,
    pub endpoint: Endpoint,
    pub pin: Vec<u8>,
    pub host_uuid: String,
}
pub struct FileChannel {
    shared: Arc<Shared>, credentials: Arc<Credentials>, request: RequestIdentity,
    cancelled: Arc<AtomicBool>,
    bitrate_connection: transport::BitrateConnection,
}
impl Controller {
    pub fn file_channel(&self, request: &RequestIdentity) -> Result<FileChannel> {
        let _fence = self.shared.fence.lock().map_err(|_| "会话状态异常")?;
        let state = self.shared.state.lock().map_err(|_| "会话状态异常")?;
        check(!self.closed && !state.busy && state.phase == "launch_ready" && state.request.as_ref() == Some(request), "当前会话尚未完成原生授权启动")?;
        let cancelled = state.cancelled.as_ref().ok_or("当前会话已失效")?.clone();
        check(!cancelled.load(Ordering::Acquire), "当前会话已失效")?;
        let credentials = state.files.as_ref().ok_or("当前会话不提供文件通道")?.clone();
        Ok(FileChannel { shared: self.shared.clone(), credentials, request: request.clone(), cancelled,
            bitrate_connection: transport::BitrateConnection::default() })
    }
}
impl FileChannel {
    /// Current launch-bound media control; the Host returns its reserved command.
    pub fn bitrate(&mut self, body: &Value, cancelled: &AtomicBool) -> Result<Value> {
        let result = self.bitrate_request(body, cancelled);
        if result.is_err() { self.bitrate_connection.clear(); }
        result
    }
    fn bitrate_request(&mut self, body: &Value, cancelled: &AtomicBool) -> Result<Value> {
        check(self.active(), "当前码率会话已失效")?;
        check(matches!(body["op"].as_str(),Some("status" | "set")), "码率操作无效")?;
        let c = &self.credentials;
        let mut reply = self.bitrate_connection.post(&c.endpoint, &c.identity, &c.pin, body,
            cancelled, &self.cancelled)?;
        check(self.active(), "码率响应所属连接已改变")?;
        if reply.get("snapshot").is_some() {
            reply["snapshot"] = crate::wire::bitrate_confirmation(&reply["snapshot"])?;
        }
        Ok(reply)
    }
    pub fn request(&self) -> &RequestIdentity { &self.request }
    pub fn host_uuid(&self) -> &str { &self.credentials.host_uuid }
    pub fn active(&self) -> bool {
        if self.cancelled.load(Ordering::Acquire) { return false; }
        let state = self.shared.state.lock().unwrap_or_else(|e| e.into_inner());
        state.phase == "launch_ready" && state.request.as_ref() == Some(&self.request)
            && state.files.as_ref().is_some_and(|c| Arc::ptr_eq(c, &self.credentials))
    }
    /// Only the fixed files endpoint; TLS authenticates before request bytes are sent.
    pub fn post_files(&mut self, body: &Value, cancelled: &AtomicBool, timeout: Duration) -> Result<Value> {
        check(self.active(), "files_session_expired")?;
        check(!cancelled.load(Ordering::Acquire), "files_cancelled")?;
        check(timeout > Duration::ZERO && timeout <= Duration::from_secs(15), "files_invalid_timeout")?;
        transport::post_files(&self.credentials.endpoint, &self.credentials.identity, &self.credentials.pin,
            body, cancelled, &self.cancelled, timeout)
    }
    pub fn with_authority(&self, run: &mut dyn FnMut() -> Result<()>) -> Result<()> {
        let _fence = self.shared.fence.lock().map_err(|_| "files_session_expired")?;
        check(self.active(), "files_session_expired")?;
        run()
    }
    /// Low-frequency controls share exactly the launch-bound mTLS authority.
    /// Response fields are validated before they can change a workbench capability.
    pub fn media_state(&mut self, cancelled: &AtomicBool) -> Result<Value> {
        use crate::transport::Transport;
        check(self.active(), "当前控制会话已失效")?;
        let c = &self.credentials;
        let query = crate::wire::query(&[("uniqueid", c.identity.unique_id.clone()),
            ("uuid", crate::crypto::hex(&crate::crypto::random::<16>()?)), ("farloom_displays", "1".into())]);
        let bytes = transport::Network.get(&c.endpoint, &c.identity, Some(&c.pin), "serverinfo", &query,
            &transport::Deadline { until: std::time::Instant::now() + Duration::from_secs(4),
                cancelled, also_cancelled: Some(&self.cancelled) })?;
        let info = crate::wire::ServerInfo::parse(&bytes, Some(&c.host_uuid))?;
        check(info.https == c.endpoint.https && self.active(), "控制响应所属会话已改变")?;
        crate::wire::media_state(&bytes)
    }
    /// Text stays on native pipes and pinned HTTPS, never in public snapshots.
    pub fn clipboard(&mut self, body: &Value, cancelled: &AtomicBool) -> Result<Value> {
        check(self.active(), "当前剪贴板会话已失效")?;
        let op = body["op"].as_str().ok_or("剪贴板动作无效")?;
        check(matches!(op, "capabilities" | "read" | "write"), "剪贴板动作无效")?;
        let keys: &[&str] = if op == "capabilities" { &["op"] } else if op == "read" {
            &["op", "generation", "request_id", "consent"]
        } else { &["op", "generation", "request_id", "consent", "text"] };
        check(body.as_object().is_some_and(|o| o.keys().all(|k| keys.contains(&k.as_str()))), "剪贴板字段无效")?;
        if op != "capabilities" {
            check(body["consent"] == true && body["request_id"].as_str().is_some_and(|s| !s.is_empty() && s.len() <= 128)
                && body["generation"].is_string(), "本次剪贴板同意已失效")?;
        }
        if op == "write" { valid_text(&body["text"])?; }
        let c = &self.credentials;
        let reply = transport::post_private(&c.endpoint, &c.identity, &c.pin, "clipboard", body,
            cancelled, &self.cancelled, Duration::from_secs(5))?;
        check(self.active(), "剪贴板响应已过期")?;
        check(reply["ok"] == true, "主机未完成剪贴板操作，请重新操作")?;
        if op != "capabilities" {
            check(reply["generation"] == body["generation"] && reply["request_id"] == body["request_id"]
                && reply["op"] == op, "剪贴板响应不属于本次同意")?;
        }
        if op == "read" { valid_text(&reply["text"])?; }
        Ok(reply)
    }
}
fn valid_text(value: &Value) -> Result<()> {
    check(value.as_str().is_some_and(|s| s.len() <= 16384 && !s.contains('\0')), "剪贴板不是受支持的纯文本或超出16KB")
}
