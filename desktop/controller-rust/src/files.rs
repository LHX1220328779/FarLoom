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
}
impl Controller {
    pub fn file_channel(&self, request: &RequestIdentity) -> Result<FileChannel> {
        let _fence = self.shared.fence.lock().map_err(|_| "会话状态异常")?;
        let state = self.shared.state.lock().map_err(|_| "会话状态异常")?;
        check(!self.closed && !state.busy && state.phase == "launch_ready" && state.request.as_ref() == Some(request), "当前会话尚未完成原生授权启动")?;
        let cancelled = state.cancelled.as_ref().ok_or("当前会话已失效")?.clone();
        check(!cancelled.load(Ordering::Acquire), "当前会话已失效")?;
        let credentials = state.files.as_ref().ok_or("当前会话不提供文件通道")?.clone();
        Ok(FileChannel { shared: self.shared.clone(), credentials, request: request.clone(), cancelled })
    }
}
impl FileChannel {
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
}
