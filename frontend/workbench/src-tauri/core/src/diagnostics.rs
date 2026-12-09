//! Owned, opt-in diagnostic component. Only fixed semantic fields leave Core.
use serde_json::{json, Value};
use std::{collections::VecDeque, fs::{self, OpenOptions}, io::Write,
    os::unix::fs::{OpenOptionsExt, PermissionsExt}, path::{Path, PathBuf},
    process::{Child, Command, Stdio}, thread::{self, JoinHandle},
    time::{Duration, Instant, SystemTime, UNIX_EPOCH}};

fn now() -> u64 { SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_millis() as u64 }
fn monotonic_us() -> u64 {
    let mut t = libc::timespec { tv_sec: 0, tv_nsec: 0 };
    if unsafe { libc::clock_gettime(libc::CLOCK_MONOTONIC, &mut t) } == 0 {
        t.tv_sec as u64 * 1_000_000 + t.tv_nsec as u64 / 1000
    } else { 0 }
}
fn private_write(path: &Path, value: &Value) -> Result<(), String> {
    let temporary = path.with_extension("tmp");
    let mut file = OpenOptions::new().create(true).truncate(true).write(true).mode(0o600)
        .open(&temporary).map_err(|_| "无法保存诊断设置")?;
    file.set_permissions(fs::Permissions::from_mode(0o600)).map_err(|_| "无法保存诊断设置")?;
    serde_json::to_writer(&mut file, value).map_err(|_| "无法保存诊断设置")?;
    file.sync_all().map_err(|_| "无法保存诊断设置")?;
    fs::rename(temporary, path).map_err(|_| "无法保存诊断设置".into())
}
fn read_json(path: &Path, max: u64) -> Option<Value> {
    (fs::metadata(path).ok()?.len() <= max).then_some(())?;
    serde_json::from_slice(&fs::read(path).ok()?).ok()
}
fn component(runtime: &Path) -> PathBuf { runtime.join("libexec/diagnostics/collect.py") }
fn run_json(runtime: &Path, args: &[String]) -> Result<Value, String> {
    let output = Command::new("/usr/bin/python3").arg("-B").arg(component(runtime))
        .args(args).stdin(Stdio::null()).stderr(Stdio::null()).output()
        .map_err(|_| "诊断组件未能启动，请检查更新后重试")?;
    if output.stdout.len() > 65536 { return Err("诊断配置结果无法读取".into()); }
    let value: Value = serde_json::from_slice(&output.stdout).map_err(|_| "诊断配置结果无法读取")?;
    if output.status.success() { Ok(value) } else { Err(config_message(&value).into()) }
}
fn config_message(v: &Value) -> &'static str {
    match v["phase"].as_str().or(v["error_code"].as_str()).unwrap_or("") {
        "needs_configuration" => "尚未找到诊断授权，请在软件内选择已有诊断配置",
        "configuration_ambiguous" => "找到多份诊断配置，请选择本次使用的配置",
        _ => "诊断配置暂不可用，请选择已有诊断配置后重试",
    }
}

pub(crate) fn error_code(s: &str) -> &'static str {
    if s.is_empty() { "" }
    else if s.contains("查看器组件路径或权限") { "viewer_path_permissions" }
    else if s.contains("查看器组件缺失") { "viewer_missing" }
    else if s.contains("查看器") && (s.contains("启动") || s.contains("初始化")) { "viewer_launch_failed" }
    else if s.contains("授权码") { "authorization_code" }
    else if s.contains("授权") || s.contains("认证") { "authorization_failed" }
    else if s.contains("超时") { "connection_timeout" }
    else if s.contains("解码") { "decode_failed" }
    else if s.contains("媒体") || s.contains("画面") { "media_failed" }
    else if s.contains("服务") { "service_unavailable" }
    else { "operation_failed" }
}

enum JobResult { Configuration(Value), Ime(Value) }
pub(crate) struct Diagnostics {
    runtime: PathBuf,
    root: PathBuf,
    child: Option<Child>,
    stopping: bool,
    job: Option<JoinHandle<Result<JobResult, String>>>,
    pending_start: Option<String>,
    phase: String,
    error: String,
    enabled: bool,
    mode: String,
    configured: bool,
    notification_configured: bool,
    collector: Value,
    ime: Value,
    ime_busy: bool,
    events: VecDeque<Value>,
    last_read: Instant,
    last_observation: Value,
    last_stage: Value,
    sequence: u64,
    operation: String,
    connection_operation: String,
    session_id: Option<String>,
}
impl Diagnostics {
    pub(crate) fn new(config: &Path, runtime: &Path) -> Result<Self, String> {
        let root = config.join("diagnostics");
        fs::create_dir_all(&root).map_err(|_| "无法准备诊断目录")?;
        fs::set_permissions(&root, fs::Permissions::from_mode(0o700)).map_err(|_| "无法准备诊断目录")?;
        let prefs = read_json(&root.join("settings.json"), 8192).unwrap_or(json!({}));
        let notification_configured = read_json(&root.join("notification.json"), 8192)
            .is_some_and(|v| v["webhook_url"].as_str().is_some_and(|s| !s.is_empty()));
        let configured = root.join("config.json").is_file();
        Ok(Self { runtime: runtime.into(), root, child: None, stopping: false, job: None,
            pending_start: None, phase: "stopped".into(), error: String::new(),
            enabled: prefs["enabled"] == true, mode: "summary".into(), configured,
            notification_configured, collector: json!({}), ime: Value::Null, ime_busy: false,
            events: VecDeque::new(), last_read: Instant::now() - Duration::from_secs(2),
            last_observation: Value::Null, last_stage: Value::Null, sequence: 0,
            operation: String::new(), connection_operation: String::new(), session_id: None })
    }
    fn save(&self) -> Result<(), String> { private_write(&self.root.join("settings.json"), &json!({"enabled":self.enabled})) }
    pub(crate) fn resume(&mut self) {
        if self.enabled { if let Err(e) = self.start("summary") { self.error = e; } }
    }
    pub(crate) fn busy(&self) -> bool { self.child.is_some() || self.job.is_some() }
    pub(crate) fn inspect(&mut self, selected: Option<PathBuf>, migrate: bool) -> Result<(), String> {
        if self.job.is_some() || self.child.is_some() { return Err("请先停止采集或等待当前诊断操作结束".into()); }
        let runtime = self.runtime.clone();
        let root = self.root.clone();
        self.error.clear(); self.phase = "checking".into();
        self.job = Some(thread::spawn(move || {
            let mut args = vec![if migrate {"--migrate-config"} else {"--inspect-config"}.into(),
                "--runtime".into(), runtime.to_string_lossy().into_owned()];
            if let Some(path) = selected.or_else(|| root.join("config.json").is_file().then(|| root.join("config.json"))) {
                args.extend(["--config".into(), path.to_string_lossy().into_owned()]);
            }
            if migrate { args.extend(["--destination".into(), root.join("config.json").to_string_lossy().into_owned()]); }
            run_json(&runtime, &args).map(JobResult::Configuration)
        }));
        Ok(())
    }
    pub(crate) fn start(&mut self, mode: &str) -> Result<(), String> {
        if !matches!(mode, "summary" | "detail") { return Err("诊断模式无效".into()); }
        if self.busy() { return Err("请先停止当前采集再切换模式".into()); }
        self.enabled = true; self.save()?;
        self.mode = mode.into();
        self.pending_start = Some(mode.into());
        self.inspect(None, true)
    }
    fn spawn(&mut self) -> Result<(), String> {
        let _ = fs::remove_file(self.root.join("status.json"));
        self.collector = json!({});
        let child = Command::new("/usr/bin/python3").arg("-B").arg(component(&self.runtime))
            .arg("--runtime").arg(&self.runtime)
            .arg("--config").arg(self.root.join("config.json"))
            .arg("--state-file").arg(self.root.join("status.json"))
            .arg("--core-events").arg(self.root.join("core-events.jsonl"))
            .arg("--notification-config").arg(self.root.join("notification.json"))
            .arg("--mode").arg(&self.mode)
            .arg("--duration-seconds").arg(if self.mode == "detail" {"120"} else {"21600"})
            .stdin(Stdio::null()).stdout(Stdio::null()).stderr(Stdio::null()).spawn()
            .map_err(|_| "诊断组件未能启动，请检查更新后重试")?;
        self.child = Some(child); self.stopping = false; self.phase = "starting".into();
        self.last_read = Instant::now() - Duration::from_secs(2);
        Ok(())
    }
    pub(crate) fn stop(&mut self, remember: bool) -> Result<(), String> {
        if remember { self.enabled = false; self.save()?; }
        self.pending_start = None;
        if let Some(child) = &mut self.child {
            if child.try_wait().map_err(|_| "无法读取诊断退出状态")?.is_none() {
                if unsafe { libc::kill(child.id() as i32, libc::SIGTERM) } != 0 {
                    return Err("未能请求诊断停止".into());
                }
                self.stopping = true; self.phase = "stopping".into();
            }
        } else if self.job.is_none() { self.phase = "stopped".into(); }
        Ok(())
    }
    pub(crate) fn set_notification(&mut self, value: &str) -> Result<(), String> {
        if !value.is_empty() {
            let u = url::Url::parse(value).map_err(|_| "请输入从Orca卡片复制的完整通知URL")?;
            if !matches!(u.scheme(), "https" | "http") || u.host_str().is_none() || !u.username().is_empty() || u.password().is_some() {
                return Err("请输入有效的Orca通知URL".into());
            }
        }
        private_write(&self.root.join("notification.json"), &json!({"webhook_url":value}))?;
        self.notification_configured = !value.is_empty();
        Ok(())
    }
    pub(crate) fn check_ime(&mut self) -> Result<(), String> {
        if self.job.is_some() { return Err("诊断检查正在进行，请稍候".into()); }
        self.ime_busy = true; self.error.clear();
        let script = self.runtime.join("libexec/diagnostics/check-ime.py");
        self.job = Some(thread::spawn(move || {
            let output = Command::new("/usr/bin/python3").arg("-B").arg(script)
                .stdin(Stdio::null()).stderr(Stdio::null()).output().map_err(|_| "输入法检查组件未能启动")?;
            if !output.status.success() || output.stdout.len() > 65536 { return Err("输入法检查未完成".into()); }
            serde_json::from_slice(&output.stdout).map(JobResult::Ime).map_err(|_| "输入法检查结果无法读取".into())
        }));
        Ok(())
    }
    pub(crate) fn poll(&mut self) -> bool {
        let mut changed = false;
        if self.job.as_ref().is_some_and(|j| j.is_finished()) {
            changed = true;
            let result = self.job.take().unwrap().join().unwrap_or_else(|_| Err("诊断检查未完成".into()));
            self.ime_busy = false;
            match result {
                Ok(JobResult::Ime(value)) => { self.ime = value; }
                Ok(JobResult::Configuration(value)) => {
                    self.configured = self.root.join("config.json").is_file() || value["ready"] == true;
                    self.phase = if self.configured {"stopped"} else {"needs_configuration"}.into();
                    if self.pending_start.take().is_some() {
                        if let Err(error) = self.spawn() { self.error = error; self.phase = "error".into(); }
                    }
                }
                Err(error) => { self.error = error; self.pending_start = None; if self.child.is_none() { self.phase = "needs_configuration".into(); } }
            }
        }
        if self.last_read.elapsed() >= Duration::from_secs(1) {
            self.last_read = Instant::now();
            if let Some(value) = read_json(&self.root.join("status.json"), 256 * 1024) {
                if value != self.collector {
                    self.collector = value;
                    if self.child.is_some() && !self.stopping {
                        self.phase = self.collector["phase"].as_str().unwrap_or("running").into();
                    }
                    changed = true;
                }
            }
        }
        if let Some(child) = &mut self.child {
            if let Ok(Some(status)) = child.try_wait() {
                self.child = None; self.stopping = false; self.phase = "stopped".into(); changed = true;
                if !status.success() && self.collector["error"].as_str().unwrap_or("").is_empty() {
                    self.error = "诊断组件已停止，请查看状态后重新启用".into();
                }
            }
        }
        changed
    }
    pub(crate) fn shutdown(&mut self) -> Result<(), String> {
        self.stop(false)?;
        let deadline = Instant::now() + Duration::from_secs(15);
        while self.busy() && Instant::now() < deadline {
            self.poll(); thread::sleep(Duration::from_millis(25));
        }
        if self.busy() { Err("诊断仍在正常收尾，请稍候再关闭".into()) } else { Ok(()) }
    }
    fn log(&mut self, mut event: Value) {
        event["observed_at_ms"] = now().into();
        event["monotonic_us"] = monotonic_us().into();
        if event["kind"] == "operation_stage" {
            if self.events.len() >= 40 { self.events.pop_front(); }
            self.events.push_back(event.clone());
        }
        let path = self.root.join("core-events.jsonl");
        if fs::metadata(&path).is_ok_and(|m| m.len() >= 2 * 1024 * 1024) {
            let _ = fs::rename(&path, self.root.join("core-events.previous.jsonl"));
        }
        if let Ok(mut file) = OpenOptions::new().create(true).append(true).mode(0o600).open(path) {
            let _ = writeln!(file, "{event}");
        }
    }
    pub(crate) fn action(&mut self, action: &str, error: &str) {
        let label = match action {
            "account.connect" | "session.connect" | "session.launch" => "connect",
            "account.disconnect" | "session.cancel" | "session.exit" => "disconnect",
            "session.show" => "focus",
            "quality.apply" | "account.assistQuality" | "account.quality" | "session.tuning.bitrate" | "session.tuning.automatic" => "quality",
            "session.ime" => "ime_composition",
            "session.clipboard.send" | "session.clipboard.receive" => "clipboard_transfer",
            _ => return,
        };
        self.sequence += 1;
        self.operation = format!("op-{}-{}", std::process::id(), self.sequence);
        if label == "connect" { self.connection_operation = self.operation.clone(); self.session_id = None; }
        self.log(json!({"kind":"operation_stage","source":"core","action":label,
            "stage":if error.is_empty(){"controller_produced"}else{"failed"},"ok":error.is_empty(),
            "error_code":error_code(error),"operation_id":self.operation,"session_id":self.session_id}));
    }
    pub(crate) fn observe(&mut self, account: &Value, session: &Value, host: &Value, error: &str) {
        let phase = account["connectionPhase"].as_str().unwrap_or("idle");
        let account_phase = if ["idle","authorizing","waiting_host","authorized","connected","cancelled","failed"].contains(&phase) {phase} else {"unknown"};
        self.session_id = session["session_id"].as_str().map(str::to_owned);
        let failure = if !error.is_empty() {error_code(error)} else {session["error_code"].as_str().unwrap_or("")};
        let snapshot = json!({"kind":"diagnostic_snapshot","source":"core","session_id":self.session_id,
            "servicePhase":account["servicePhase"],"serviceStage":account["serviceStage"],"serviceErrorCode":account["serviceErrorCode"],
            "operation_id":self.connection_operation,"account_phase":account_phase,"session_phase":session["phase"],
            "failed":session["failed"],"rendered":session["rendered"],"error_code":failure,
            "host_ready":host["ready"],"media":session["media"],"input":session["input"]});
        let stage = json!({"account":account_phase,"session":session["phase"],"error":failure,"rendered":session["rendered"]});
        if stage != self.last_stage {
            self.last_stage = stage;
            if !self.connection_operation.is_empty() {
                let failed = !failure.is_empty() || account_phase == "failed" || session["failed"] == true;
                self.log(json!({"kind":"operation_stage","source":"core","action":"connect",
                    "stage":if failed {"failed"} else if session["rendered"] == true {"present"} else if account_phase == "cancelled" {"cancelled"} else {"result"},
                    "ok":!failed,"session_id":self.session_id,"operation_id":self.connection_operation,
                    "account_phase":account_phase,"session_phase":session["phase"],"error_code":failure}));
            }
        }
        if snapshot != self.last_observation {
            self.last_observation = snapshot.clone();
            self.log(snapshot);
        }
    }
    pub(crate) fn snapshot(&self) -> Value {
        let status = &self.collector;
        json!({"available":component(&self.runtime).is_file(),"phase":self.phase,"active":self.child.is_some(),
            "busy":self.job.is_some() || self.stopping,"enabled":self.enabled,"configured":self.configured,
            "mode":self.mode,"error":self.error,"message":status["message"],
            "observedAt":status["observed_at_ms"],"lastAckAt":status["last_ack_at_ms"],"batches":status["batches"],
            "roles":status["roles"],"summary":status["summary"],"coverage":status["coverage"],
            "detailUntil":status["detail_until"],"notification":status["notification"],
            "notificationConfigured":self.notification_configured,
            "imeBusy":self.ime_busy,"ime":self.ime,"current":self.last_observation,"events":self.events,
            "lifecycle":"关闭远岚会停止采集；启用状态保留，重开后按低频摘要恢复。详细诊断最多120秒。"})
    }
}
impl Drop for Diagnostics {
    fn drop(&mut self) { let _ = self.shutdown(); }
}
