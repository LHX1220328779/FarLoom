//! Native controller identity, pairing and authenticated HTTPS session launch.
//! Linux/OpenSSL 3; one worker owns bounded I/O. It starts no viewer or Qt process.
mod account;
pub use account::{AccountIdentity, AccountGrant};
mod crypto;
mod files;
pub use files::FileChannel;
mod protocol;
mod settings;
mod transport;
mod types;
mod wire;

use serde_json::{json, Value};
use std::path::{Component, PathBuf};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    mpsc::{self, Receiver, SyncSender},
    Arc, Mutex,
};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};
pub use types::{
    BootstrapBinding, ConnectConsent, PairResult, PairingCode, RequestIdentity, ViewerBootstrap,
};

type Result<T> = std::result::Result<T, String>;
/// Product stream sizes. Window/viewport dimensions are independent of this contract.
pub fn supported_video_resolution(width: u32, height: u32) -> bool {
    matches!((width, height), (1920, 1080) | (2560, 1440) | (3840, 2160))
}
pub fn validate_video_resolution(width: u32, height: u32) -> Result<()> {
    check(supported_video_resolution(width, height),
        "此分辨率不再支持。请在画质设置选择 1080P、2K 或 4K，确认应用后重新连接；帧率和码率保持原值。")
}
fn check(condition: bool, message: &str) -> Result<()> {
    if condition {
        Ok(())
    } else {
        Err(message.into())
    }
}

enum Operation {
    Inspect,
    AccountInspect(AccountGrant),
    AccountConnect(AccountGrant, ConnectConsent, Value),
    Pair(PairingCode),
    Connect(ConnectConsent, Value),
}
struct Job {
    record: Value,
    request: RequestIdentity,
    cancelled: Arc<AtomicBool>,
    operation: Operation,
}
enum Message {
    Job(Job),
    Shutdown,
}
struct State {
    phase: &'static str,
    busy: bool,
    revision: u64,
    request: Option<RequestIdentity>,
    detail: String,
    error: bool,
    unreachable: bool,
    host: Value,
    requested: Value,
    cancelled: Option<Arc<AtomicBool>>,
    bootstrap: Option<ViewerBootstrap>,
    paired: Option<PairResult>,
    files: Option<Arc<files::Credentials>>,
}
impl State {
    fn new() -> Self {
        Self {
            phase: "idle",
            busy: false,
            revision: 0,
            request: None,
            detail: String::new(),
            error: false,
            unreachable: false,
            host: Value::Null,
            requested: Value::Null,
            cancelled: None,
            bootstrap: None,
            paired: None,
            files: None,
        }
    }
    fn snapshot(&self) -> Value {
        json!({"phase":self.phase,"busy":self.busy,"revision":self.revision,"detail":self.detail,"error":self.error,
        "unreachable":self.unreachable,
        "request_id":self.request.as_ref().map(|r|&r.request_id),"generation":self.request.as_ref().map(|r|r.generation),
        "consent_generation":self.request.as_ref().map(|r|r.consent_generation),"host":self.host,"requested":self.requested,
        "authenticated":!self.host.is_null(),"paired":self.host["paired"]==true,"rendered":false,
        "bootstrap_available":self.bootstrap.is_some(),"capabilities":{"inspect":true,"manualPairing":true,"launch":true,"resume":true,
            "discovery":false,"account":true,"files":false,"dns":false}})
    }
}
struct Shared {
    state: Mutex<State>,
    updates: SyncSender<()>,
    fence: Mutex<()>,
}
impl Shared {
    fn edit(&self, edit: impl FnOnce(&mut State)) {
        let mut s = self.state.lock().unwrap_or_else(|e| e.into_inner());
        edit(&mut s);
        s.revision += 1;
        drop(s);
        let _ = self.updates.try_send(());
    }
    fn current(&self, request: &RequestIdentity, cancelled: &AtomicBool) -> bool {
        !cancelled.load(Ordering::Acquire)
            && self
                .state
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .request
                .as_ref()
                == Some(request)
    }
}
pub struct Controller {
    shared: Arc<Shared>,
    commands: SyncSender<Message>,
    updates: Mutex<Receiver<()>>,
    worker: Option<JoinHandle<()>>,
    closed: bool,
}
impl Controller {
    /// `native_config_root` is XDG_CONFIG_HOME, otherwise HOME/.config, chosen by the shell.
    /// This constructor does not read or create any user identity/configuration.
    pub fn new(native_config_root: impl Into<PathBuf>) -> Result<Self> {
        let root = native_config_root.into();
        check(
            root.is_absolute()
                && root
                    .components()
                    .all(|c| matches!(c, Component::RootDir | Component::Normal(_))),
            "客户端配置根目录必须由原生层提供规范绝对路径",
        )?;
        let (tx, rx) = mpsc::sync_channel(2);
        let (utx, updates) = mpsc::sync_channel(1);
        let shared = Arc::new(Shared {
            state: Mutex::new(State::new()),
            updates: utx,
            fence: Mutex::new(()),
        });
        let owner = shared.clone();
        let worker = thread::Builder::new()
            .name("farloom-controller-auth".into())
            .spawn(move || run(root, owner, rx))
            .map_err(|_| "无法创建主控认证线程")?;
        Ok(Self {
            shared,
            commands: tx,
            updates: Mutex::new(updates),
            worker: Some(worker),
            closed: false,
        })
    }
    /// Read-only paired inspection; cannot create/replace identity or fallback to plaintext.
    pub fn inspect(&self, record: Value, request: RequestIdentity) -> Result<()> {
        self.submit(record, request, Operation::Inspect)
    }
    /// Explicit first-pair action. PIN display belongs only to core's current pairing panel.
    pub fn pair(&self, record: Value, request: RequestIdentity, code: PairingCode) -> Result<()> {
        self.submit(record, request, Operation::Pair(code))
    }
    /// Accept only the native-selected record, native consent and native viewer capabilities.
    pub fn connect(
        &self,
        record: Value,
        request: RequestIdentity,
        consent: ConnectConsent,
        caps: Value,
    ) -> Result<()> {
        consent.validate(&request)?;
        types::ViewerCaps::parse(&caps)?;
        self.submit(record, request, Operation::Connect(consent, caps))
    }
    pub fn inspect_account(&self, record: Value, request: RequestIdentity, grant: AccountGrant) -> Result<()> {
        check(grant.current(), "连接授权已失效")?;
        self.submit(record, request, Operation::AccountInspect(grant))
    }
    pub fn connect_account(&self, record: Value, request: RequestIdentity, consent: ConnectConsent, caps: Value, grant: AccountGrant) -> Result<()> {
        check(grant.current(), "连接授权已失效")?; consent.validate(&request)?; types::ViewerCaps::parse(&caps)?;
        self.submit(record, request, Operation::AccountConnect(grant, consent, caps))
    }
    fn submit(&self, record: Value, request: RequestIdentity, operation: Operation) -> Result<()> {
        check(!self.closed, "主控认证模块已关闭")?;
        request.validate()?;
        check(
            record.is_object()
                && record["address"].is_string()
                && serde_json::to_vec(&record)
                    .map_err(|_| "设备记录编码无效")?
                    .len()
                    <= 256 * 1024,
            "原生已选设备记录无效或过大",
        )?;
        wire::Endpoint::parse(record["address"].as_str().unwrap())?;
        let _fence = self.shared.fence.lock().map_err(|_| "请求取消状态异常")?;
        let mut state = self.shared.state.lock().map_err(|_| "认证状态异常")?;
        check(!state.busy, "上一认证请求尚未结束，请等待取消完成")?;
        if let Some(previous) = &state.request {
            check(
                request.generation > previous.generation
                    && request.request_id != previous.request_id,
                "请求代次或标识已过期",
            )?;
        }
        if let Some(previous) = &state.cancelled {
            previous.store(true, Ordering::Release);
        }
        let cancelled = Arc::new(AtomicBool::new(false));
        state.phase = match operation {
            Operation::Inspect | Operation::AccountInspect(_) => "inspecting",
            Operation::Pair(_) => "pairing",
            Operation::Connect(..) | Operation::AccountConnect(..) => "authenticating",
        };
        state.busy = true;
        state.error = false;
        state.unreachable = false;
        state.detail = "正在核实设备身份与授权".into();
        state.host = Value::Null;
        state.requested = Value::Null;
        state.bootstrap = None;
        state.paired = None;
        state.files = None;
        state.request = Some(request.clone());
        state.cancelled = Some(cancelled.clone());
        state.revision += 1;
        if self
            .commands
            .try_send(Message::Job(Job {
                record,
                request,
                cancelled,
                operation,
            }))
            .is_err()
        {
            state.busy = false;
            state.phase = "failed";
            state.error = true;
            state.detail = "认证线程未接受请求".into();
            return Err("认证线程未接受请求".into());
        }
        drop(state);
        let _ = self.shared.updates.try_send(());
        Ok(())
    }
    /// Cancels only this module's I/O and invalidates pending/taken bootstrap tokens.
    /// It never sends remote cancel/unpair. Core remains responsible for its owned viewer.
    pub fn cancel(&self) {
        let _fence = self.shared.fence.lock().unwrap_or_else(|e| e.into_inner());
        self.shared.edit(|s| {
            if let Some(cancel) = &s.cancelled {
                cancel.store(true, Ordering::Release);
            }
            s.bootstrap = None;
            s.paired = None;
            s.files = None;
            s.phase = if s.busy { "cancelling" } else { "cancelled" };
            s.detail = "已取消本地请求；远端应用保持原样".into();
            s.error = false;
            s.host = Value::Null;
        });
    }
    pub fn snapshot(&self) -> Value {
        self.shared
            .state
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .snapshot()
    }
    pub fn poll(&self) -> bool {
        let receiver = self.updates.lock().unwrap_or_else(|e| e.into_inner());
        let mut changed = false;
        while receiver.try_recv().is_ok() {
            changed = true;
        }
        changed
    }
    pub fn take_bootstrap(&self) -> Option<ViewerBootstrap> {
        let mut s = self.shared.state.lock().unwrap_or_else(|e| e.into_inner());
        if s.cancelled
            .as_ref()
            .is_none_or(|c| c.load(Ordering::Acquire))
        {
            s.bootstrap = None;
            return None;
        }
        s.bootstrap.take()
    }
    pub fn take_pair_result(&self) -> Option<PairResult> {
        let mut s = self.shared.state.lock().unwrap_or_else(|e| e.into_inner());
        if s.cancelled
            .as_ref()
            .is_none_or(|c| c.load(Ordering::Acquire))
        {
            s.paired = None;
            return None;
        }
        s.paired.take()
    }
    /// Call off the UI thread. On timeout keep this object and retry; do not claim I/O is gone.
    pub fn shutdown(&mut self, timeout: Duration) -> Result<()> {
        self.cancel();
        if !self.closed {
            self.commands
                .try_send(Message::Shutdown)
                .map_err(|_| "认证线程关闭请求未接受")?;
            self.closed = true;
        }
        let until = Instant::now() + timeout;
        while self.worker.as_ref().is_some_and(|w| !w.is_finished()) {
            check(Instant::now() < until, "认证请求仍在取消，尚未完成线程回收")?;
            thread::sleep(Duration::from_millis(20));
        }
        if let Some(worker) = self.worker.take() {
            worker.join().map_err(|_| "认证线程异常退出")?;
        }
        Ok(())
    }
}
impl Drop for Controller {
    fn drop(&mut self) {
        let _ = self.shutdown(Duration::from_secs(2));
    }
}
fn run(root: PathBuf, shared: Arc<Shared>, receiver: Receiver<Message>) {
    let mut network = transport::Network;
    while let Ok(message) = receiver.recv() {
        let Message::Job(job) = message else { break };
        let mut before_launch = true;
        let mut stage = |phase: &str| {
            if matches!(phase, "launching" | "resuming") { before_launch = false; }
            if shared.current(&job.request, &job.cancelled) {
                shared.edit(|s| {
                    s.detail = match phase {
                        "waiting_for_host_approval" => "请在被控端明确批准本次配对",
                        "verifying_pairing_challenge" => "正在校验配对挑战与签名",
                        "verifying_paired_host" => "正在核对新配对的 TLS 身份",
                        "launching" => "正在请求主机启动串流",
                        "resuming" => "正在恢复明确同意的现存会话",
                        _ => "正在核对设备身份与当前应用",
                    }
                    .into()
                });
            }
        };
        let result: Result<(
            Value,
            Value,
            Option<ViewerBootstrap>,
            Option<PairResult>,
            &'static str,
            Option<files::Credentials>,
        )> = match job.operation {
            Operation::AccountInspect(grant) => protocol::inspect_account(&grant, &job.cancelled, &mut network)
                .map(|r| (r.public, Value::Null, None, None, "inspected", None)),
            Operation::AccountConnect(grant, consent, caps) => protocol::connect_account(&grant, &job.record, &job.request, &consent, &caps, job.cancelled.clone(), &mut network, &mut stage)
                .map(|r| (r.public["host"].clone(), r.public["requested"].clone(), Some(r.bootstrap), None, "launch_ready", Some(r.files))),
            Operation::Inspect => {
                protocol::inspect(&root, &job.record, &job.cancelled, &mut network)
                    .map(|r| (r.public, Value::Null, None, None, "inspected", None))
            }
            Operation::Pair(code) => protocol::pair(
                &root,
                &job.record,
                &job.request,
                code,
                &job.cancelled,
                &shared.fence,
                &mut network,
                &mut stage,
            )
            .map(|r| (r.public, Value::Null, None, Some(r.result), "paired", None)),
            Operation::Connect(consent, caps) => protocol::connect(
                &root,
                &job.record,
                &job.request,
                &consent,
                &caps,
                job.cancelled.clone(),
                &mut network,
                &mut stage,
            )
            .map(|r| {
                (
                    r.public["host"].clone(),
                    r.public["requested"].clone(),
                    Some(r.bootstrap),
                    None,
                    "launch_ready",
                    Some(r.files),
                )
            }),
        };
        shared.edit(|s| {
            if s.request.as_ref() != Some(&job.request) {
                return;
            }
            s.busy = false;
            if job.cancelled.load(Ordering::Acquire) {
                s.phase = "cancelled";
                s.detail = "本地请求已取消，迟到结果已丢弃".into();
                s.error = false;
                s.bootstrap = None;
                s.paired = None;
                s.host = Value::Null;
                return;
            }
            match result {
                Ok((host, requested, bootstrap, paired, phase, files)) => {
                    s.host = host;
                    s.requested = requested;
                    s.bootstrap = bootstrap;
                    s.paired = paired;
                    s.files = files.map(Arc::new);
                    s.phase = phase;
                    s.error = false;
                    s.detail = match phase {
                        "launch_ready" => "主机已确认本次启动，等待原生查看器连接",
                        "paired" => "配对已完成并保存精确主机身份",
                        _ => "已核实保存的设备身份与当前应用",
                    }
                    .into();
                }
                Err(error) => {
                    s.phase = "failed";
                    s.error = true;
                    // Never resubmit an uncertain launch or a TLS rejection.
                    s.unreachable = before_launch &&
                        matches!(error.as_str(), transport::UNREACHABLE | transport::REQUEST_TIMEOUT);
                    s.detail = error;
                    s.bootstrap = None;
                    s.paired = None;
                    s.host = Value::Null;
                }
            }
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn request(generation: u64) -> RequestIdentity {
        RequestIdentity {
            request_id: format!("request-{generation}"),
            generation,
            consent_generation: generation,
        }
    }
    #[test]
    fn idle_constructor_and_missing_identity_do_not_create_config() {
        let root = settings::temp();
        let mut controller = Controller::new(root.clone()).unwrap();
        assert_eq!(controller.snapshot()["busy"], false);
        assert!(!root.join("Moonlight Game Streaming Project").exists());
        controller
            .inspect(json!({"address":"127.0.0.1"}), request(1))
            .unwrap();
        let until = Instant::now() + Duration::from_secs(2);
        while controller.snapshot()["busy"] == true {
            assert!(Instant::now() < until);
            thread::sleep(Duration::from_millis(10));
        }
        assert_eq!(controller.snapshot()["phase"], "failed");
        assert!(controller.take_bootstrap().is_none());
        assert!(controller
            .inspect(json!({"address":"127.0.0.1"}), request(1))
            .is_err());
        assert!(!root.join("Moonlight Game Streaming Project").exists());
        controller.shutdown(Duration::from_secs(1)).unwrap();
        std::fs::remove_dir_all(root).unwrap();
    }
}

#[cfg(test)] mod files_tests;
