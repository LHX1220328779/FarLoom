//! Linux Sunshine host ownership and explicit authorization, independent of any UI toolkit.
//! Construct on the native side. Poll notifications/snapshot revisions from the shell; the
//! sole worker thread owns the child, profile lock and all bounded TLS I/O.
#![cfg(target_os = "linux")]

mod account;
pub use account::AccountHost;
mod api;
mod files;
pub use files::FileTicket;
mod authorization;
mod engine;
mod network;
mod process;
mod profile;
mod tls;

use serde_json::{json, Value};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{
    mpsc::{self, Receiver, SyncSender},
    Arc, Mutex, MutexGuard,
};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

type Result<T> = std::result::Result<T, String>;
fn ensure(condition: bool, message: &str) -> Result<()> {
    if condition {
        Ok(())
    } else {
        Err(message.into())
    }
}

struct View {
    account_identity: Option<Value>,
    phase: &'static str,
    owned: bool,
    busy: bool,
    detail: String,
    error: bool,
    address: String,
    network: String,
    page: String,
    approving: bool,
    confirm_exit: bool,
    exiting: bool,
    requests: Vec<Value>,
    clients: Vec<Value>,
    pid: Option<u32>,
    last_exit: Value,
    generation: u64,
    revision: u64,
    epoch: u64,
    files: Value,
}
impl View {
    fn new() -> Self {
        Self {
            account_identity: None,
            phase: "stopped",
            owned: false,
            busy: false,
            detail: String::new(),
            error: false,
            address: String::new(),
            network: String::new(),
            page: String::new(),
            approving: false,
            confirm_exit: false,
            exiting: false,
            requests: Vec::new(),
            clients: Vec::new(),
            pid: None,
            last_exit: Value::Null,
            generation: 0,
            revision: 0,
            epoch: 0,
            files: json!({"busy":false,"sessions":[]}),
        }
    }
    fn snapshot(&self) -> Value {
        json!({"available":true,"busy":self.busy,"active":self.owned,"ready":self.phase=="running",
            "detail":self.detail,"error":self.error,"address":if self.phase=="running" {&self.address} else {""},
            "network":self.network,"page":self.page,"approving":self.approving,"confirmExit":self.confirm_exit,
            "requests":self.requests,"clients":self.clients,"phase":self.phase,"ownedPid":self.pid,"lastExit":self.last_exit,
            "generation":self.generation,"revision":self.revision,"files":self.files,"exitReady":self.exiting && !self.owned,
            "capabilities":{"lifecycle":true,"manualPairing":true,"rejectPairing":true,"clientAccess":true,"revoke":true,
                "accountLeases":true,"assistanceCodes":true,"files":true,"discovery":false,"customApps":false}})
    }
}
struct Shared {
    state: Mutex<View>,
    cancel: AtomicBool,
    quit: AtomicBool,
    updates: SyncSender<()>,
}
impl Shared {
    fn view(&self) -> MutexGuard<'_, View> {
        self.state.lock().unwrap_or_else(|e| e.into_inner())
    }
    fn edit(&self, f: impl FnOnce(&mut View)) {
        let mut state = self.view();
        f(&mut state);
        state.revision += 1;
        drop(state);
        let _ = self.updates.try_send(());
    }
}
enum Action {
    Account { identity: Value, certificates: Vec<String>, cancel: Arc<AtomicBool>, reply: SyncSender<Result<()>> },
    Start(String),
    Pair(u64),
    Clients(u64),
    Approve {
        target: String,
        pin: String,
        alias: String,
        epoch: u64,
    },
    Reject { target: String, epoch: u64 },
    Access {
        target: String,
        expected: bool,
        epoch: u64,
    },
    Revoke {
        target: String,
        epoch: u64,
    },
    Files { body: Value, generation: u64 },
    Wake,
}

/// One native application instance. Never pass runtime/profile paths from a renderer.
pub struct Host {
    shared: Arc<Shared>,
    commands: SyncSender<Action>,
    updates: Mutex<Receiver<()>>,
    worker: Option<JoinHandle<()>>,
}
impl Host {
    /// Starts only the owner thread; no product child, network connection or profile write.
    /// Expected profile: $XDG_CONFIG_HOME/farloom/host (otherwise $HOME/.config/farloom/host).
    /// Expected runtime: the native adapter's validated non-Qt runtime with bin/sunshine,
    /// lib/ and the existing format-1 amd64 manifest.json. There is no legacy-console fallback.
    pub fn new(profile: impl Into<PathBuf>, runtime: impl Into<PathBuf>) -> Result<Self> {
        let profile = profile.into();
        let runtime = runtime.into();
        ensure(
            profile::clean_absolute(&profile) && profile::clean_absolute(&runtime),
            "配置与运行时路径必须由原生层提供规范绝对路径",
        )?;
        let (commands, rx) = mpsc::sync_channel(4);
        let (tx, updates) = mpsc::sync_channel(1);
        let shared = Arc::new(Shared {
            state: Mutex::new(View::new()),
            cancel: AtomicBool::new(false),
            quit: AtomicBool::new(false),
            updates: tx,
        });
        let owner = Arc::clone(&shared);
        let worker = thread::Builder::new()
            .name("farloom-host-owner".into())
            .spawn(move || run(owner, rx, profile, runtime))
            .map_err(|_| "无法创建本机服务管理线程")?;
        Ok(Self {
            shared,
            commands,
            updates: Mutex::new(updates),
            worker: Some(worker),
        })
    }
    /// Safe public localHost state. No credentials, PIN, certificate or CSRF token is exposed.
    pub fn account_bridge(&self) -> AccountHost { AccountHost { shared: self.shared.clone(), commands: self.commands.clone() } }
    pub fn snapshot(&self) -> Value {
        self.shared.view().snapshot()
    }
    /// Coalesced change notification. Read snapshot after true and publish through core revision.
    pub fn poll(&self) -> bool {
        let receiver = self.updates.lock().unwrap_or_else(|e| e.into_inner());
        let mut changed = false;
        while receiver.try_recv().is_ok() {
            changed = true;
        }
        changed
    }
    /// Accepted actions are asynchronous. `Ok(())` means accepted, never remote success.
    /// The snapshot's busy/detail/error/phase and monotonic revision report completion.
    pub fn dispatch(&self, action: &str, packet: &Value) -> Result<()> {
        ensure(packet.is_object(), "主机动作参数必须为对象")?;
        ensure(!self.shared.quit.load(Ordering::Acquire), "主机管理已关闭")?;
        if action == "host.start" {
            return start_shared(&self.shared, &self.commands, packet.get("network").and_then(Value::as_str).unwrap_or(""));
        }
        match action {
            "host.stop" => {
                self.stop();
                return Ok(());
            }
            "host.back" => {
                self.shared.edit(|s| {
                    s.page.clear();
                    s.requests.clear();
                    s.clients.clear();
                    s.epoch += 1;
                });
                return Ok(());
            }
            "host.exit" => {
                let value = packet["value"].as_bool().ok_or("退出确认值无效")?;
                {
                    let s = self.shared.view();
                    ensure(s.confirm_exit, "没有待确认的本机退出")?;
                }
                self.shared.edit(|s| {
                    s.confirm_exit = false;
                    s.exiting = value;
                });
                if value {
                    self.stop();
                }
                return Ok(());
            }
            "host.start" | "host.pair" | "host.clients" | "host.approve" | "host.reject" | "host.access"
            | "host.revoke" => {}
            _ => return Err("此本机操作尚未迁移；未调用旧服务".into()),
        }
        let mut view = self.shared.view();
        ensure(!view.busy, "上一主机动作尚未完成")?;
        let command = match action {
            _ => {
                ensure(view.phase == "running", "本机服务尚未就绪")?;
                match action {
                    "host.pair" => {
                        view.page = "pair".into();
                        view.epoch += 1;
                        view.requests.clear();
                        view.clients.clear();
                        Action::Pair(view.epoch)
                    }
                    "host.clients" => {
                        view.page = "clients".into();
                        view.epoch += 1;
                        view.requests.clear();
                        view.clients.clear();
                        Action::Clients(view.epoch)
                    }
                    "host.reject" => {
                        ensure(view.page == "pair", "配对页面已改变")?;
                        let target = field(packet, "target", 32)?;
                        ensure(view.requests.iter().any(|r|r["id"] == target), "配对请求已过期")?;
                        Action::Reject { target, epoch: view.epoch }
                    }
                    "host.approve" => {
                        ensure(view.page == "pair", "配对页面已改变")?;
                        let target = field(packet, "target", 32)?;
                        let pin = field(packet, "pin", 4)?;
                        ensure(
                            pin.len() == 4 && pin.bytes().all(|b| b.is_ascii_digit()),
                            "请输入另一台设备显示的四位配对码",
                        )?;
                        let alias = packet
                            .get("alias")
                            .and_then(Value::as_str)
                            .unwrap_or("")
                            .to_string();
                        ensure(
                            authorization::alias_valid(&alias),
                            "设备备注无效，未批准配对",
                        )?;
                        ensure(
                            view.requests
                                .iter()
                                .any(|r| r["id"] == target && r["ambiguous_name"] == false),
                            "请求已过期或存在同名设备，未批准",
                        )?;
                        view.approving = true;
                        Action::Approve {
                            target,
                            pin,
                            alias,
                            epoch: view.epoch,
                        }
                    }
                    "host.access" => {
                        ensure(view.page == "clients", "设备页面已改变")?;
                        let target = field(packet, "target", 36)?;
                        let expected = packet["expected"].as_bool().ok_or("当前授权状态无效")?;
                        ensure(
                            view.clients.iter().any(|r| {
                                r["uuid"] == target
                                    && r["enabled"] == expected
                                    && r["canChange"] == true
                            }),
                            "所选设备身份或授权已改变",
                        )?;
                        Action::Access {
                            target,
                            expected,
                            epoch: view.epoch,
                        }
                    }
                    "host.revoke" => {
                        ensure(view.page == "clients", "设备页面已改变")?;
                        let target = field(packet, "target", 36)?;
                        ensure(
                            view.clients.iter().any(|r| r["uuid"] == target),
                            "设备不在当前列表",
                        )?;
                        Action::Revoke {
                            target,
                            epoch: view.epoch,
                        }
                    }
                    _ => unreachable!(),
                }
            }
        };
        view.busy = true;
        view.error = false;
        view.revision += 1;
        // Queue while holding the view mutex, so stop/another renderer cannot interleave ownership.
        if self.commands.try_send(command).is_err() {
            view.busy = false;
            view.approving = false;
            view.error = true;
            view.detail = "主机管理任务未接受".into();
            if view.phase == "starting" {
                view.phase = "failed";
                view.owned = false;
            }
            return Err("主机管理任务未接受".into());
        }
        drop(view);
        let _ = self.shared.updates.try_send(());
        Ok(())
    }
    /// The shell calls this for its existing close-confirmation owner, not from a renderer path.
    pub fn request_exit(&self) {
        self.shared.edit(|s| {
            s.confirm_exit = s.owned;
            if !s.owned {
                s.exiting = true;
            }
        });
    }
    /// Cancels outstanding management I/O and asks the sole owner to stop only its own child.
    pub fn stop(&self) {
        stop_shared(&self.shared, &self.commands);
    }
    /// Call off the UI thread before allowing the application to exit. A timeout is an error:
    /// ownership stays with the worker and a later call can finish collecting its real exit.
    pub fn shutdown(&mut self, timeout: Duration) -> Result<()> {
        self.stop();
        self.shared.quit.store(true, Ordering::Release);
        let _ = self.commands.try_send(Action::Wake);
        let deadline = Instant::now() + timeout;
        while self.worker.as_ref().is_some_and(|w| !w.is_finished()) {
            ensure(
                Instant::now() < deadline,
                "本机组件仍在退出；尚未确认资源释放",
            )?;
            thread::sleep(Duration::from_millis(20));
        }
        if let Some(worker) = self.worker.take() {
            worker.join().map_err(|_| "本机管理线程异常退出")?;
        }
        ensure(!self.shared.view().owned, "本机资源仍由退出中的线程持有")
    }
}
/// One start transition shared by local lifecycle and device-code authorization.
fn start_shared(shared: &Shared, commands: &SyncSender<Action>, network: &str) -> Result<()> {
    ensure(matches!(network, "" | "lan" | "tailnet"), "接入网络无效")?;
    ensure(!shared.quit.load(Ordering::Acquire), "主机管理已关闭")?;
    let mut view = shared.view();
    ensure(!view.busy, "上一主机动作尚未完成")?;
    ensure(!view.owned && matches!(view.phase, "stopped" | "failed"), "本机资源尚未退出")?;
    shared.cancel.store(false, Ordering::Release);
    view.phase = "starting";
    view.owned = true;
    view.busy = true;
    view.error = false;
    view.exiting = false;
    view.generation += 1;
    view.epoch += 1;
    view.revision += 1;
    view.last_exit = Value::Null;
    view.detail = "正在准备本机服务…".into();
    if commands.try_send(Action::Start(network.into())).is_err() {
        view.phase = "failed"; view.owned = false; view.busy = false; view.error = true;
        view.detail = "主机管理任务未接受".into();
        return Err(view.detail.clone());
    }
    drop(view);
    let _ = shared.updates.try_send(());
    Ok(())
}
/// Stop only the child owned by this native host lifecycle.
fn stop_shared(shared: &Shared, commands: &SyncSender<Action>) {
        let mut state = shared.view();
        if !state.owned {
            return;
        }
        shared.cancel.store(true, Ordering::Release);
        state.phase = "stopping";
        state.account_identity = None;
        state.files = json!({"busy":false,"sessions":[]});
        state.busy = true;
        state.page.clear();
        state.requests.clear();
        state.clients.clear();
        state.approving = false;
        state.epoch += 1;
        state.revision += 1;
        drop(state);
        let _ = commands.try_send(Action::Wake);
        let _ = shared.updates.try_send(());
}
impl Drop for Host {
    fn drop(&mut self) {
        let _ = self.shutdown(Duration::from_secs(8));
    }
}
fn field(packet: &Value, key: &str, max: usize) -> Result<String> {
    let value = packet[key].as_str().ok_or("主机动作缺少有效参数")?;
    ensure(
        !value.is_empty() && value.len() <= max && !value.chars().any(char::is_control),
        "主机动作参数无效",
    )?;
    Ok(value.into())
}
fn run(shared: Arc<Shared>, rx: Receiver<Action>, profile: PathBuf, runtime: PathBuf) {
    let mut engine = engine::Engine::new(profile, runtime);
    let mut stopping = false;
    loop {
        if shared.cancel.load(Ordering::Acquire) && shared.view().owned && !stopping {
            stopping = true;
            if let Err(error) = engine.stop(&shared) {
                engine.failure(&shared, error);
            }
        }
        if let Err(error) = engine.poll(&shared) {
            shared.edit(|s| {
                s.error = true;
                s.detail = error;
            });
        }
        if shared.quit.load(Ordering::Acquire) && !engine.active() && !shared.view().owned {
            break;
        }
        let received = if engine.active() {
            rx.recv_timeout(Duration::from_millis(200))
        } else {
            rx.recv().map_err(|_| mpsc::RecvTimeoutError::Disconnected)
        };
        let action = match received {
            Ok(action) => action,
            Err(mpsc::RecvTimeoutError::Timeout) => continue,
            Err(mpsc::RecvTimeoutError::Disconnected) => {
                shared.quit.store(true, Ordering::Release);
                shared.cancel.store(true, Ordering::Release);
                continue;
            }
        };
        if matches!(action, Action::Wake) {
            continue;
        }
        let start = matches!(action, Action::Start(_));
        if start {
            stopping = false;
        }
        if shared.cancel.load(Ordering::Acquire) {
            continue;
        }
        match engine.action(action, &shared) {
            Ok(()) => {}
            Err(error) if start => {
                stopping = true;
                if shared.cancel.load(Ordering::Acquire) {
                    if let Err(error) = engine.stop(&shared) {
                        engine.failure(&shared, error);
                    }
                } else {
                    engine.failure(&shared, error);
                }
            }
            Err(error) => {
                shared.edit(|s| {
                    s.detail = error;
                    s.error = true;
                });
            }
        }
        shared.edit(|s| {
            if s.phase == "running" {
                s.busy = false;
            }
            s.approving = false;
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn public_dispatch_rejects_unready_and_unsupported_operations_without_resources() {
        let root = profile::temp_dir();
        let runtime = root.join("absent-runtime");
        let mut host = Host::new(root.join("profile"), runtime).unwrap();
        assert!(host
            .dispatch(
                "host.approve",
                &json!({"target":"a".repeat(32),"pin":"1234"})
            )
            .is_err());
        assert!(host
            .dispatch("host.start", &json!({"network":"internet"}))
            .is_err());
        assert!(host
            .dispatch("host.files", &json!({}))
            .unwrap_err()
            .contains("尚未迁移"));
        assert!(host.dispatch("host.exit", &json!({"value":true})).is_err());
        assert_eq!(host.snapshot()["active"], false);
        assert!(!root.join("profile").exists());
        host.shutdown(Duration::from_secs(1)).unwrap();
        std::fs::remove_dir_all(root).unwrap();
    }
    #[test]
    fn malformed_runtime_is_failed_not_ready_or_synthetic_success() {
        let root = profile::temp_dir();
        let mut host = Host::new(root.join("profile"), root.join("missing")).unwrap();
        host.dispatch("host.start", &json!({"network":"lan"}))
            .unwrap();
        let deadline = Instant::now() + Duration::from_secs(2);
        while host.snapshot()["phase"] == "starting" {
            assert!(Instant::now() < deadline);
            thread::sleep(Duration::from_millis(10));
        }
        let snapshot = host.snapshot();
        assert_eq!(snapshot["ready"], false);
        assert_eq!(snapshot["error"], true);
        assert_eq!(snapshot["phase"], "failed");
        assert_eq!(snapshot["active"], false);
        assert!(!snapshot.to_string().contains("password"));
        host.shutdown(Duration::from_secs(1)).unwrap();
        std::fs::remove_dir_all(root).unwrap();
    }
}
