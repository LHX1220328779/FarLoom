//! Account actor: the provider owns identity/authorization decisions, the host
//! owns lease application, and the session owns media. This actor owns neither
//! the persistent PIN pairing store nor remote applications.
use crate::account_provider::{token, Provider, ProviderError, ProviderResult};
use crate::account_store::IdentityStore;
use farloom_controller::{AccountGrant, AccountIdentity};
use serde_json::{json, Value};
use std::{
    path::PathBuf,
    sync::{
        atomic::{AtomicBool, Ordering},
        mpsc::{self, Receiver, SyncSender},
        Arc, Mutex,
    },
    thread::{self, JoinHandle},
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

fn now() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis() as u64
}
fn error(message: &str) -> ProviderError {
    ProviderError::local(message)
}
fn require(ok: bool, message: &str) -> ProviderResult<()> {
    if ok {
        Ok(())
    } else {
        Err(error(message))
    }
}
fn id(value: &str) -> bool {
    value.len() == 9 && value.bytes().all(|b| b.is_ascii_digit())
}
pub trait LeaseHost: Send {
    fn identity(&self) -> Option<Value>;
    /// Prepare/stop the existing native host, without any user pairing PIN.
    fn access(&self, _enabled: bool, _cancel: Arc<AtomicBool>) -> Result<(), String> {
        Ok(())
    }
    fn replace(
        &self,
        identity: &Value,
        certificates: Vec<String>,
        cancel: Arc<AtomicBool>,
    ) -> Result<(), String>;
}
impl LeaseHost for farloom_host::AccountHost {
    fn identity(&self) -> Option<Value> {
        self.identity()
    }
    fn access(&self, enabled: bool, cancel: Arc<AtomicBool>) -> Result<(), String> {
        self.access(enabled, cancel)
    }
    fn replace(
        &self,
        identity: &Value,
        certificates: Vec<String>,
        cancel: Arc<AtomicBool>,
    ) -> Result<(), String> {
        self.replace(identity, certificates, cancel)
    }
}
pub struct Connection {
    pub grant: AccountGrant,
    pub record: Value,
}
struct Shared {
    view: Mutex<Value>,
    cancel: Mutex<Arc<AtomicBool>>,
    fence: Mutex<()>,
    connection: Mutex<Option<Connection>>,
    active: Mutex<Option<AccountGrant>>,
    changes: SyncSender<()>,
}
impl Shared {
    fn edit(&self, change: impl FnOnce(&mut Value)) {
        let mut s = self.view.lock().unwrap_or_else(|e| e.into_inner());
        change(&mut s);
        let revision = s["revision"].as_u64().unwrap_or(0) + 1;
        s["revision"] = revision.into();
        drop(s);
        let _ = self.changes.try_send(());
    }
    fn current(&self, cancel: &Arc<AtomicBool>) -> bool {
        !cancel.load(Ordering::Acquire)
            && Arc::ptr_eq(
                cancel,
                &self.cancel.lock().unwrap_or_else(|e| e.into_inner()),
            )
    }
    fn revoke(&self) {
        if let Some(grant) = self.active.lock().unwrap_or_else(|e| e.into_inner()).take() {
            grant.revoke();
        }
        if let Some(connection) = self
            .connection
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .take()
        {
            connection.grant.revoke();
        }
    }
}
enum Command {
    Action(String, Value, Arc<AtomicBool>),
    Close,
}
pub struct Account {
    shared: Arc<Shared>,
    commands: Option<SyncSender<Command>>,
    updates: Receiver<()>,
    worker: Option<JoinHandle<()>>,
}
fn empty(configured: bool, kind: &str) -> Value {
    json!({"configured":configured,"available":false,"providerKind":kind,"wechatAvailable":false,
        "pairingReady":false,"deviceRegistered":false,"pairingMessage":if configured{"正在连接设备服务"}else{"设备服务尚未配置，请等待可用的服务配置"},
        "servicePhase":if configured{"checking"}else{"unconfigured"},"serviceStage":if configured{"capabilities"}else{"configuration"},"serviceErrorCode":"",
        "phase":if configured{"idle"}else{"unconfigured"},"loginPhase":"idle","loginMessage":if kind=="private"{"私有身份服务；不代表微信登录"}else{"账号服务尚未验证"},
        "id":"","signed":false,"qr":"","working":configured,"connecting":false,"connectionPhase":"idle","target":"",
        "access":false,"fresh":false,"devices":[],"profiles":{},"assistanceQuality":{"width":1920,"height":1080,"fps":60,"bitrateKbps":20000,"hostAudio":false,"codec":"H.264"},
        "permanent":false,"code":"","codeExpiresAt":0,"codeGeneration":"","error":"","completed":"","revision":0})
}
impl Account {
    pub fn disabled() -> Self {
        Self::start(None, None, None)
    }
    pub fn configured(
        provider: Box<dyn Provider>,
        host: Option<Box<dyn LeaseHost>>,
        store: Option<IdentityStore>,
    ) -> Self {
        Self::start(Some(provider), host, store)
    }
    fn start(
        provider: Option<Box<dyn Provider>>,
        host: Option<Box<dyn LeaseHost>>,
        store: Option<IdentityStore>,
    ) -> Self {
        let (tx, updates) = mpsc::sync_channel(1);
        let shared = Arc::new(Shared {
            view: Mutex::new(empty(
                provider.is_some(),
                provider
                    .as_ref()
                    .map(|p| p.kind())
                    .unwrap_or("unconfigured"),
            )),
            cancel: Mutex::new(Arc::new(AtomicBool::new(false))),
            fence: Mutex::new(()),
            connection: Mutex::new(None),
            active: Mutex::new(None),
            changes: tx,
        });
        let mut this = Self {
            shared: shared.clone(),
            commands: None,
            updates,
            worker: None,
        };
        if let Some(provider) = provider {
            let (tx, rx) = mpsc::sync_channel(8);
            match thread::Builder::new()
                .name("farloom-account".into())
                .spawn(move || Actor::new(provider, host, store, shared).run(rx))
            {
                Ok(worker) => {
                    this.commands = Some(tx);
                    this.worker = Some(worker);
                }
                Err(_) => this.shared.edit(|s| {
                    s["configured"] = false.into();
                    s["working"] = false.into();
                    s["servicePhase"] = "error".into();
                    s["serviceErrorCode"] = "initialization_failed".into();
                    s["pairingMessage"] = "无法启动账号服务线程".into();
                    s["error"] = "无法启动账号服务线程".into();
                }),
            }
        }
        this
    }
    pub fn configuration_error(&self, message: &str) {
        self.shared.edit(|s| {
            s["working"] = false.into();
            s["servicePhase"] = "error".into();
            s["serviceStage"] = "configuration".into();
            s["serviceErrorCode"] = "configuration_failed".into();
            s["pairingMessage"] = message.into();
            s["error"] = message.into();
        });
    }
    pub fn snapshot(&self) -> Value {
        let mut s = self
            .shared
            .view
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone();
        if s["codeExpiresAt"].as_u64().is_some_and(|t| t <= now()) {
            s["code"] = "".into();
            s["codeGeneration"] = "".into();
        }
        s
    }
    pub fn needs_monitor(&self) -> bool {
        let s = self.snapshot();
        s["working"] == true
            || s["deviceRegistered"] == true
            || s["signed"] == true
            || s["connecting"] == true
            || s["loginPhase"] == "pending"
    }
    /// Preserve the account/lease safety gate, with the action the current
    /// state actually allows. Monitoring and update eligibility are distinct
    /// consumers; an idle signed-in account still owns presence and leases.
    pub fn update_blocker(&self) -> Option<&'static str> {
        let s = self.snapshot();
        if s["loginPhase"] == "pending" || s["loginPhase"] == "requesting" {
            Some("请先取消登录或完成登录后退出账号，再安装或重启")
        } else if s["connecting"] == true {
            Some("请先断开账号远控连接，再安装或重启")
        } else if s["working"] == true {
            Some("账号操作正在收尾，请等待完成后再安装或重启")
        } else if s["signed"] == true {
            Some("请先退出账号以结束账号授权，再安装或重启")
        } else {
            None
        }
    }
    pub fn poll(&self) -> bool {
        let mut changed = false;
        while self.updates.try_recv().is_ok() {
            changed = true;
        }
        changed
    }
    pub fn take_connection(&self) -> Option<Connection> {
        self.shared
            .connection
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .take()
            .filter(|c| c.grant.current())
    }
    pub fn connection_current(&self) -> bool {
        self.shared
            .active
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .as_ref()
            .is_some_and(AccountGrant::current)
    }
    pub fn copy_value(&self, field: &str) -> Result<String, String> {
        let s = self.snapshot();
        match field {
            "id" if s["id"].as_str().is_some_and(id) => Ok(s["id"].as_str().unwrap().into()),
            "code"
                if s["fresh"] == true
                    && s["access"] == true
                    && s["code"].as_str().is_some_and(|c| !c.is_empty()) =>
            {
                Ok(s["code"].as_str().unwrap().into())
            }
            _ => Err("可复制内容已过期".into()),
        }
    }
    pub fn dispatch(&self, action: &str, frame: &Value) -> Result<(), String> {
        if action == "account.copy" {
            self.copy_value(frame["field"].as_str().ok_or("复制字段无效")?)?;
            return Ok(());
        }
        if matches!(action, "account.quality" | "account.assistQuality") {
            let state = self.snapshot();
            if state["connecting"] == true || state["working"] == true {
                return Err("请先结束账号操作".into());
            }
            let quality = frame["draft"].clone();
            let defaults = crate::model::new_record("账号设备", "127.0.0.1")?;
            crate::model::apply(&defaults["settings"], &quality)?;
            if action == "account.quality" {
                let target = frame["target"]
                    .as_str()
                    .filter(|s| id(s))
                    .ok_or("设备号无效")?;
                if !state["devices"]
                    .as_array()
                    .is_some_and(|rows| rows.iter().any(|r| r["id"] == target))
                {
                    return Err("账号设备列表已改变".into());
                }
                self.shared.edit(|s| s["profiles"][target] = quality);
            } else {
                self.shared.edit(|s| s["assistanceQuality"] = quality);
            }
            return Ok(());
        }
        let commands = self
            .commands
            .as_ref()
            .ok_or("设备服务尚未配置，暂时无法查找设备；请等待可用的服务配置")?;
        let op = action.strip_prefix("account.").ok_or("账号动作无效")?;
        if ![
            "login",
            "cancelLogin",
            "refresh",
            "logout",
            "code",
            "disconnect",
            "connect",
            "password",
            "forget",
            "access",
        ]
        .contains(&op)
        {
            return Err("账号动作无效".into());
        }
        let preempt = matches!(op, "cancelLogin" | "disconnect" | "logout")
            || (op == "access" && frame["value"] == false);
        let _fence = self.shared.fence.lock().map_err(|_| "账号状态不可用")?;
        let state = self.snapshot();
        if state["working"] == true && !preempt {
            return Err("上一账号操作尚未完成".into());
        }
        match op {
            "connect" => {
                let mode = frame.get("mode").and_then(Value::as_str);
                if frame.get("mode").is_some() && !matches!(mode, Some("temporary" | "permanent")) {
                    return Err("请选择临时或永久授权码".into());
                }
                let target = frame["target"]
                    .as_str()
                    .filter(|s| id(s))
                    .ok_or("请输入九位设备 ID")?;
                if state["id"] == target || state["connecting"] == true {
                    return Err("不能连接本机或重复发起连接".into());
                }
                if let Some(password) = frame.get("password") {
                    if !password.as_str().is_some_and(|p| {
                        !p.is_empty()
                            && p.chars().count() <= 128
                            && !p.chars().any(char::is_control)
                    }) {
                        return Err("授权码无效".into());
                    }
                    let password = password.as_str().unwrap();
                    if mode == Some("temporary") && !(password.len() == 6 && password.bytes().all(|b| b.is_ascii_digit())) {
                        return Err("请输入六位临时授权码".into());
                    }
                    if mode == Some("permanent") && !(8..=128).contains(&password.chars().count()) {
                        return Err("永久授权码需为 8 至 128 个字符".into());
                    }
                } else if mode.is_some() {
                    return Err("请输入所选类型的授权码".into());
                } else if state["signed"] != true
                    || state["fresh"] != true
                    || !state["devices"].as_array().is_some_and(|rows| {
                        rows.iter().any(|r| {
                            r["id"] == target && r["access"] == true && r["online"] == true
                        })
                    })
                {
                    return Err("账号设备未在线或未允许远控".into());
                }
            }
            "password" => {
                if !frame["password"].as_str().is_some_and(|p| {
                    p.is_empty()
                        || (8..=128).contains(&p.chars().count())
                            && !p.chars().any(char::is_control)
                }) {
                    return Err("永久授权码需为 8 至 128 个字符".into());
                }
            }
            "forget" => {
                if !frame["target"].as_str().is_some_and(id) {
                    return Err("设备号无效".into());
                }
            }
            "access" => {
                if !frame["value"].is_boolean() {
                    return Err("账号访问选项无效".into());
                }
            }
            "login" if state["signed"] == true => return Err("账号已经登录".into()),
            _ => {}
        }
        if ["forget", "logout"].contains(&op)
            && state["signed"] != true
        {
            return Err("请先登录账号".into());
        }
        if op == "code" && (state["access"] != true || state["fresh"] != true) {
            return Err("请先允许控制本机".into());
        }
        let mut current = self
            .shared
            .cancel
            .lock()
            .map_err(|_| "账号取消状态不可用")?;
        let next = if preempt {
            current.store(true, Ordering::Release);
            Arc::new(AtomicBool::new(false))
        } else {
            current.clone()
        };
        if op == "disconnect" || op == "logout" {
            self.shared.revoke();
        }
        commands
            .try_send(Command::Action(op.into(), frame.clone(), next.clone()))
            .map_err(|_| "账号队列忙，请稍后重试")?;
        *current = next;
        drop(current);
        self.shared.edit(|s| {
            s["working"] = true.into();
            s["completed"] = "".into();
            s["error"] = "".into();
            if op == "refresh" {
                s["servicePhase"] = "checking".into();
                s["serviceStage"] = "capabilities".into();
                s["serviceErrorCode"] = "".into();
                s["pairingReady"] = false.into();
                s["pairingMessage"] = "正在检查设备服务".into();
            }
            if op == "login" {
                s["loginPhase"] = "requesting".into();
            }
            if op == "cancelLogin" {
                s["qr"] = "".into();
                s["loginPhase"] = "cancelled".into();
            }
            if op == "disconnect" {
                s["connecting"] = false.into();
                s["connectionPhase"] = "cancelled".into();
            }
            if op == "connect" {
                s["connecting"] = true.into();
                s["target"] = frame["target"].clone();
                s["connectionPhase"] = "authorizing".into();
            }
            if op == "access" && frame["value"] == false {
                s["access"] = false.into();
                s["code"] = "".into();
            }
        });
        Ok(())
    }
    pub fn invalidate_login(&self) {
        if self.snapshot()["loginPhase"] == "pending"
            || self.snapshot()["loginPhase"] == "requesting"
        {
            let _ = self.dispatch("account.cancelLogin", &json!({}));
        }
    }
    pub fn shutdown(&mut self) -> Result<(), String> {
        self.shared
            .cancel
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .store(true, Ordering::Release);
        self.shared.revoke();
        if let Some(tx) = self.commands.take() {
            let _ = tx.send(Command::Close);
        }
        let until = Instant::now() + Duration::from_secs(28);
        while self.worker.as_ref().is_some_and(|w| !w.is_finished()) {
            if Instant::now() >= until {
                return Err("账号线程尚未结束".into());
            }
            thread::sleep(Duration::from_millis(20));
        }
        if let Some(worker) = self.worker.take() {
            worker.join().map_err(|_| "账号线程异常结束")?;
        }
        Ok(())
    }
}
impl Drop for Account {
    fn drop(&mut self) {
        let _ = self.shutdown();
    }
}

struct Actor {
    provider: Box<dyn Provider>,
    host: Option<Box<dyn LeaseHost>>,
    store: Option<IdentityStore>,
    loaded: bool,
    shared: Arc<Shared>,
    credential: String,
    device: String,
    session: String,
    login: String,
    login_until: Instant,
    grant: String,
    // A directory grant has already consumed the one-time code. Only poll
    // this grant while the host installs the certificate, never redo connect.
    pending_until: Option<Instant>,
    identity: Option<AccountIdentity>,
    target: String,
    remote: Option<AccountGrant>,
    host_identity: Option<Value>,
    applied: Vec<String>,
    applied_at: Option<Instant>,
    stop_pending: bool,
    last: Instant,
    verified: bool,
    pairing_supported: bool,
    initializing: bool,
}
impl Actor {
    fn new(
        provider: Box<dyn Provider>,
        host: Option<Box<dyn LeaseHost>>,
        store: Option<IdentityStore>,
        shared: Arc<Shared>,
    ) -> Self {
        Self {
            provider,
            host,
            store,
            loaded: false,
            shared,
            credential: String::new(),
            device: String::new(),
            session: String::new(),
            login: String::new(),
            login_until: Instant::now(),
            grant: String::new(),
            pending_until: None,
            identity: None,
            target: String::new(),
            remote: None,
            host_identity: None,
            applied: vec![],
            applied_at: None,
            stop_pending: false,
            last: Instant::now(),
            verified: false,
            pairing_supported: false,
            initializing: false,
        }
    }
    fn view(&self) -> Value {
        self.shared
            .view
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone()
    }
    fn call(&mut self, route: &str, data: Value, cancel: &AtomicBool) -> ProviderResult<Value> {
        self.provider
            .request(route, &data, &self.credential, &self.session, cancel)
    }
    fn check(&self, cancel: &Arc<AtomicBool>) -> ProviderResult<()> {
        require(self.shared.current(cancel), "账号操作已取消")
    }
    fn initialize(&mut self, cancel: &Arc<AtomicBool>) -> ProviderResult<()> {
        self.check(cancel)?;
        if self.view()["servicePhase"] == "ready" {
            return Ok(());
        }
        self.initializing = true;
        self.shared.edit(|s| {
            s["pairingReady"] = false.into();
            s["servicePhase"] = "checking".into();
            s["serviceErrorCode"] = "".into();
            s["pairingMessage"] = "正在检查设备服务".into();
        });
        if !self.verified {
            self.shared.edit(|s| s["serviceStage"] = "capabilities".into());
            let response = self.call("capabilities", json!({}), cancel)?;
            require(
                response["protocol"] == "farloom-account-v1"
                    && (response["loginProvider"] == self.provider.kind()
                        || self.provider.kind() == "device" && response["loginProvider"] == "wechat"),
                "账号服务协议或身份提供者不匹配",
            )?;
            self.check(cancel)?;
            self.verified = true;
            self.pairing_supported = response["devicePairing"] == true;
            self.shared.edit(|s| {
                s["available"] = true.into();
                s["providerKind"] = response["loginProvider"].clone();
                s["wechatAvailable"] = (response["loginProvider"] == "wechat" && response["wechatAvailable"] == true).into();
            });
        }
        self.shared.edit(|s| s["serviceStage"] = "identity".into());
        if !self.loaded {
            if let Some(store) = &mut self.store {
                if let Some((id, credential)) = store.load().map_err(|e| error(&e))? {
                    self.device = id;
                    self.credential = credential;
                }
            }
            self.loaded = true;
        }
        if self.credential.is_empty() {
            self.shared.edit(|s| {
                s["phase"] = "registering".into();
                s["serviceStage"] = "register".into();
                s["pairingMessage"] = "正在注册本机设备".into();
            });
            let registered = self.call("register", json!({"name":"FarLoom"}), cancel)?;
            self.check(cancel)?;
            self.device = registered["id"]
                .as_str()
                .filter(|s| id(s))
                .ok_or_else(|| error("服务未返回有效设备 ID"))?
                .into();
            self.credential = registered["credential"]
                .as_str()
                .filter(|s| token(s))
                .ok_or_else(|| error("服务未返回有效设备身份"))?
                .into();
        }
        // Registration belongs to this device, independently of account login.
        // Retry an uncommitted registration rather than exposing a transient ID.
        let shared = self.shared.clone();
        let _fence = shared.fence.lock().map_err(|_| error("设备身份提交状态不可用"))?;
        self.check(cancel)?;
        self.shared.edit(|s| s["serviceStage"] = "identity".into());
        if let Some(store) = &mut self.store {
            store.commit(&self.device, &self.credential).map_err(|e| error(&e))?;
        }
        self.check(cancel)?;
        self.shared.edit(|s| {
            s["id"] = self.device.clone().into();
            s["deviceRegistered"] = true.into();
            if s["signed"] != true {
                s["phase"] = "idle".into();
            }
        });
        drop(_fence);
        self.shared.edit(|s| s["serviceStage"] = "presence".into());
        self.presence(cancel)?;
        self.check(cancel)?;
        self.shared.edit(|s| {
            s["servicePhase"] = "ready".into();
            s["serviceErrorCode"] = "".into();
            s["error"] = "".into();
            s["pairingReady"] = self.pairing_supported.into();
            s["pairingMessage"] = if self.pairing_supported { "" } else { "设备服务需要更新后才能使用免登录授权码连接" }.into();
        });
        self.initializing = false;
        Ok(())
    }
    fn cancel_login(&mut self) {
        if !self.login.is_empty() {
            let poll = std::mem::take(&mut self.login);
            let _ = self.call(
                "login/cancel",
                json!({"poll":poll}),
                &AtomicBool::new(false),
            );
        }
    }
    fn disconnect(&mut self) {
        self.pending_until = None;
        self.shared.revoke();
        if let Some(remote) = self.remote.take() {
            remote.revoke();
        }
        self.identity = None;
        self.target.clear();
        if !self.grant.is_empty() {
            let grant = std::mem::take(&mut self.grant);
            let _ = self.call(
                "disconnect",
                json!({"grant":grant}),
                &AtomicBool::new(false),
            );
        }
    }
    fn clear_host(&mut self) {
        if let (Some(host), Some(identity)) = (&self.host, self.host_identity.take()) {
            let _ = host.replace(&identity, vec![], Arc::new(AtomicBool::new(false)));
        }
        self.applied.clear();
        self.applied_at = None;
    }
    fn local_logout(&mut self) {
        self.disconnect();
        self.cancel_login();
        self.session.clear();
        self.shared.edit(|s| {
            s["signed"] = false.into();
            s["devices"] = json!([]);
            s["profiles"] = json!({});
            s["qr"] = "".into();
            s["connecting"] = false.into();
            s["target"] = "".into();
            s["phase"] = "idle".into();
            s["loginPhase"] = "idle".into();
        });
    }
    fn action(&mut self, op: &str, frame: Value, cancel: &Arc<AtomicBool>) -> ProviderResult<()> {
        self.check(cancel)?;
        match op {
            "cancelLogin" => {
                self.cancel_login();
                self.shared.edit(|s| {
                    s["loginPhase"] = "cancelled".into();
                    s["phase"] = "idle".into();
                });
                return Ok(());
            }
            "disconnect" => {
                self.disconnect();
                self.shared.edit(|s| {
                    s["target"] = "".into();
                    s["connectionPhase"] = "cancelled".into();
                });
                return Ok(());
            }
            "logout" => {
                let result = self.call("logout", json!({}), cancel);
                self.local_logout();
                result?;
                return self.presence(cancel);
            }
            "access" if frame["value"] == false => {
                self.stop_host(cancel)?;
                // The native host has stopped. Report the change to the directory
                // when reachable so the operation does not depend on its reply.
                if self.presence(cancel).is_err() {
                    self.shared.edit(|s| s["fresh"] = false.into());
                }
                return Ok(());
            }
            _ => {}
        }
        if op == "refresh" {
            self.verified = false;
            self.shared.edit(|s| s["servicePhase"] = "checking".into());
        }
        self.initialize(cancel)?;
        match op {
            "login" => {
                require(self.view()["providerKind"] != "device", "微信登录尚未配置；设备 ID 与授权码连接仍可使用")?;
                self.cancel_login();
                let response = self.call("login", json!({}), cancel)?;
                self.login = response["poll"]
                    .as_str()
                    .filter(|s| token(s))
                    .ok_or_else(|| error("登录领取凭据无效"))?
                    .into();
                if self.check(cancel).is_err() {
                    self.cancel_login();
                    return Err(error("登录已取消"));
                }
                let qr = if self.view()["wechatAvailable"] == true {
                    let qr = response["url"]
                        .as_str()
                        .ok_or_else(|| error("登录地址缺失"))?;
                    let url = url::Url::parse(qr).map_err(|_| error("登录地址无效"))?;
                    require(
                        url.scheme() == "https"
                            && url.host_str() == Some("open.weixin.qq.com")
                            && url.path() == "/connect/qrconnect"
                            && url.username().is_empty()
                            && url.password().is_none()
                            && url.port().is_none()
                            && url.fragment().is_none(),
                        "登录地址不是微信官方二维码页面",
                    )?;
                    qr.to_string()
                } else {
                    String::new()
                };
                self.login_until = Instant::now() + Duration::from_secs(175);
                self.shared.edit(|s| {
                    s["qr"] = qr.into();
                    s["loginPhase"] = "pending".into();
                    s["phase"] = "login_pending".into();
                    s["loginMessage"] = if self.provider.kind() == "private" {
                        "等待私有身份服务确认；此流程不是微信扫码"
                    } else {
                        "请在微信确认登录"
                    }
                    .into();
                });
            }
            "refresh" => {}
            "access" => {
                require(self.view()["pairingReady"] == true, "设备服务尚不支持免登录配对，请更新服务配置")?;
                if self.stop_pending { self.presence(cancel)?; }
                let host = self.host.as_ref().ok_or_else(|| error("本机远控组件不可用"))?;
                host.access(true, cancel.clone()).map_err(|e| error(&e))?;
                self.check(cancel)?;
                require(host.identity().is_some(), "本机远控身份尚未准备好")?;
                self.shared.edit(|s| s["access"] = true.into());
                self.presence(cancel)?;
                self.create_code(cancel)?;
            }
            "code" => {
                self.presence(cancel)?;
                self.create_code(cancel)?;
            }
            "password" => {
                self.call("password", json!({"password":frame["password"]}), cancel)?;
                self.check(cancel)?;
                self.presence(cancel)?;
            }
            "forget" => {
                self.call("forget", json!({"target":frame["target"]}), cancel)?;
                self.check(cancel)?;
                if frame["target"] == self.device {
                    self.local_logout();
                } else {
                    self.presence(cancel)?;
                }
            }
            "connect" => {
                let identity = AccountIdentity::generate().map_err(|e| error(&e))?;
                self.check(cancel)?;
                let target = frame["target"].as_str().unwrap().to_string();
                let mut request =
                    json!({"target":target,"pem":identity.certificate().map_err(|e|error(&e))?});
                if frame.get("password").is_some() {
                    request["password"] = frame["password"].clone();
                }
                if frame.get("mode").is_some() {
                    request["mode"] = frame["mode"].clone();
                }
                let response = self.call("connect", request, cancel)?;
                self.grant = response["grant"]
                    .as_str()
                    .filter(|s| token(s))
                    .ok_or_else(|| error("连接授权无效"))?
                    .into();
                if self.check(cancel).is_err() {
                    self.disconnect();
                    return Err(error("连接已取消"));
                }
                self.target = target;
                self.identity = Some(identity);
                self.pending_until = Some(Instant::now() + Duration::from_secs(12));
                self.shared
                    .edit(|s| s["connectionPhase"] = "waiting_host".into());
                self.poll_grant(cancel)?;
            }
            _ => return Err(error("未知账号动作")),
        }
        Ok(())
    }
    fn create_code(&mut self, cancel: &Arc<AtomicBool>) -> ProviderResult<()> {
        require(self.view()["access"] == true && self.host_identity.is_some(), "请先允许控制本机")?;
        let response = self.call("code", json!({}), cancel)?;
        self.check(cancel)?;
        let code = response["code"].as_str()
            .filter(|s| s.len() == 6 && s.bytes().all(|b| b.is_ascii_digit()))
            .ok_or_else(|| error("临时授权码无效"))?;
        let expires = response["expiresAt"].as_u64()
            .filter(|n| *n > now() && *n <= now() + 605000)
            .ok_or_else(|| error("临时授权码期限无效"))?;
        let generation = response["generation"].as_str().filter(|s| s.len() == 36)
            .ok_or_else(|| error("临时授权码代次无效"))?;
        self.shared.edit(|s| {
            s["code"] = code.into(); s["codeExpiresAt"] = expires.into();
            s["codeGeneration"] = generation.into();
        });
        Ok(())
    }
    fn login_poll(&mut self, cancel: &Arc<AtomicBool>) -> ProviderResult<()> {
        if Instant::now() >= self.login_until {
            self.cancel_login();
            self.shared.edit(|s| {
                s["loginPhase"] = "expired".into();
                s["qr"] = "".into();
                s["phase"] = "idle".into();
            });
            return Err(ProviderError {
                status: 410,
                transient: false,
                message: "登录请求已过期".into(),
            });
        }
        let result = self.call("login/poll", json!({"poll":self.login}), cancel)?;
        if result["pending"] == true {
            return self.check(cancel);
        }
        self.session = result["session"]
            .as_str()
            .filter(|s| token(s))
            .ok_or_else(|| error("账号服务未确认登录"))?
            .into();
        self.login.clear();
        if self.check(cancel).is_err() {
            let _ = self.call("logout", json!({}), &AtomicBool::new(false));
            self.local_logout();
            return Err(error("迟到登录结果已丢弃"));
        }
        // Login binds the account; it keeps the already persisted device identity.
        let shared = self.shared.clone();
        let _fence = shared
            .fence
            .lock()
            .map_err(|_| error("账号提交状态不可用"))?;
        self.check(cancel)?;
        if let Some(store) = &mut self.store {
            store
                .commit(&self.device, &self.credential)
                .map_err(|e| error(&e))?;
        }
        self.shared.edit(|s| {
            s["signed"] = true.into();
            s["phase"] = "signed_in".into();
            s["loginPhase"] = "signed_in".into();
            s["qr"] = "".into();
            s["completed"] = "login".into();
        });
        drop(_fence);
        self.presence(cancel)
    }
    fn presence(&mut self, cancel: &Arc<AtomicBool>) -> ProviderResult<()> {
        require(!self.credential.is_empty(), "设备身份尚未准备好")?;
        // A stopped host may have been offline. Withdraw its old grants before
        // re-advertising even if a restarted process has the same UUID and PEM.
        if self.host_lease_expired() { self.stop_host(cancel)?; }
        if self.stop_pending {
            self.clear_host();
        }
        let host = if !self.stop_pending && self.view()["access"] == true {
            self.host.as_ref().and_then(|h| h.identity())
        } else {
            None
        };
        if self.host_identity != host {
            self.clear_host();
            self.host_identity = host.clone();
        }
        for round in 0..2 {
            let requested = Instant::now();
            let response = self.call(
                "presence",
                json!({"host":host,"applied":self.applied}),
                cancel,
            )?;
            self.check(cancel)?;
            // A response can arrive after the old Sunshine lease expired.
            // Do not reinstall that batch, even if the directory is still live.
            if self.host_lease_expired() {
                self.stop_host(cancel)?;
                return Err(error("本机连接授权已到期，已停止远控。请重新开启并授权。"));
            }
            let devices = response["devices"]
                .as_array()
                .filter(|r| r.len() <= 1024)
                .ok_or_else(|| error("账号设备目录无效"))?;
            let mut seen = std::collections::HashSet::new();
            for d in devices {
                require(
                    d["id"].as_str().is_some_and(id)
                        && seen.insert(d["id"].as_str().unwrap())
                        && d["name"].as_str().is_some_and(|n| {
                            !n.is_empty() && n.len() <= 256 && !n.chars().any(char::is_control)
                        })
                        && ["self", "online", "access"]
                            .iter()
                            .all(|k| d[k].is_boolean())
                        && d["last"].as_u64().is_some(),
                    "账号设备目录格式无效",
                )?;
            }
            let grants = response["grants"]
                .as_array()
                .filter(|g| g.len() <= 8)
                .ok_or_else(|| error("账号租约列表无效"))?;
            let mut ids = Vec::new();
            let mut certificates = Vec::new();
            for g in grants {
                let id = g["id"]
                    .as_str()
                    .filter(|s| token(s))
                    .ok_or_else(|| error("账号租约标识无效"))?;
                let pem = g["pem"]
                    .as_str()
                    .filter(|s| s.len() <= 4096)
                    .ok_or_else(|| error("账号租约证书无效"))?;
                require(
                    !ids.iter().any(|s| s == id) && !certificates.iter().any(|s| s == pem),
                    "账号租约重复",
                )?;
                ids.push(id.to_string());
                certificates.push(pem.to_string());
            }
            require(host.is_some() || ids.is_empty(), "未授权本机收到账号租约")?;
            if host.is_none() { self.stop_pending = false; }
            if let (Some(h), Some(identity)) = (&self.host, &host) {
                h.replace(identity, certificates, cancel.clone())
                    .map_err(|e| error(&e))?;
                self.check(cancel)?;
            }
            let changed = self.applied != ids;
            self.applied = ids;
            self.applied_at = (!self.applied.is_empty()).then_some(requested);
            require(response["permanent"].is_boolean(), "永久授权状态无效")?;
            self.shared.edit(|s|{
                // Select public fields; provider extras cannot inject secrets into IPC.
                s["devices"]=Value::Array(devices.iter().map(|d|json!({"id":d["id"],"name":d["name"],"self":d["self"],"online":d["online"],"access":d["access"],"last":d["last"]})).collect());
                s["fresh"]=true.into();s["permanent"]=response["permanent"].clone();
                s["access"] = host.is_some().into();
                if s["codeGeneration"]!=response["temporaryCode"]["generation"]||s["codeExpiresAt"].as_u64().is_none_or(|t|t<=now())||host.is_none(){s["code"]="".into();s["codeGeneration"]="".into();s["codeExpiresAt"]=0.into();}
            });
            if !changed || round == 1 {
                break;
            }
        }
        Ok(())
    }
    fn host_lease_expired(&self) -> bool {
        self.applied_at.is_some_and(|at| at.elapsed() >= Duration::from_secs(18))
    }
    fn stop_host(&mut self, cancel: &Arc<AtomicBool>) -> ProviderResult<()> {
        self.stop_pending = true;
        let host = self.host.as_ref().ok_or_else(|| error("本机远控组件不可用"))?;
        host.access(false, cancel.clone()).map_err(|e| error(&e))?;
        self.clear_host();
        self.shared.edit(|s| {
            s["access"] = false.into();
            s["code"] = "".into();
            s["codeGeneration"] = "".into();
            s["codeExpiresAt"] = 0.into();
        });
        Ok(())
    }
    fn poll_grant(&mut self, cancel: &Arc<AtomicBool>) -> ProviderResult<()> {
        match self.renew(cancel) {
            Err(error) if error.transient && self.shared.current(cancel)
                && (self.pending_until.is_some_and(|until| Instant::now() < until)
                    || self.remote.as_ref().is_some_and(AccountGrant::current)) => {
                self.shared.edit(|s| s["fresh"] = false.into());
                Ok(())
            }
            result => result,
        }
    }
    fn renew(&mut self, cancel: &Arc<AtomicBool>) -> ProviderResult<()> {
        let requested = Instant::now();
        require(self.pending_until.is_none_or(|until| requested < until),
                "等待主机确认授权超时，请重新连接")?;
        let response = self.call("grant", json!({"grant":self.grant}), cancel)?;
        self.check(cancel)?;
        require(self.pending_until.is_none_or(|until| Instant::now() < until),
                "等待主机确认授权超时，请重新连接")?;
        if response["pending"] == true {
            require(self.remote.is_none(), "主机已撤回应用连接授权")?;
            return Ok(());
        }
        if let Some(remote) = &self.remote {
            remote.renew_requested_at(&response["host"], requested).map_err(|e| error(&e))?;
            return Ok(());
        }
        let remote = AccountGrant::new(
            self.identity
                .take()
                .ok_or_else(|| error("临时身份已失效"))?,
            &response["host"],
        )
        .map_err(|e| error(&e))?;
        remote.renew_requested_at(&response["host"], requested).map_err(|e| error(&e))?;
        let name = response["host"]["name"]
            .as_str()
            .filter(|n| !n.is_empty() && n.len() <= 256 && !n.chars().any(char::is_control))
            .unwrap_or("账号设备");
        let mut record = crate::model::new_record(name, "127.0.0.1").map_err(|e| error(&e))?;
        record["address"] = remote.address().into();
        record["native_host_uuid"] = remote.host_uuid().into();
        let state = self.view();
        let quality = state["profiles"]
            .get(&self.target)
            .unwrap_or(&state["assistanceQuality"]);
        record["settings"] =
            crate::model::apply(&record["settings"], quality).map_err(|e| error(&e))?;
        let shared = self.shared.clone();
        let _fence = shared
            .fence
            .lock()
            .map_err(|_| error("账号提交状态不可用"))?;
        self.check(cancel)?;
        *shared.active.lock().unwrap_or_else(|e| e.into_inner()) = Some(remote.clone());
        *shared.connection.lock().unwrap_or_else(|e| e.into_inner()) = Some(Connection {
            grant: remote.clone(),
            record,
        });
        self.remote = Some(remote);
        self.pending_until = None;
        self.shared
            .edit(|s| s["connectionPhase"] = "authorized".into());
        Ok(())
    }
    fn failed(&mut self, e: ProviderError, cancel: &Arc<AtomicBool>) {
        if !self.shared.current(cancel) {
            return;
        }
        if !self.grant.is_empty() {
            self.disconnect();
        }
        self.clear_host();
        if e.status == 401 {
            self.local_logout();
        }
        if !self.login.is_empty() {
            self.cancel_login();
        }
        self.shared.edit(|s| {
            s["working"] = false.into();
            s["fresh"] = false.into();
            if self.initializing {
                s["pairingReady"] = false.into();
                s["servicePhase"] = "error".into();
                s["serviceErrorCode"] = e.service_code().into();
                s["pairingMessage"] = e.message.clone().into();
            }
            s["error"] = e.message.into();
            s["connecting"] = false.into();
            s["code"] = "".into();
            if s["loginPhase"] == "requesting" || s["loginPhase"] == "pending" {
                s["loginPhase"] = if e.status == 410 { "expired" } else { "failed" }.into();
                s["qr"] = "".into();
            }
            if s["target"] != "" {
                s["connectionPhase"] = "failed".into();
            }
            s["phase"] = "error".into();
        });
    }
    fn run(mut self, rx: Receiver<Command>) {
        let cancel = self.shared.cancel.lock().unwrap_or_else(|e| e.into_inner()).clone();
        if let Err(e) = self.initialize(&cancel) {
            self.failed(e, &cancel);
        }
        self.shared.edit(|s| s["working"] = false.into());
        loop {
            let active =
                !self.credential.is_empty() || !self.login.is_empty() || !self.grant.is_empty();
            let next = if active {
                rx.recv_timeout(Duration::from_millis(500))
            } else {
                rx.recv().map_err(|_| mpsc::RecvTimeoutError::Disconnected)
            };
            match next {
                Ok(Command::Close) | Err(mpsc::RecvTimeoutError::Disconnected) => break,
                Ok(Command::Action(op, frame, cancel)) => {
                    if !self.shared.current(&cancel) {
                        continue;
                    }
                    match self.action(&op, frame, &cancel) {
                        Ok(()) => {
                            if self.shared.current(&cancel) {
                                self.shared.edit(|s| {
                                    s["working"] = false.into();
                                    s["completed"] = op.clone().into();
                                });
                            }
                        }
                        Err(e) => self.failed(e, &cancel),
                    }
                    self.last = Instant::now() - Duration::from_secs(4);
                    continue;
                }
                Err(mpsc::RecvTimeoutError::Timeout) => {}
            }
            let refresh = self.remote.as_ref().is_some_and(AccountGrant::take_refresh_request);
            let heartbeat = self.last.elapsed() >= Duration::from_secs(3);
            if !refresh && !heartbeat && self.pending_until.is_none() {
                continue;
            }
            if heartbeat { self.last = Instant::now(); }
            let cancel = self
                .shared
                .cancel
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .clone();
            if !self.shared.current(&cancel) {
                continue;
            }
            let result = (|| {
                // Service the current grant before the unrelated presence call.
                // Only a positive grant reply can move the local deadline.
                if !self.grant.is_empty() {
                    self.poll_grant(&cancel)?;
                }
                // Fast admission/recovery checks must not amplify presence traffic.
                if !heartbeat { return Ok(()); }
                if !self.login.is_empty() {
                    self.login_poll(&cancel)?;
                }
                if !self.credential.is_empty() && !self.initializing {
                    if let Err(e) = self.presence(&cancel) {
                        if !e.transient { return Err(e); }
                        self.shared.edit(|s| s["fresh"] = false.into());
                    }
                }
                Ok(())
            })();
            if let Err(e) = result {
                self.failed(e, &cancel);
            }
        }
        self.disconnect();
        if !self.credential.is_empty() {
            let _ = self.call("offline", json!({}), &AtomicBool::new(false));
        }
        self.clear_host();
        self.cancel_login();
    }
}

pub fn store(directory: PathBuf, scope: String) -> IdentityStore {
    IdentityStore::new(directory, scope)
}

#[cfg(test)]
#[path = "account_tests.rs"]
mod tests;
