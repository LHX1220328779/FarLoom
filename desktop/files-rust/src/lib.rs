//! Qt-free controller of the existing Sunshine files v1 protocol.
//! No settings, identity loading, GUI, listener, shell command or runtime child.
mod native;
mod transfer;
#[cfg(all(test, feature = "test-support"))] mod tests;
#[cfg(feature = "test-support")] pub mod fixture;

use serde_json::{json, Value};
use std::{path::{Component, PathBuf}, sync::{atomic::{AtomicBool, Ordering}, mpsc::{self, Receiver, SyncSender}, Arc, Mutex}, thread::{self, JoinHandle}, time::{Duration, Instant}};

pub type Result<T> = std::result::Result<T, Error>;
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Failure { Local, Remote, Transport, Cancelled, Stale }
#[derive(Clone, Debug)]
pub struct Error { pub kind: Failure, pub code: String }
impl Error {
    pub fn new(kind: Failure, code: &str) -> Self {
        let safe = !code.is_empty() && code.len() <= 80 && code.bytes().all(|b| b.is_ascii_lowercase() || b == b'_');
        Self { kind, code: if safe { code.into() } else { "transfer_failed".into() } }
    }
    pub fn local(code: &str) -> Self { Self::new(Failure::Local, code) }
    pub fn transport() -> Self { Self::new(Failure::Transport, "network_failed") }
    pub fn cancelled() -> Self { Self::new(Failure::Cancelled, "cancelled") }
    pub fn stale() -> Self { Self::new(Failure::Stale, "session_expired") }
    pub fn message(&self) -> &'static str {
        match self.code.as_str() {
            "cancelled" => "已取消；未完成的项目不会提交。",
            "session_expired" | "session_required" | "grant_expired" | "unauthorized" | "transfer_expired" => "会话或文件授权已失效，请重新读取当前授权并选择项目。",
            "unsupported" => "对方当前版本不支持文件传输。",
            "digest_mismatch" | "source_changed" | "source_changed_or_denied" | "source_truncated" => "内容检查未通过或源项目已改变；未提交，请确认源项目后重试。",
            "transfer_busy" => "上一文件操作尚未结束，请稍后重试。",
            "invalid_path" | "directory_denied_or_link" | "choose_source" | "choose_directory" | "invalid_selection" => "无法访问所选文件或目录，请重新选择普通文件或目录。",
            _ => "传输未完成，请检查连接、所选项目和可用空间后重试。",
        }
    }
}
impl std::fmt::Display for Error { fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result { f.write_str(self.message()) } }
impl std::error::Error for Error {}
pub(crate) fn check(ok: bool, code: &str) -> Result<()> { if ok { Ok(()) } else { Err(Error::local(code)) } }
pub fn valid_id(value: &str) -> bool { value.len() == 32 && value.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)) }

/// Created only from core's current native RequestIdentity + authenticated host UUID.
/// Intentionally has no Deserialize implementation.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Binding { pub request_id: String, pub generation: u64, pub consent_generation: u64, pub host_uuid: String }
impl Binding {
    fn valid(&self) -> bool {
        let name = |s: &str| !s.is_empty() && s.len() <= 128 && s.bytes().all(|b| b.is_ascii_alphanumeric() || b"-_.:".contains(&b));
        name(&self.request_id) && name(&self.host_uuid) && (1..=9_007_199_254_740_991).contains(&self.generation) && (1..=9_007_199_254_740_991).contains(&self.consent_generation)
    }
}

/// Implemented by the opaque controller FileChannel adapter. Implementations must
/// authenticate the saved exact server leaf and original client certificate for
/// every POST and reject stale native launch/resume generations. They must never
/// accept renderer flags, paths, secrets, endpoints or a caller-selected URL.
pub trait Channel: Send {
    fn binding(&self) -> &Binding;
    fn active(&self) -> bool;
    fn post(&mut self, body: &Value, cancelled: &AtomicBool, timeout: Duration) -> Result<Value>;
    /// Hold the native session cancellation fence while running the bounded atomic
    /// local rename. Do not do hashing, fsync, network I/O or directory scans here.
    fn with_authority(&self, run: &mut dyn FnMut() -> Result<()>) -> Result<()>;
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SelectionKind { File, Folder, Destination }
/// A result of the existing native file chooser, not a renderer-supplied path.
/// Keep it out of JSON snapshots and construct it only after chooser acceptance.
pub struct Selection { path: PathBuf, kind: SelectionKind }
impl Selection {
    pub fn from_native_picker(path: PathBuf, kind: SelectionKind) -> Result<Self> {
        let s = path.to_str().ok_or_else(|| Error::local("invalid_path"))?;
        check(path.is_absolute() && s.len() > 1 && s.len() <= 1024 && !s.chars().any(char::is_control)
            && path.components().all(|c| matches!(c, Component::RootDir | Component::Normal(_))) && !s.contains(['\\', ':']), "invalid_path")?;
        Ok(Self { path, kind })
    }
}
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Conflict { Rename, Skip }
impl Conflict { pub fn as_str(self) -> &'static str { match self { Self::Rename => "rename", Self::Skip => "skip" } } }
pub enum Operation {
    Refresh,
    Transfer { selection: Selection, generation: String, grant: String, conflict: Conflict },
}

struct Token { cancelled: AtomicBool, fence: Mutex<()> }
impl Token {
    fn new() -> Self { Self { cancelled: AtomicBool::new(false), fence: Mutex::new(()) } }
    fn cancel(&self) { let _fence = self.fence.lock().unwrap_or_else(|e| e.into_inner()); self.cancelled.store(true, Ordering::Release); }
    fn check(&self, channel: &dyn Channel) -> Result<()> {
        if self.cancelled.load(Ordering::Acquire) { return Err(Error::cancelled()); }
        if !channel.active() { return Err(Error::stale()); }
        Ok(())
    }
    fn commit(&self, channel: &dyn Channel, run: &mut dyn FnMut() -> Result<()>) -> Result<()> {
        // The module fence and controller fence are never acquired in the reverse order.
        let _guard = self.fence.lock().map_err(|_| Error::cancelled())?;
        self.check(channel)?;
        channel.with_authority(run)
    }
}
struct View {
    binding: Option<Binding>, token: Option<Arc<Token>>, job: u64,
    phase: &'static str, busy: bool, revision: u64, bytes: u64, total: u64,
    message: String, error: String, caps: Value,
}
impl View {
    fn new() -> Self { Self { binding: None, token: None, job: 0, phase: "idle", busy: false, revision: 0, bytes: 0, total: 0, message: String::new(), error: String::new(), caps: Value::Null } }
    fn snapshot(&self) -> Value {
        json!({"phase":self.phase,"busy":self.busy,"bytes":self.bytes,"total":self.total,"message":self.message,"error":self.error,
            "generation":self.caps["generation"],"peer":self.caps["peer"],"grants":self.caps.get("grants").cloned().unwrap_or_else(|| json!([])),
            "revision":self.revision,"available":self.binding.is_some(),"supported":!self.caps.is_null()})
    }
}
struct Shared { state: Mutex<View>, updates: SyncSender<()> }
impl Shared {
    fn edit(&self, job: Option<u64>, edit: impl FnOnce(&mut View)) {
        let mut state = self.state.lock().unwrap_or_else(|e| e.into_inner());
        if job.is_some_and(|j| j != state.job) { return; }
        edit(&mut state); state.revision += 1; drop(state); let _ = self.updates.try_send(());
    }
}
struct Job { id: u64, channel: Box<dyn Channel>, token: Arc<Token>, operation: Operation }
enum Command { Work(Job), Shutdown }

/// One bounded disk/network worker, no periodic idle polling. Core owns binding,
/// cancellation on viewer end/reload/close, and mapping revisions to workbench-state.
pub struct Files {
    shared: Arc<Shared>, commands: SyncSender<Command>, updates: Mutex<Receiver<()>>,
    worker: Option<JoinHandle<()>>, closed: bool,
}
impl Files {
    pub fn new() -> Result<Self> {
        let (commands, receiver) = mpsc::sync_channel(1);
        let (notifications, updates) = mpsc::sync_channel(1);
        let shared = Arc::new(Shared { state: Mutex::new(View::new()), updates: notifications });
        let worker_shared = shared.clone();
        let worker = thread::Builder::new().name("farloom-files".into()).spawn(move || {
            while let Ok(Command::Work(job)) = receiver.recv() { transfer::run(&worker_shared, job); }
        }).map_err(|_| Error::local("worker_unavailable"))?;
        Ok(Self { shared, commands, updates: Mutex::new(updates), worker: Some(worker), closed: false })
    }
    /// Called only after core has matched the native viewer's real rendered event.
    /// Rebinding invalidates all old capabilities and chooser responses.
    pub fn bind(&self, binding: Binding) -> Result<()> {
        check(!self.closed && binding.valid(), "session_expired")?;
        let old = {
            let state = self.shared.state.lock().unwrap_or_else(|e| e.into_inner());
            if state.binding.as_ref() == Some(&binding) { return Ok(()); }
            state.token.clone()
        };
        if let Some(token) = old { token.cancel(); }
        self.shared.edit(None, |s| { s.binding = Some(binding); s.job += 1; s.phase = "idle"; s.busy = false;
            s.caps = Value::Null; s.bytes = 0; s.total = 0; s.message.clear(); s.error.clear(); s.token = None; });
        Ok(())
    }
    pub fn unbind(&self) {
        self.cancel();
        self.shared.edit(None, |s| { s.binding = None; s.job += 1; s.caps = Value::Null; s.phase = "idle"; s.busy = false;
            s.bytes = 0; s.total = 0; s.message = "当前会话已结束，文件授权已失效。".into(); s.error.clear(); });
    }
    pub fn submit(&self, channel: Box<dyn Channel>, operation: Operation) -> Result<()> {
        check(!self.closed && channel.active(), "session_expired")?;
        let mut state = self.shared.state.lock().unwrap_or_else(|e| e.into_inner());
        check(state.binding.as_ref() == Some(channel.binding()), "session_expired")?;
        check(!state.busy, "transfer_busy")?;
        if let Operation::Transfer { generation, grant, selection, .. } = &operation {
            check(valid_id(generation) && valid_id(grant) && state.caps["generation"] == *generation, "session_expired")?;
            let direction = if selection.kind == SelectionKind::Destination { "send" } else { "receive" };
            check(state.caps["grants"].as_array().is_some_and(|grants| grants.iter().any(|g| g["id"] == *grant && g["direction"] == direction)), "grant_expired")?;
        }
        let token = Arc::new(Token::new()); state.job += 1;
        let id = state.job;
        state.token = Some(token.clone()); state.phase = "preparing"; state.busy = true;
        state.bytes = 0; state.total = 0; state.message = "正在核实当前文件授权…".into(); state.error.clear(); state.revision += 1;
        if self.commands.try_send(Command::Work(Job { id, channel, token, operation })).is_err() {
            state.busy = false; state.phase = "failed"; state.error = "transfer_busy".into(); return Err(Error::local("transfer_busy"));
        }
        drop(state); let _ = self.shared.updates.try_send(()); Ok(())
    }
    pub fn cancel(&self) {
        let token = self.shared.state.lock().unwrap_or_else(|e| e.into_inner()).token.clone();
        if let Some(token) = token { token.cancel(); }
    }
    pub fn snapshot(&self) -> Value { self.shared.state.lock().unwrap_or_else(|e| e.into_inner()).snapshot() }
    pub fn poll(&self) -> bool {
        let receiver = self.updates.lock().unwrap_or_else(|e| e.into_inner()); let mut changed = false;
        while receiver.try_recv().is_ok() { changed = true; } changed
    }
    /// Off UI thread. A timeout retains the owner and must not be called success.
    pub fn shutdown(&mut self, timeout: Duration) -> Result<()> {
        self.unbind();
        if !self.closed {
            self.commands.try_send(Command::Shutdown).map_err(|_| Error::local("transfer_busy"))?;
            self.closed = true;
        }
        let until = Instant::now() + timeout;
        while self.worker.as_ref().is_some_and(|w| !w.is_finished()) {
            check(Instant::now() < until, "shutdown_pending")?;
            thread::sleep(Duration::from_millis(10));
        }
        if let Some(worker) = self.worker.take() { worker.join().map_err(|_| Error::local("worker_failed"))?; }
        Ok(())
    }
}
impl Drop for Files { fn drop(&mut self) { let _ = self.shutdown(Duration::from_secs(2)); } }
