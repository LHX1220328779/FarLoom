//! Workbench's Rust service and owned native host. No Qt fallback is permitted.
pub mod account;
pub mod account_provider;
mod account_store;
mod diagnostics;
mod files;
mod files_channel;
mod json;
pub use files::FileTicket;
mod model;
mod session;
mod store;
mod viewer;
#[cfg(test)]
mod update_account_tests;

use serde_json::{json, Value};
use std::path::PathBuf;
use std::time::Duration;
use store::{Snapshot, Store};

pub const SCOPE_NOTE: &str = "此开发候选支持设备库与画质设置；连接和本机访问暂不可用。";
pub struct Workbench {
    account: account::Account,
    store: Store,
    snapshot: Option<Snapshot>,
    devices: Vec<model::Device>,
    selected: Option<usize>,
    draft: bool,
    ready: bool,
    closed: bool,
    last_id: u64,
    channel: u64,
    epoch: u64,
    revision: u64,
    error: String,
    appearance: Value,
    dark: bool,
    reduced: bool,
    host: Option<farloom_host::Host>,
    runtime: Option<PathBuf>,
    close_requested: bool,
    host_exit_requested: bool,
    session: Option<session::Session>,
    runtime_available: bool,
    files: Option<farloom_files::Files>,
    updater: Option<farloom_updater::Updater>,
    restart_requested: bool,
    diagnostics: Option<diagnostics::Diagnostics>,
}
impl Workbench {
    /// Only the native adapter selects a directory. IPC never accepts paths.
    pub fn new(config_directory: PathBuf, dark: bool, reduced: bool) -> Self {
        Self {
            account: account::Account::disabled(),
            store: Store::new(config_directory),
            snapshot: None,
            devices: vec![],
            selected: None,
            draft: false,
            ready: false,
            closed: false,
            last_id: 0,
            channel: 0,
            epoch: 0,
            revision: 0,
            error: String::new(),
            appearance: json!({"theme":"system","solid":false,"reduceMotion":false,"contrast":false}),
            dark,
            reduced,
            host: None,
            runtime: None,
            close_requested: false,
            host_exit_requested: false,
            session: None,
            runtime_available: false,
            files: None,
            updater: None,
            restart_requested: false,
            diagnostics: None,
        }
    }
    /// Runtime is derived by the native adapter from its own installed binary.
    /// An old Qt package cannot satisfy the new runtime marker on host.start.
    pub fn with_host(
        config: PathBuf,
        runtime: PathBuf,
        dark: bool,
        reduced: bool,
    ) -> Result<Self, String> {
        let host = farloom_host::Host::new(config.join("host"), runtime.clone())?;
        let session = session::Session::new(
            config.parent().ok_or("客户端配置根目录无效")?.to_path_buf(),
            runtime.join("bin/farloom-noqt-viewer"),
        )?;
        let runtime_available = std::fs::read(runtime.join("manifest.json"))
            .ok()
            .filter(|b| b.len() <= 512 * 1024)
            .and_then(|b| json::object(&b).ok())
            .is_some_and(|m| m["runtime_kind"] == "farloom-noqt-v1")
            && runtime.join("bin/farloom-noqt-viewer").is_file();
        let diagnostics = diagnostics::Diagnostics::new(&config, &runtime)?;
        let mut core = Self::new(config, dark, reduced);
        core.diagnostics = Some(diagnostics);
        core.files = Some(farloom_files::Files::new().map_err(|e| e.to_string())?);
        core.host = Some(host);
        core.session = Some(session);
        core.runtime = Some(runtime);
        core.runtime_available = runtime_available;
        Ok(core)
    }
    /// The desktop shell owns this X11 surface. Renderer commands cannot set it.
    pub fn set_x11_video_parent(&mut self, parent: std::num::NonZeroU32) -> Result<(), String> {
        if self.ready {
            return Err("远程画面容器必须在工作台启动前设定".into());
        }
        self.session.as_mut().ok_or("远程连接组件尚未准备好")?.set_x11_parent(parent);
        Ok(())
    }
    /// Native-only provider selection. No URL or credential is accepted from IPC.
    pub fn enable_account(&mut self, config: &std::path::Path, identity_directory: PathBuf) -> Result<(), String> {
        let provider = account_provider::HttpsProvider::from_file(config)?;
        let scope = provider.scope();
        self.account = account::Account::configured(Box::new(provider), self.host.as_ref().map(|h|Box::new(h.account_bridge()) as Box<dyn account::LeaseHost>), Some(account::store(identity_directory, scope)));
        Ok(())
    }
    pub fn with_account_provider(&mut self, provider: Box<dyn account_provider::Provider>, host: Option<Box<dyn account::LeaseHost>>) {
        self.account = account::Account::configured(provider, host, None);
    }
    pub fn account_configuration_error(&mut self, error: String) {
        self.account.configuration_error(&error);
        self.error = error;
    }
    pub fn account_copy(&self, field: &str) -> Result<String,String> { self.account.copy_value(field) }
    pub fn resume_diagnostics(&mut self) {
        if let Some(diagnostics) = &mut self.diagnostics { diagnostics.resume(); }
    }
    pub fn diagnostics_channel(&self, channel: u64) -> Result<(), String> {
        if !self.ready || self.closed || channel != self.channel { return Err("工作台已变化，请重新打开诊断设置".into()); }
        Ok(())
    }
    pub fn import_diagnostics_config(&mut self, channel: u64, path: PathBuf) -> Result<Value, String> {
        self.diagnostics_channel(channel)?;
        self.diagnostics.as_mut().ok_or("诊断组件不可用")?.inspect(Some(path), true)?;
        Ok(self.update())
    }
    fn observe_diagnostics(&mut self) {
        if let Some(diagnostics) = &mut self.diagnostics {
            let account = self.account.snapshot();
            let session = self.session.as_ref().map(|s| s.diagnostic_snapshot()).unwrap_or(Value::Null);
            let host = self.host.as_ref().map(|h| h.snapshot()).unwrap_or(Value::Null);
            let error = if self.error.is_empty() {account["error"].as_str().unwrap_or("")} else {&self.error};
            diagnostics.observe(&account, &session, &host, error);
        }
    }
    pub fn enable_updates(&mut self, cache: PathBuf) -> Result<(), String> {
        self.updater = Some(farloom_updater::Updater::new(
            self.runtime.clone().ok_or("运行目录缺失")?,
            cache,
        )?);
        Ok(())
    }
    pub fn set_update_notifier(&self, notify: std::sync::Arc<dyn Fn() + Send + Sync>) {
        if let Some(updater) = &self.updater {
            updater.set_notify(notify);
        }
    }
    fn update_installing(&self) -> bool {
        self.updater.as_ref().is_some_and(|u| u.installing())
    }
    fn install_blocker(&self) -> Option<&'static str> {
        if self.session.as_ref().is_some_and(|s| s.busy()) {
            Some("请先断开远控连接，再安装或重启")
        } else if self.host.as_ref().is_some_and(|h| {
            let s = h.snapshot();
            s["active"] == true || s["busy"] == true
        }) {
            Some("请先停止本机访问，再安装或重启")
        } else if self
            .files
            .as_ref()
            .is_some_and(|f| f.snapshot()["busy"] == true)
        {
            Some("请先完成或取消文件传输，再安装或重启")
        } else if let Some(reason) = self.account.update_blocker() {
            Some(reason)
        } else if self.draft {
            Some("请先应用或取消画质修改")
        } else {
            None
        }
    }
    pub fn restart_requested(&self) -> bool {
        self.restart_requested
    }
    pub fn restart_failed(&mut self, error: String) -> Value {
        self.closed = false;
        self.close_requested = false;
        self.host_exit_requested = false;
        self.error = error;
        self.update()
    }
    pub fn request_close(&mut self) -> Value {
        if self.update_installing() {
            self.error = "系统正在安装更新，请等待安装结果后再退出".into();
            return self.update();
        }
        self.close_requested = true;
        self.host_exit_requested = false;
        if self.session.as_ref().is_some_and(|s| s.busy()) {
            if let Err(error) = self.session.as_mut().unwrap().request_exit(true) {
                self.error = error;
            }
        } else {
            if let Some(host) = &self.host {
                host.request_exit();
            }
            self.host_exit_requested = true;
        }
        self.update()
    }
    pub fn exit_ready(&self) -> bool {
        self.close_requested
            && !self.update_installing()
            && self.host_exit_requested
            && !self.session.as_ref().is_some_and(|s| s.busy())
            && self
                .host
                .as_ref()
                .is_none_or(|h| h.snapshot()["exitReady"] == true)
    }
    pub fn needs_monitor(&self) -> bool {
        !self.closed
            && (self.close_requested
                || self.account.needs_monitor()
                || self.updater.as_ref().is_some_and(|u| u.busy())
                || self.diagnostics.as_ref().is_some_and(|d| d.busy())
                || self.session.as_ref().is_some_and(|s| s.busy())
                || self.host.as_ref().is_some_and(|h| {
                    let state = h.snapshot();
                    state["active"] == true || state["busy"] == true
                }))
    }
    pub fn poll(&mut self) -> Option<Value> {
        if !self.ready || self.closed {
            return None;
        }
        let mut changed = self.diagnostics.as_mut().is_some_and(|d| d.poll());
        changed |= self.host.as_ref().is_some_and(|host| host.poll());
        changed |= self.account.poll();
        if let Some(connection) = self.account.take_connection() {
            changed = true;
            let result = if self.runtime_ready() && !self.close_requested {
                self.session.as_mut().ok_or_else(|| "远程连接组件尚未准备好".to_string()).and_then(|session|session.inspect_account(connection.record, connection.grant))
            } else { Err("远程连接组件尚未准备好".into()) };
            if let Err(error) = result { self.error = error; let _ = self.account.dispatch("account.disconnect", &json!({})); }
        }

        changed |= self.updater.as_ref().is_some_and(|u| u.poll());
        if let Some(session) = &mut self.session {
            changed |= session.poll(|record| Self::record_matches(&self.store, record));
        }
        if let Some((record, result)) = self.session.as_mut().and_then(|s| s.take_pair_result()) {
            changed = true;
            match self.save_pair(record, &result.address, &result.host_uuid) {
                Ok(()) => self.session.as_mut().unwrap().saved(),
                Err(error) => self
                    .session
                    .as_mut()
                    .unwrap()
                    .external_error(&format!("配对已完成，但设备记录未保存：{error}")),
            }
        }
        if self.close_requested
            && !self.host_exit_requested
            && !self.session.as_ref().is_some_and(|s| s.busy())
        {
            if let Some(host) = &self.host {
                host.request_exit();
            }
            self.host_exit_requested = true;
            changed = true;
        }
        if self.session.as_ref().is_some_and(|s|s.is_account() && !s.busy()) && self.account.snapshot()["connecting"] == true {
            let _ = self.account.dispatch("account.disconnect", &json!({}));
            changed = true;
        }
        changed |= self.sync_files();
        self.observe_diagnostics();
        changed.then(|| self.update())
    }
    fn update(&mut self) -> Value {
        self.revision += 1;
        json!({"revision":self.revision,"channel":self.channel,"state":self.state()})
    }
    pub fn close(&mut self) -> Result<(), String> {
        if self.update_installing() {
            return Err("系统安装尚未结束".into());
        }
        if let Some(updater) = &mut self.updater {
            if let Err(error) = updater.shutdown(Duration::from_secs(3)) {
                self.error = error.clone();
                return Err(error);
            }
        }
        // The adapter holds the same mutex for dispatch and close. Every accepted
        // save has completed its fsync/rename before the shell may exit.
        if let Some(session) = &mut self.session {
            if session.busy() {
                return Err("远程连接尚未结束".into());
            }
            if let Err(error) = session.shutdown() {
                self.error = error.clone();
                return Err(error);
            }
        }
        if let Some(files) = &mut self.files {
            files
                .shutdown(Duration::from_secs(3))
                .map_err(|e| e.to_string())?;
        }
        if let Some(host) = &mut self.host {
            if host.snapshot()["active"] == true && !self.close_requested {
                return Err("请先确认停止本机远控".into());
            }
            if host.snapshot()["confirmExit"] == true {
                return Err("请先回答退出确认".into());
            }
            if let Err(error) = host.shutdown(Duration::from_secs(8)) {
                self.error = error.clone();
                return Err(error);
            }
        }
        self.account.shutdown()?;
        if let Some(diagnostics) = &mut self.diagnostics { diagnostics.shutdown()?; }
        self.closed = true;
        self.draft = false;
        Ok(())
    }
    pub fn failure_update(&mut self) -> Value {
        self.update()
    }
    pub fn host_address(&self) -> Result<String, String> {
        let state = self.host.as_ref().ok_or("本机远控不可用")?.snapshot();
        if state["ready"] != true {
            return Err("本机远控尚未就绪".into());
        }
        state["address"]
            .as_str()
            .filter(|s| !s.is_empty())
            .map(str::to_owned)
            .ok_or("本机地址不可用".into())
    }
    pub fn dispatch(&mut self, window: &str, frame: &Value) -> Result<Value, String> {
        if window != "main" || self.closed {
            return Err("无效窗口或工作台已关闭".into());
        }
        let packet = frame.as_object().ok_or("无效操作")?;
        let id = packet
            .get("id")
            .and_then(Value::as_u64)
            .filter(|id| (1..2_147_483_646).contains(id))
            .ok_or("无效操作编号")?;
        let action = frame["action"].as_str().ok_or("无效操作名称")?;
        if frame.to_string().len() > 4096 {
            return Err("操作过大".into());
        }
        if action == "ready" {
            Self::only(frame, &[])?;
            if frame.get("channel").is_some() {
                return Err("就绪握手不能沿用旧通道".into());
            }
        }
        if action != "ready"
            && (id <= self.last_id || frame["channel"].as_u64() != Some(self.channel))
        {
            return Err("操作已过期，请重新操作".into());
        }
        if !self.ready && action != "ready" {
            return Err("工作台尚未就绪".into());
        }
        self.last_id = id;
        self.error.clear();
        let result = self.command(action, frame);
        if let Err(error) = &result {
            self.error = error.clone();
        }
        if let Some(diagnostics) = &mut self.diagnostics { diagnostics.action(action, &self.error); }
        self.observe_diagnostics();
        self.revision += 1;
        Ok(
            json!({"id":id,"ok":result.is_ok(),"channel":self.channel,"revision":self.revision,"state":self.state()}),
        )
    }
    fn only(frame: &Value, keys: &[&str]) -> Result<(), String> {
        if frame.as_object().unwrap().keys().any(|k| {
            !["id", "action", "channel"].contains(&k.as_str()) && !keys.contains(&k.as_str())
        }) {
            return Err("操作包含未知字段".into());
        }
        Ok(())
    }
    fn refresh(&mut self) -> Result<(), String> {
        if self.draft {
            return Err("请先应用或取消画质修改".into());
        }
        self.epoch += 1;
        let previous = self.selected.map(|i| self.devices[i].address.clone());
        self.selected = None;
        self.devices.clear();
        self.snapshot = None;
        let snapshot = self.store.load()?;
        self.devices = model::devices(&snapshot.root)?;
        self.selected = self
            .devices
            .iter()
            .position(|d| Some(&d.address) == previous.as_ref())
            .or_else(|| {
                if self.devices.is_empty() {
                    None
                } else {
                    Some(0)
                }
            });
        self.snapshot = Some(snapshot);
        Ok(())
    }
    fn device_id(&self, index: usize) -> String {
        format!("{}:{index}", self.epoch)
    }
    fn index(&self, frame: &Value) -> Result<usize, String> {
        let id = frame["device"].as_str().ok_or("设备身份无效")?;
        self.devices
            .iter()
            .enumerate()
            .position(|(i, _)| self.device_id(i) == id)
            .ok_or_else(|| "设备列表已更新，请重新选择".into())
    }
    fn persist(&mut self, root: Value) -> Result<(), String> {
        let expected = self.snapshot.as_ref().ok_or("设备库尚未读取")?;
        let saved = self.store.commit(expected, root)?;
        self.devices = model::devices(&saved.root)?;
        self.snapshot = Some(saved);
        Ok(())
    }
    fn current_for_session(&self) -> Result<Value, String> {
        if self.draft {
            return Err("请先结束画质修改".into());
        }
        let index = self.selected.ok_or("请先选择设备")?;
        let expected = &self.snapshot.as_ref().ok_or("设备库尚未读取")?.root["devices"][index];
        let latest = self.store.load()?;
        let latest_rows = latest.root["devices"].as_array().ok_or("设备库已改变")?;
        if !latest_rows.iter().any(|r| r == expected) {
            return Err("设备记录已改变，请刷新后重新选择".into());
        }
        let mut record = expected.clone();
        record["settings"] = self.devices[index].settings.clone();
        record["address"] = self.devices[index].address.clone().into();
        Ok(record)
    }
    fn record_matches(store: &Store, record: &Value) -> Result<(), String> {
        let root = store.load()?.root;
        for saved in root["devices"].as_array().ok_or("设备库已改变")? {
            let device = model::device(saved)?;
            if record["address"] != device.address {
                continue;
            }
            let mut expanded = saved.clone();
            expanded["settings"] = device.settings;
            expanded["address"] = device.address.into();
            if expanded == *record {
                return Ok(());
            }
        }
        Err("已选设备在连接过程中改变，未继续启动".into())
    }
    fn save_pair(&mut self, mut record: Value, address: &str, uuid: &str) -> Result<(), String> {
        if record["address"] != address {
            return Err("配对地址已改变".into());
        }
        record["native_host_uuid"] = uuid.into();
        model::device(&record)?;
        let latest = self.store.load()?;
        if model::devices(&latest.root)?
            .iter()
            .any(|d| d.address == address)
        {
            return Err("设备已由其他操作加入，请刷新".into());
        }
        let mut root = latest.root.clone();
        root["devices"].as_array_mut().unwrap().push(record);
        self.store.commit(&latest, root)?;
        self.refresh()?;
        self.selected = self.devices.iter().position(|d| d.address == address);
        Ok(())
    }
    fn runtime_ready(&self) -> bool {
        self.runtime_available
    }
    fn command(&mut self, action: &str, frame: &Value) -> Result<(), String> {
        if action.starts_with("diagnostics.") {
            let fields: &[&str] = match action {
                "diagnostics.start" => &["mode"],
                "diagnostics.notification" => &["url"],
                "diagnostics.stop" | "diagnostics.refresh" | "diagnostics.ime" => &[],
                _ => return Err("诊断动作无效".into()),
            };
            Self::only(frame, fields)?;
            let diagnostics = self.diagnostics.as_mut().ok_or("诊断组件不可用")?;
            return match action {
                "diagnostics.start" => diagnostics.start(frame["mode"].as_str().unwrap_or("summary")),
                "diagnostics.stop" => diagnostics.stop(true),
                "diagnostics.refresh" => diagnostics.inspect(None, false),
                "diagnostics.notification" => diagnostics.set_notification(frame["url"].as_str().ok_or("请输入通知URL")?),
                "diagnostics.ime" => diagnostics.check_ime(),
                _ => unreachable!(),
            };
        }
        if action.starts_with("update.") {
            Self::only(frame, &[])?;
            if matches!(action, "update.install" | "update.restart") {
                if let Some(reason) = self.install_blocker() {
                    return Err(reason.into());
                }
                if self.close_requested {
                    return Err("窗口正在关闭，未开始安装".into());
                }
            }
            let updater = self.updater.as_ref().ok_or("此安装尚未配置更新器")?;
            if action == "update.restart" {
                if !updater.installed() {
                    return Err("系统尚未确认安装完成".into());
                }
                self.restart_requested = true;
                self.request_close();
                return Ok(());
            }
            return updater.dispatch(action);
        }
        if self.update_installing() && action != "ready" {
            return Err("正在安装更新，请等待完成后再操作".into());
        }
        if self.restart_requested && action != "ready" {
            return Err("更新已完成，请重新打开远岚".into());
        }
        if action.starts_with("account.") {
            let fields: &[&str] = match action {
                "account.connect" => &["target", "password", "mode"], "account.password" => &["password"],
                "account.forget" => &["target"], "account.access" => &["value"], "account.copy" => &["field"],
                "account.quality" => &["target", "draft"], "account.assistQuality" => &["draft"],
                "account.login" | "account.cancelLogin" | "account.refresh" | "account.logout" | "account.code" | "account.disconnect" => &[],
                _ => return Err("账号动作无效".into()),
            };
            Self::only(frame, fields)?;
            // Stop our native host immediately, even when the directory worker
            // is still in an HTTPS request. The worker reconciles the grant list.
            if action == "account.access" && frame["value"] == false {
                if let Some(host) = &self.host { host.stop(); }
            }
            if action == "account.connect" && (self.draft || !self.runtime_ready() || self.session.as_ref().is_some_and(|s|s.busy()) || self.close_requested) {
                return Err("请先结束当前操作并确认连接组件可用".into());
            }
            if action == "account.connect" {
                // A completed account Session belongs to the previous attempt.
                // Retire it before the next authorization starts, so poll() cannot
                // mistake the new pending request for that old session's cleanup.
                if let Some(session) = &mut self.session {
                    if session.is_account() { session.reset()?; }
                }
            }
            if matches!(action, "account.disconnect" | "account.logout") {
                if let Some(session) = &mut self.session { if session.is_account() && session.busy() { session.cancel()?; } }
            }
            return self.account.dispatch(action, frame);
        }
        if self.account.snapshot()["connecting"] == true && matches!(action, "device.add" | "session.connect" | "session.inspect" | "session.retry" | "session.softwareRetry") {
            return Err("请先结束账号连接".into());
        }
        if action.starts_with("session.") || action == "device.add" {
            Self::only(
                frame,
                match action {
                    "device.add" => &["name", "address", "existing"],
                    "session.launch" => &["index"],
                    "session.resume" | "session.exit" => &["value"],
                    "session.audio.local" | "session.audio.host" | "session.ime" => &["value"],
                    "session.displays.switch" => &["display"],
                    "session.tuning.bitrate" => &["percent"],
                    "session.tuning.automatic" => &["value"],
                    _ => &[],
                },
            )?;
            if action == "session.reset" && self.session.is_none() {
                return Ok(());
            }
            if self.session.is_none() {
                return Err("此开发候选尚未提供该功能，操作未执行".into());
            }
            match action {
                "session.softwareRetry" => {
                    let record = self.current_for_session()?;
                    return self.session.as_mut().unwrap().retry_software(record);
                }
                "session.inspect" | "session.connect" | "session.retry" => {
                    if !self.runtime_ready() {
                        return Err("远程连接组件尚未准备好".into());
                    }
                    let record = self.current_for_session()?;
                    return self
                        .session
                        .as_mut()
                        .unwrap()
                        .inspect(record, action != "session.inspect");
                }
                "device.add" => {
                    return Err("请在远程连接页输入设备 ID 与授权码".into());
                }
                "session.launch" => {
                    self.current_for_session()?;
                    Self::record_matches(
                        &self.store,
                        self.session
                            .as_ref()
                            .unwrap()
                            .record()
                            .ok_or("请重新检查设备")?,
                    )?;
                    let index = frame["index"]
                        .as_u64()
                        .filter(|i| *i <= 2048)
                        .ok_or("应用选择无效")?;
                    return self.session.as_mut().unwrap().launch_index(index as usize);
                }
                "session.resume" => {
                    let value = frame["value"].as_bool().ok_or("恢复同意无效")?;
                    // Declining consent must remain available after an external
                    // config change. Only starting/resuming requires the record.
                    if value && self.session.as_ref().is_some_and(|s|s.is_account()) {
                        if !self.account.connection_current() { return Err("账号授权已失效".into()); }
                    } else if value {
                        self.current_for_session()?;
                        Self::record_matches(
                            &self.store,
                            self.session
                                .as_ref()
                                .unwrap()
                                .record()
                                .ok_or("请重新检查设备")?,
                        )?;
                    }
                    return self.session.as_mut().unwrap().resume(value);
                }
                "session.exit" => {
                    let value = frame["value"].as_bool().ok_or("退出同意无效")?;
                    let exit_app = self.session.as_mut().unwrap().answer_exit(value)?;
                    if exit_app {
                        self.close_requested = true;
                        self.host_exit_requested = false;
                    }
                    if !value {
                        self.close_requested = false;
                        self.host_exit_requested = false;
                    }
                    return Ok(());
                }
                "session.cancel" => return self.session.as_mut().unwrap().cancel(),
                "session.show" => return self.session.as_mut().unwrap().show(),
                "session.reset" => return self.session.as_mut().unwrap().reset(),
                "session.tuning.bitrate" | "session.tuning.automatic" =>
                    return self.session.as_mut().unwrap().auto_bitrate_action(action, frame),
                "session.audio.local" | "session.audio.host" | "session.ime" |
                "session.displays.open" | "session.displays.refresh" | "session.displays.close" |
                "session.displays.switch" | "session.tuning.refresh" |
                "session.clipboard.send" | "session.clipboard.receive" =>
                    return self.session.as_mut().unwrap().control_action(action, frame),
                _ => return Err("该会话能力尚未迁移，操作未执行".into()),
            }
        }
        if self.session.as_ref().is_some_and(|s| s.busy())
            && action != "ready"
            && !matches!(action, "host.exit" | "host.stop")
        {
            return Err("请先结束当前连接操作".into());
        }
        if action.starts_with("host.") {
            if matches!(action, "host.pair" | "host.approve" | "host.reject") {
                return Err("本机使用设备 ID 与授权码授权，请在本机访问页管理".into());
            }
            let fields: &[&str] = match action {
                "host.start" => &["network"],
                "host.exit" => &["value"],
                "host.approve" => &["target", "alias", "pin"],
                "host.access" => &["target", "expected"],
                "host.revoke" => &["target"],
                "host.reject" => &["target"],
                "host.stop" | "host.back" | "host.pair" | "host.clients" | "host.copy" => &[],
                _ => return Err("此本机操作尚未提供".into()),
            };
            Self::only(frame, fields)?;
            if self.draft && action != "host.exit" {
                return Err("请先结束画质修改".into());
            }
            let host = self.host.as_ref().ok_or("本机远控不可用")?;
            if action == "host.start" {
                let runtime = self.runtime.as_ref().ok_or("本机组件尚未准备好")?;
                let bytes = std::fs::read(runtime.join("manifest.json"))
                    .map_err(|_| "本机远控组件尚未准备好")?;
                if bytes.len() > 512 * 1024
                    || json::object(&bytes)?["runtime_kind"] != "farloom-noqt-v1"
                {
                    return Err("本机远控组件版本不匹配，操作未执行".into());
                }
            }
            if action == "host.copy" {
                self.host_address()?;
                return Ok(());
            }
            host.dispatch(action, frame)?;
            if action == "host.exit" && frame["value"] == false {
                self.close_requested = false;
                self.host_exit_requested = false;
            }
            return Ok(());
        }
        match action {
            "appearance.set" => {
                Self::only(frame, &["prefs"])?;
                self.store.save_appearance(&self.appearance, &frame["prefs"])?;
                self.appearance = frame["prefs"].clone();
            }
            "ready" => {
                Self::only(frame, &[])?;
                // A renderer reload starts a new command generation. Delayed
                // operations from the old page cannot mutate the reloaded state.
                self.account.invalidate_login();
                self.channel += 1;
                if let Some(files) = &self.files {
                    files.unbind();
                }
                self.ready = true;
                self.draft = false;
                // Reloading the renderer cannot associate a live session with
                // a different row if another process edited devices.json.
                if !self.session.as_ref().is_some_and(|s| s.busy()) {
                    self.refresh()?;
                }
                self.appearance = self.store.appearance()?;
            }
            "devices.refresh" => {
                Self::only(frame, &[])?;
                self.refresh()?;
                self.appearance = self.store.appearance()?;
            }
            "device.select" | "device.rename" | "device.remove" => {
                Self::only(
                    frame,
                    if action == "device.rename" {
                        &["device", "name"]
                    } else {
                        &["device"]
                    },
                )?;
                if self.draft {
                    return Err("请先应用或取消画质修改".into());
                }
                let index = self.index(frame)?;
                if action == "device.select" {
                    if let Some(session) = &mut self.session {
                        session.reset()?;
                    }
                    self.selected = Some(index);
                    return Ok(());
                }
                let mut root = self.snapshot.as_ref().ok_or("设备库尚未读取")?.root.clone();
                let rows = root["devices"].as_array_mut().unwrap();
                if action == "device.rename" {
                    let name = frame["name"].as_str().ok_or("设备名称无效")?.trim();
                    rows[index]["name"] = name.into();
                    model::device(&rows[index])?;
                } else {
                    rows.remove(index);
                }
                let selected_address = self.selected.map(|i| self.devices[i].address.clone());
                self.persist(root)?;
                self.epoch += 1;
                self.selected = self
                    .devices
                    .iter()
                    .position(|d| Some(&d.address) == selected_address.as_ref())
                    .or_else(|| {
                        if self.devices.is_empty() {
                            None
                        } else {
                            Some(0)
                        }
                    });
            }
            "quality.begin" => {
                Self::only(frame, &[])?;
                if self.draft || self.selected.is_none() {
                    return Err("请先选择设备或结束当前修改".into());
                }
                self.draft = true;
            }
            "quality.cancel" => {
                Self::only(frame, &[])?;
                self.draft = false;
            }
            "quality.apply" => {
                Self::only(frame, &["draft"])?;
                if !self.draft {
                    return Err("请重新打开画质设置".into());
                }
                let index = self.selected.ok_or("请先选择设备")?;
                let next = model::apply(&self.devices[index].settings, &frame["draft"])?;
                // Even an unchanged form must revalidate the file revision.
                let mut root = self.snapshot.as_ref().ok_or("设备库尚未读取")?.root.clone();
                root["devices"][index]["settings"] = next;
                self.persist(root)?;
                self.draft = false;
            }
            // Closing an unstarted connection sheet is local bookkeeping only.
            "session.reset" => {
                Self::only(frame, &[])?;
            }
            _ => return Err("此开发候选尚未提供该功能，操作未执行".into()),
        }
        Ok(())
    }
    fn state(&self) -> Value {
        let rows: Vec<_> = self.devices.iter().enumerate().map(|(i,d)| {
            let name = d.name.split_whitespace().collect::<Vec<_>>().join(" ");
            json!({"id":self.device_id(i),"name":if name.eq_ignore_ascii_case(&d.address) { format!("已保存的设备 {}",i+1) } else {name},
                "address":d.address,"status":"已保存"})
        }).collect();
        let mut state = json!({"platform":"desktop","demo":false,"devices":rows,
            "capabilities":{"deviceLibrary":true,"connect":false,"host":false,"account":true,"files":false,"appearance":true,"update":false,"note":SCOPE_NOTE},
            "nearbyEnabled":false,"localHost":{"available":false},
            "darkSystem":self.dark,"reduceSystem":self.reduced,"appearance":self.appearance,"error":self.error});
        state["account"] = self.account.snapshot();
        if let Some(diagnostics) = &self.diagnostics { state["diagnostics"] = diagnostics.snapshot(); }
        state["account"]["choices"] = model::choices(&model::new_record("账号设备","127.0.0.1").unwrap()["settings"]);
        if let Some(session) = &self.session { if session.is_account() && session.rendered() { state["account"]["connectionPhase"] = "connected".into(); } }
        if let Some(host) = &self.host {
            state["localHost"] = host.snapshot();
            state["capabilities"]["host"] = true.into();
            state["capabilities"]["note"] =
                "此开发候选支持设备库、画质设置与本机访问；连接其他电脑暂不可用。".into();
        }
        if let Some(updater) = &self.updater {
            state["update"] = updater.snapshot();
            state["update"]["canInstall"] = self.install_blocker().is_none().into();
            state["update"]["blockedReason"] = self.install_blocker().unwrap_or("").into();
            state["capabilities"]["update"] = true.into();
        }
        if let Some(files) = &self.files {
            state["files"] = files.snapshot();
            state["capabilities"]["files"] = true.into();
        }
        if let Some(session) = &self.session {
            state["session"] = session.snapshot();
            state["session"]["features"]["files"] = self
                .files
                .as_ref()
                .is_some_and(|f| f.snapshot()["available"] == true)
                .into();
            state["capabilities"]["connect"] = self.runtime_ready().into();
            if self.runtime_ready() {
                state["capabilities"]["note"] =
                    "连接后按主机与查看器的实际能力提供声音、文本与显示控制；硬件性能尚待实机验证。".into();
            }
            if session.rendered() && !session.is_account() {
                if let Some(index) = self.selected {
                    state["devices"][index]["status"] = "已连接".into();
                    state["devices"][index]["tone"] = "ready".into();
                }
            }
        }
        if let Some(index) = self.selected {
            state["selected"] = self.device_id(index).into();
            state["quality"] = model::quality(&self.devices[index].settings);
            if self.draft {
                state["qualityChoices"] = model::choices(&self.devices[index].settings);
            }
        }
        state
    }
}
