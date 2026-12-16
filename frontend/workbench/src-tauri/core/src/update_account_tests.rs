//! Native command/snapshot coverage. The optional signed-download path runs only
//! in the disposable namespace harness; this is not GUI/media/install evidence.
use super::*;
use std::os::unix::fs::PermissionsExt;
use std::{
    io::{BufRead, BufReader, Write},
    process::{Child, Command, Stdio},
    sync::{atomic::{AtomicBool, Ordering}, mpsc, Arc, Mutex},
    thread,
    time::Instant,
};

struct ProviderFixture {
    child: Child,
    messages: mpsc::Receiver<Value>,
    config: Value,
}
impl ProviderFixture {
    fn start() -> Self {
        let script = std::env::var_os("FARLOOM_TEST_ACCOUNT_SCRIPT").map(PathBuf::from)
            .unwrap_or_else(|| PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../../../../account/https-fixture.mjs"));
        let mut child = Command::new("node").arg(script).stdin(Stdio::piped())
            .stdout(Stdio::piped()).stderr(Stdio::inherit()).spawn().unwrap();
        let output = child.stdout.take().unwrap();
        let (tx, messages) = mpsc::channel();
        thread::spawn(move || {
            for line in BufReader::new(output).lines().map_while(Result::ok) {
                let message = serde_json::from_str(&line).unwrap();
                if tx.send(message).is_err() { break; }
            }
        });
        let ready: Value = messages.recv_timeout(Duration::from_secs(25)).unwrap();
        assert_eq!(ready["event"], "ready");
        Self { child, messages, config: ready["configuration"].clone() }
    }
    fn receive(&self) -> Value { self.messages.recv_timeout(Duration::from_secs(10)).unwrap() }
    fn confirm(&mut self, pending: &Value, expected: bool) {
        let command = json!({"action":"confirm","handle":pending["handle"],"subject":"synthetic-owner"});
        writeln!(self.child.stdin.as_mut().unwrap(), "{command}").unwrap();
        let reply = self.receive();
        assert_eq!(reply["event"], "command");
        assert_eq!(reply["ok"], expected);
    }
}
impl Drop for ProviderFixture {
    fn drop(&mut self) {
        if let Some(mut pipe) = self.child.stdin.take() { let _ = writeln!(pipe, "{{\"action\":\"close\"}}"); }
        let deadline = Instant::now() + Duration::from_secs(5);
        while self.child.try_wait().ok().flatten().is_none() {
            if Instant::now() > deadline { let _ = self.child.kill(); break; }
            thread::sleep(Duration::from_millis(10));
        }
        let _ = self.child.wait();
    }
}
struct ProtocolHost { identity: Value, leases: Arc<Mutex<usize>> }
impl account::LeaseHost for ProtocolHost {
    fn identity(&self) -> Option<Value> { Some(self.identity.clone()) }
    fn replace(&self, identity: &Value, certificates: Vec<String>, cancel: Arc<AtomicBool>) -> Result<(), String> {
        assert_eq!(&self.identity, identity);
        if cancel.load(std::sync::atomic::Ordering::Acquire) { return Err("已取消".into()); }
        *self.leases.lock().unwrap() = certificates.len();
        Ok(())
    }
}
// Hold only a completed real HTTPS cancellation response. This makes the
// in-flight native cleanup gate observable without inventing account state.
struct HeldCancel {
    provider: account_provider::HttpsProvider,
    hold: Arc<AtomicBool>,
    entered: mpsc::SyncSender<()>,
    resume: mpsc::Receiver<()>,
}
impl account_provider::Provider for HeldCancel {
    fn kind(&self) -> &str { "private" }
    fn request(&mut self, route: &str, data: &Value, credential: &str, session: &str, cancel: &AtomicBool)
        -> account_provider::ProviderResult<Value> {
        let result = self.provider.request(route, data, credential, session, cancel);
        if route == "login/cancel" && self.hold.swap(false, Ordering::AcqRel) {
            self.entered.send(()).unwrap();
            self.resume.recv_timeout(Duration::from_secs(10)).unwrap();
        }
        result
    }
}
fn command(w: &mut Workbench, action: &str, fields: Value) -> Value {
    let mut frame = fields;
    frame["id"] = (w.last_id + 1).into();
    if action != "ready" { frame["channel"] = w.channel.into(); }
    frame["action"] = action.into();
    w.dispatch("main", &frame).unwrap()
}
fn accepted(w: &mut Workbench, action: &str, fields: Value) {
    let response = command(w, action, fields);
    assert_eq!(response["ok"], true, "{action}: {}", response["state"]["error"]);
}
fn wait(w: &Workbench, predicate: impl Fn(&Value) -> bool) {
    let deadline = Instant::now() + Duration::from_secs(15);
    loop {
        if predicate(&w.state()) { return; }
        assert!(Instant::now() < deadline, "native state timeout: phase={}, login={}, working={}, error={}",
            w.state()["account"]["phase"], w.state()["account"]["loginPhase"],
            w.state()["account"]["working"], w.state()["account"]["error"]);
        thread::sleep(Duration::from_millis(10));
    }
}
fn gate(w: &mut Workbench, label: &str, blocked: bool) -> String {
    let state = w.state();
    assert_eq!(state["update"]["canInstall"], !blocked, "{label}");
    let reason = state["update"]["blockedReason"].as_str().unwrap().to_owned();
    assert_eq!(reason.is_empty(), !blocked, "{label}");
    if blocked {
        for action in ["update.install", "update.restart"] {
            let reply = command(w, action, json!({}));
            assert_eq!(reply["ok"], false, "{label} {action}");
            assert_eq!(reply["state"]["error"], reason, "{label} {action}");
            assert_eq!(w.state()["update"]["phase"], state["update"]["phase"], "updater was invoked: {label}");
            assert!(!w.restart_requested());
        }
    }
    // Deliberately never record identities, credentials, codes or grants.
    println!("GATE {}", json!({"case":label,"canInstall":!blocked,"blockedReason":reason,
        "updatePhase":state["update"]["phase"],"signed":state["account"]["signed"],
        "working":state["account"]["working"],"loginPhase":state["account"]["loginPhase"],
        "connecting":state["account"]["connecting"],"access":state["account"]["access"]}));
    reason
}
fn workbench(root: &std::path::Path, provider: &Value, host: Option<Box<dyn account::LeaseHost>>) -> Workbench {
    let runtime = std::env::var_os("FARLOOM_TEST_RUNTIME").map(PathBuf::from);
    let mut w = if let Some(runtime) = runtime {
        Workbench::with_host(root.join("workbench"), runtime, false, false).unwrap()
    } else { Workbench::new(root.join("workbench"), false, false) };
    w.account = account::Account::configured(Box::new(account_provider::HttpsProvider::from_value(provider).unwrap()), host,
        Some(account::store(root.to_owned(), account_provider::HttpsProvider::from_value(provider).unwrap().scope())));
    if w.runtime.is_none() { w.runtime = Some(root.join("unconfigured-runtime")); }
    w.enable_updates(root.join("updates")).unwrap();
    accepted(&mut w, "ready", json!({}));
    w
}
fn download(w: &mut Workbench) {
    if std::env::var_os("FARLOOM_TEST_SIGNED_DOWNLOAD").is_some() {
        accepted(w, "update.check", json!({}));
        wait(w, |s| s["update"]["busy"] == false);
        assert_eq!(w.state()["update"]["phase"], "available", "{}", w.state()["update"]["message"]);
        accepted(w, "update.download", json!({}));
        wait(w, |s| s["update"]["busy"] == false);
        assert_eq!(w.state()["update"]["phase"], "ready", "{}", w.state()["update"]["message"]);
    }
}
#[test]
fn async_https_account_lifecycle_controls_update_install_and_restart() {
    let root = std::env::temp_dir().join(format!("account-update-gate-{}", std::process::id()));
    std::fs::create_dir(&root).unwrap();
    std::fs::set_permissions(&root, std::fs::Permissions::from_mode(0o700)).unwrap();
    let mut fixture = ProviderFixture::start();
    let leases = Arc::new(Mutex::new(0));
    let identity = farloom_controller::AccountIdentity::generate().unwrap();
    let mut w = workbench(&root, &fixture.config, None);
    let hold = Arc::new(AtomicBool::new(false));
    let (entered_tx, entered_rx) = mpsc::sync_channel(1);
    let (resume_tx, resume_rx) = mpsc::sync_channel(1);
    // Configure the same native actor with a transport-only observation barrier.
    // The real provider and Host remain authoritative for every transition.
    let host = ProtocolHost { identity: json!({"uuid":"11223344-5566-7788-99aa-bbccddeeff00","address":"192.0.2.42",
        "pem":identity.certificate().unwrap(),"generation":1}), leases: leases.clone() };
    let provider = account_provider::HttpsProvider::from_value(&fixture.config).unwrap();
    let scope = provider.scope();
    // Settle the old owner before another actor opens the same identity store.
    w.account.shutdown().unwrap();
    w.account = account::Account::configured(Box::new(HeldCancel { provider, hold: hold.clone(),
        entered: entered_tx, resume: resume_rx }), Some(Box::new(host)), Some(account::store(root.clone(), scope)));
    wait(&w, |s| s["account"]["working"] == false);
    assert_eq!(w.state()["account"]["servicePhase"], "ready", "{}", w.state()["account"]["error"]);
    let registered = std::fs::read(root.join("account-identity.json")).unwrap();
    download(&mut w);
    gate(&mut w, "quiescent-before-login", false);
    accepted(&mut w, "account.login", json!({}));
    let cancelled = fixture.receive();
    assert_eq!(cancelled["event"], "login_pending");
    wait(&w, |s| s["account"]["loginPhase"] == "pending" && s["account"]["working"] == false);
    let pending_reason = gate(&mut w, "pending-login", true);
    assert_eq!(std::fs::read(root.join("account-identity.json")).unwrap(), registered);
    hold.store(true, Ordering::Release);
    accepted(&mut w, "account.cancelLogin", json!({}));
    entered_rx.recv_timeout(Duration::from_secs(10)).unwrap();
    gate(&mut w, "cancel-request-cleanup-in-flight", true);
    resume_tx.send(()).unwrap();
    wait(&w, |s| s["account"]["working"] == false);
    fixture.confirm(&cancelled, false);
    gate(&mut w, "cancelled-login-quiescent", false);
    assert_eq!(std::fs::read(root.join("account-identity.json")).unwrap(), registered);
    accepted(&mut w, "account.login", json!({}));
    fixture.confirm(&fixture.receive(), true);
    wait(&w, |s| s["account"]["signed"] == true && s["account"]["working"] == false);
    assert!(root.join("account-identity.json").is_file());
    gate(&mut w, "signed-idle-retains-security-gate", true);
    accepted(&mut w, "account.access", json!({"value":true}));
    wait(&w, |s| s["account"]["working"] == false && s["account"]["access"] == true);
    gate(&mut w, "account-access-enabled", true);
    // Only when the harness supplies real runtime components: native protocol
    // lease authorization without starting the Viewer or claiming media evidence.
    if w.runtime_available {
        let other = root.join("controller");
        std::fs::create_dir(&other).unwrap();
        std::fs::set_permissions(&other, std::fs::Permissions::from_mode(0o700)).unwrap();
        let mut c = workbench(&other, &fixture.config, None);
        download(&mut c);
        accepted(&mut w, "account.code", json!({}));
        wait(&w, |s| s["account"]["working"] == false && s["account"]["code"] != "");
        let a = w.state()["account"].clone();
        accepted(&mut c, "account.connect", json!({"target":a["id"],"password":a["code"]}));
        wait(&c, |s| s["account"]["connectionPhase"] == "authorized");
        assert!(*leases.lock().unwrap() > 0);
        gate(&mut c, "unsigned-native-lease-active-no-media", true);
        accepted(&mut c, "account.disconnect", json!({}));
        wait(&c, |s| s["account"]["working"] == false && s["account"]["connecting"] == false);
        gate(&mut c, "unsigned-disconnect-quiescent", false);
        c.close().unwrap();
    }
    accepted(&mut w, "account.access", json!({"value":false}));
    wait(&w, |s| s["account"]["working"] == false);
    gate(&mut w, "access-disabled-still-signed", true);
    accepted(&mut w, "account.logout", json!({}));
    wait(&w, |s| s["account"]["working"] == false && s["account"]["signed"] == false);
    gate(&mut w, "logout-complete-quiescent", false);
    assert_eq!(*leases.lock().unwrap(), 0);
    assert!(w.account.needs_monitor()); // Device-code presence remains available after logout.
    let reply = command(&mut w, "update.restart", json!({}));
    assert_eq!(reply["ok"], false);
    assert_eq!(reply["state"]["error"], "系统尚未确认安装完成");
    if let Some(marker) = std::env::var_os("FARLOOM_TEST_HELPER_MARKER") {
        assert!(!PathBuf::from(&marker).exists(), "active gate reached the authorization helper");
        accepted(&mut w, "update.install", json!({}));
        wait(&w, |s| s["update"]["busy"] == false);
        assert_eq!(w.state()["update"]["phase"], "authorization_cancelled");
        assert_eq!(std::fs::read_to_string(marker).unwrap(), "invoked\n");
    }
    w.close().unwrap();
    std::fs::remove_dir_all(root).unwrap();
    assert!(pending_reason.contains("取消登录"), "pending unsigned user needs an actionable cancellation instruction; got {pending_reason}");
}
