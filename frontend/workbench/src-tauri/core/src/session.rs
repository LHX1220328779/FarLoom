use crate::viewer::{self, Binding, Viewer};
use farloom_controller::{ConnectConsent, Controller, PairResult, PairingCode, RequestIdentity};
use serde_json::{json, Value};
use std::{num::NonZeroU32, path::PathBuf, time::{Duration, Instant}};
#[path = "session_controls.rs"]
mod controls;
#[path = "transport_feedback.rs"]
mod transport_feedback;
#[path = "auto_bitrate.rs"]
mod auto_bitrate;

#[derive(Clone, Copy, PartialEq)]
enum Intent {
    None,
    Inspect,
    Desktop,
    Pair,
    Existing,
    Launch,
}
// A dropped media stream can only resume the desktop already selected by this
// grant. Waiting for the old process, authorization and a new first frame are
// part of the same operation. A brief successful stream keeps this budget.
// No pairing code or media key is retained.
struct Recovery {
    started: Instant,
    confirm_after: Instant,
    attempt: usize,
    waiting: bool,
    streaming_since: Option<Instant>,
}
const BACKOFF_MS: [u64; 4] = [0, 500, 1500, 3000];
const RECOVERY_LIMIT: Duration = Duration::from_secs(12);

// common-c reports socket loss as -1 or the socket errno, and missing
// video as -100/-101. Other positive values can be host termination reasons.
fn media_interrupted(event: &Value) -> bool {
    let transport_error = |code: &Value| matches!(
        code.as_i64().and_then(|v| i32::try_from(v).ok()),
        Some(-1 | libc::ENETDOWN | libc::ENETUNREACH | libc::ENETRESET
            | libc::ECONNABORTED | libc::ECONNRESET | libc::ETIMEDOUT | libc::EHOSTUNREACH
            | libc::EPIPE | libc::ENOTCONN | libc::ECONNREFUSED)
    );
    match event["reason"].as_str() {
        Some("Video progress timed out") => true,
        Some("Media connection terminated") => transport_error(&event["termination_code"])
            || matches!(event["termination_code"].as_i64(), Some(-100 | -101)),
        // Pinned common-C stages: resolution, RTSP, control init/start,
        // input start. Decoder, renderer and audio failures stay explicit.
        // begin_recovery also requires an existing authorized desktop.
        Some("Media connection failed") => matches!(event["connection_stage"].as_i64(), Some(2 | 4 | 5 | 8 | 11))
            && transport_error(&event["connection_error"]),
        _ => false,
    }
}

pub struct Session {
    account: Option<farloom_controller::AccountGrant>,
    controller: Controller,
    viewer_path: PathBuf,
    x11_parent: Option<NonZeroU32>,
    viewer: Option<Viewer>,
    record: Option<Value>,
    request: Option<RequestIdentity>,
    generation: u64,
    consent: u64,
    intent: Intent,
    host: Value,
    selected_app: Option<(i32, String)>,
    pending_pair: Option<(Value, PairResult)>,
    title: String,
    detail: String,
    pin: String,
    failed: bool,
    rendered: bool,
    stopping: bool,
    confirm_resume: bool,
    exit_requested: bool,
    exit_app: bool,
    saved: bool,
    quality: Value,
    last_exit: Value,
    diagnostic_media: Value,
    controls: controls::Controls,
    automatic: auto_bitrate::Automatic,
    software_override: bool,
    recovery: Option<Recovery>,
}
impl Session {
    pub fn new(config_root: PathBuf, viewer_path: PathBuf) -> Result<Self, String> {
        Ok(Self {
            account: None,
            controller: Controller::new(config_root)?,
            viewer_path,
            x11_parent: None,
            viewer: None,
            record: None,
            request: None,
            generation: 0,
            consent: 0,
            intent: Intent::None,
            host: Value::Null,
            selected_app: None,
            pending_pair: None,
            title: String::new(),
            detail: String::new(),
            pin: String::new(),
            failed: false,
            rendered: false,
            stopping: false,
            confirm_resume: false,
            exit_requested: false,
            exit_app: false,
            saved: false,
            quality: Value::Null,
            last_exit: Value::Null,
            diagnostic_media: Value::Null,
            controls: controls::Controls::new(),
            automatic: auto_bitrate::Automatic::new(),
            software_override: false,
            recovery: None,
        })
    }
    pub fn set_x11_parent(&mut self, parent: NonZeroU32) {
        self.x11_parent = Some(parent);
    }
    fn next_request(&mut self, new_consent: bool) -> RequestIdentity {
        self.generation += 1;
        if new_consent {
            self.consent += 1;
        }
        let request = RequestIdentity {
            request_id: format!("fl-noqt-{}-{}", std::process::id(), self.generation),
            generation: self.generation,
            consent_generation: self.consent,
        };
        self.request = Some(request.clone());
        request
    }
    pub fn busy(&self) -> bool {
        self.recovery.is_some()
            || self.controller.snapshot()["busy"] == true
            || self.viewer.as_ref().is_some_and(Viewer::active)
            || self.confirm_resume
            || self.exit_requested
            || self.intent != Intent::None
    }
    pub fn file_channel(&self) -> Result<farloom_controller::FileChannel, String> {
        if !self.rendered || self.stopping || self.failed {
            return Err("当前远程画面未连接".into());
        }
        self.controller
            .file_channel(self.request.as_ref().ok_or("当前会话已失效")?)
    }
    pub fn rendered(&self) -> bool {
        self.rendered
    }
    pub fn record(&self) -> Option<&Value> {
        self.record.as_ref()
    }
    pub(crate) fn diagnostic_snapshot(&self) -> Value {
        let phase = if self.failed {"failed"} else if self.recovery.is_some() && !self.rendered {"recovering"} else if self.stopping {"stopping"}
            else if self.rendered {"streaming"} else if self.busy() {"connecting"} else {"idle"};
        json!({"session_id":self.request.as_ref().filter(|_| self.record.is_some()).map(|r| &r.request_id),"phase":phase,
            "failed":self.failed,"rendered":self.rendered,
            "error_code":if self.failed {crate::diagnostics::error_code(&self.detail)} else {""},
            "media":self.diagnostic_media,"input":{"text_mode":self.controls.text_input,
                "sent_count":Value::Null,"host_received_count":Value::Null,"system_injected_count":Value::Null}})
    }
    pub fn snapshot(&self) -> Value {
        let apps = self.host["application_catalog"]
            .as_array()
            .map(|apps| apps.iter().map(|a| a["name"].clone()).collect::<Vec<_>>())
            .unwrap_or_default();
        json!({"busy":self.busy(),"failed":self.failed,"rendered":self.rendered,"stopping":self.stopping,
            "confirmResume":self.confirm_resume,"exitRequested":self.exit_requested,"exitScope":if self.exit_app{"app"}else{"viewer"},
            "retryable":self.failed&&self.record.is_some()&&!self.busy()&&!self.is_account(),"deviceSaved":self.saved,
            "softwareDecoder":self.controls.software,"canChooseSoftware":false,
            "softwareRetryAvailable":!self.is_account() && self.failed && !self.busy() && !self.software_override && ["解码","查看器","媒体"].iter().any(|s|self.detail.contains(s)),
            "title":self.title,"detail":self.detail,"pin":self.pin,"apps":apps,
            "quality":self.quality,"lastExit":self.last_exit,"targetName":self.record.as_ref().and_then(|r|r["name"].as_str()),
            "generation":self.request.as_ref().map(|r|r.generation),
            "features":self.controls.features(), "tuning":self.controls.tuning(),
            "transport":self.controls.transport(),
            "autoBitrate":self.automatic.snapshot(),
            "recovering":self.recovery.is_some() && !self.rendered,
            "recoveryAttempts":self.recovery.as_ref().map_or(0, |r| r.attempt),
            "displays":self.controls.displays(), "clipboard":self.controls.clipboard(),
            "textInput":self.controls.text_input, "embedded":self.x11_parent.is_some()})
    }
    fn begin(&mut self, record: Value, intent: Intent) -> Result<RequestIdentity, String> {
        if self.busy() {
            return Err("请先结束当前连接操作".into());
        }
        self.account = None;
        self.record = Some(record);
        self.intent = intent;
        self.host = Value::Null;
        self.selected_app = None;
        self.failed = false;
        self.rendered = false;
        self.stopping = false;
        self.saved = false;
        self.confirm_resume = false;
        self.exit_requested = false;
        self.exit_app = false;
        self.pin.clear();
        self.pending_pair = None;
        self.quality = Value::Null;
        self.last_exit = Value::Null;
        self.diagnostic_media = Value::Null;
        self.controls.reset();
        self.automatic.reset();
        self.recovery = None;
        self.title = "正在核实设备".into();
        self.detail.clear();
        Ok(self.next_request(true))
    }
    pub fn inspect(&mut self, record: Value, connect: bool) -> Result<(), String> {
        self.software_override = false;
        let request = self.begin(
            record.clone(),
            if connect {
                Intent::Desktop
            } else {
                Intent::Inspect
            },
        )?;
        if connect {
            if let Err(error) = Self::validate_resolution(&record) {
                self.fail(&error);
                return Err(error);
            }
        }
        let result = self.controller.inspect(record, request);
        if let Err(error) = &result {
            self.fail(error);
        }
        result
    }
    pub fn inspect_account(&mut self, record: Value, grant: farloom_controller::AccountGrant) -> Result<(), String> {
        let request = self.begin(record.clone(), Intent::Desktop)?;
        if let Err(error) = Self::validate_resolution(&record) {
            self.fail(&error);
            return Err(error);
        }
        self.account = Some(grant.clone());
        self.software_override = false;
        let result = self.controller.inspect_account(record, request, grant);
        if let Err(error) = &result { self.fail(error); }
        result
    }
    pub fn is_account(&self) -> bool { self.account.is_some() }
    pub fn account_current(&self) -> bool { self.account.as_ref().is_some_and(|g|g.current()) }
    pub fn retry_software(&mut self, record: Value) -> Result<(), String> {
        if self.snapshot()["softwareRetryAvailable"] != true { return Err("当前错误不支持软件解码重试".into()); }
        self.inspect(record, true)?;
        self.software_override = true;
        Ok(())
    }
    pub fn pair(&mut self, record: Value, existing: bool) -> Result<(), String> {
        let request = self.begin(
            record.clone(),
            if existing {
                Intent::Existing
            } else {
                Intent::Pair
            },
        )?;
        let result = if existing {
            self.controller.inspect(record, request)
        } else {
            let mut bytes = [0u8; 4];
            loop {
                let count = unsafe { libc::getrandom(bytes.as_mut_ptr().cast(), bytes.len(), 0) };
                if count != 4 {
                    self.fail("无法生成配对码");
                    return Err("无法生成配对码".into());
                }
                let number = u32::from_ne_bytes(bytes);
                if number < u32::MAX - u32::MAX % 10000 {
                    self.pin = format!("{:04}", number % 10000);
                    break;
                }
            }
            let pin = PairingCode::new(&self.pin)?;
            self.title = "等待被控电脑批准".into();
            self.controller.pair(record, request, pin)
        };
        if let Err(error) = &result {
            self.fail(error);
        }
        result
    }
    pub fn launch_index(&mut self, index: usize) -> Result<(), String> {
        if self.busy() {
            return Err("当前会话仍在处理中".into());
        }
        let app = self.host["application_catalog"]
            .as_array()
            .and_then(|a| a.get(index))
            .ok_or("应用目录已改变")?
            .clone();
        self.consent += 1;
        let result = self.choose_app(&app);
        if let Err(error) = &result {
            self.fail(error);
        }
        result
    }
    fn choose_app(&mut self, app: &Value) -> Result<(), String> {
        let id = app["id"]
            .as_i64()
            .filter(|id| *id != 0 && i32::try_from(*id).is_ok())
            .ok_or("应用身份无效")? as i32;
        let name = app["name"].as_str().ok_or("应用名称无效")?.to_string();
        let current = self.host["current_app_id"]
            .as_i64()
            .ok_or("主机会话状态无效")?;
        self.selected_app = Some((id, name));
        if current != 0 {
            if current != id as i64 {
                return Err("主机正在运行其他应用，未接管或结束它".into());
            }
            self.intent = Intent::None;
            self.confirm_resume = true;
            self.title = "主机正在使用".into();
            self.detail = "是否继续同一桌面会话？远端应用将保留。".into();
            return Ok(());
        }
        self.launch(false)
    }
    fn validate_resolution(record: &Value) -> Result<(), String> {
        farloom_controller::validate_video_resolution(
            record["settings"]["width"].as_u64().and_then(|v|u32::try_from(v).ok()).unwrap_or(0),
            record["settings"]["height"].as_u64().and_then(|v|u32::try_from(v).ok()).unwrap_or(0))
    }
    fn launch(&mut self, resume: bool) -> Result<(), String> {
        let (app_id, app_name) = self.selected_app.clone().ok_or("请重新选择应用")?;
        let mut record = self.record.clone().ok_or("设备记录已改变")?;
        Self::validate_resolution(&record)?;
        let caps = viewer::capabilities(&self.viewer_path)?;
        self.controls.viewer_caps = caps.clone();
        // A user confirmation advances consent. An automatic resume keeps
        // the original consent and uses a new operation ID and fresh media keys.
        let request = self.next_request(resume && self.recovery.is_none());
        let consent = if resume {
            ConnectConsent::Resume {
                app_id,
                app_name,
                confirmed_generation: request.consent_generation,
            }
        } else {
            ConnectConsent::Launch { app_id, app_name }
        };
        if self.software_override { record["settings"]["decoder"] = "software".into(); }
        if let Some(grant) = &self.account {
            self.controller.connect_account(record, request, consent, caps, grant.clone())?;
        } else {
            self.controller.connect(record, request, consent, caps)?;
        }
        self.intent = Intent::Launch;
        self.confirm_resume = false;
        self.title = "正在请求远程桌面".into();
        Ok(())
    }
    pub fn resume(&mut self, value: bool) -> Result<(), String> {
        if !self.confirm_resume {
            return Err("恢复确认已过期".into());
        }
        if !value {
            return self.cancel();
        }
        let result = self.launch(true);
        if let Err(error) = &result {
            self.fail(error);
        }
        result
    }
    pub fn cancel(&mut self) -> Result<(), String> {
        self.recovery = None;
        self.controls.cancel();
        self.automatic.cancel();
        if let Some(grant) = &self.account { grant.revoke(); }
        self.controller.cancel();
        self.confirm_resume = false;
        self.pin.clear();
        self.intent = Intent::None;
        self.pending_pair = None;
        self.exit_requested = false;
        let result = if let Some(viewer) = &mut self.viewer {
            viewer.control(
                if self.rendered {
                    "disconnect"
                } else {
                    "cancel"
                },
                None,
            )
        } else {
            Ok(())
        };
        self.stopping = self.busy();
        self.title = if self.stopping {
            "正在结束本地操作"
        } else {
            "连接已取消"
        }
        .into();
        self.detail = "远端应用保持原样。".into();
        result
    }
    pub fn request_exit(&mut self, app: bool) -> Result<(), String> {
        if !self.busy() {
            return Ok(());
        }
        self.exit_requested = true;
        self.exit_app = app;
        if let Some(viewer) = &mut self.viewer {
            viewer.control("set_input_inhibited", Some(true))?;
        }
        Ok(())
    }
    pub fn answer_exit(&mut self, value: bool) -> Result<bool, String> {
        if !self.exit_requested {
            return Err("断开确认已过期".into());
        }
        let app = self.exit_app;
        self.exit_requested = false;
        if value {
            self.cancel()?;
        } else if let Some(viewer) = &mut self.viewer {
            viewer.control("set_input_inhibited", Some(false))?;
            viewer.control("focus", None)?;
        }
        Ok(value && app)
    }
    pub fn show(&mut self) -> Result<(), String> {
        if !self.rendered || self.stopping {
            return Err("远程窗口尚未准备好".into());
        }
        self.viewer
            .as_mut()
            .ok_or("远程窗口已关闭")?
            .control("focus", None)
    }
    pub fn reset(&mut self) -> Result<(), String> {
        if self.busy() {
            return Err("请先结束当前连接".into());
        }
        self.controller.cancel();
        self.account = None;
        self.record = None;
        self.host = Value::Null;
        self.selected_app = None;
        self.title.clear();
        self.detail.clear();
        self.pin.clear();
        self.failed = false;
        self.saved = false;
        self.exit_requested = false;
        Ok(())
    }
    fn fail(&mut self, error: &str) {
        self.recovery = None;
        self.title = "未完成连接".into();
        self.detail = error.into();
        self.failed = true;
        self.intent = Intent::None;
        self.confirm_resume = false;
        self.pin.clear();
    }
    pub fn external_error(&mut self, error: &str) {
        self.fail(error);
    }
    pub fn take_pair_result(&mut self) -> Option<(Value, PairResult)> {
        self.pending_pair.take()
    }
    pub fn saved(&mut self) {
        self.saved = true;
        self.title = "设备已保存".into();
        self.detail = "可以从设备库发起连接。".into();
    }
    fn begin_recovery(&mut self) {
        if self.exit_requested || self.stopping || !self.account_current() {
            return;
        }
        let now = Instant::now();
        if let Some(recovery) = self.recovery.as_mut() {
            // A resumed transport can drop before its first presented frame.
            // Keep the original time/attempt bound and recheck the same grant.
            if recovery.attempt >= BACKOFF_MS.len() { return; }
            recovery.confirm_after = now;
            recovery.waiting = true;
            recovery.streaming_since = None;
        } else {
            if !self.rendered { return; }
            self.recovery = Some(Recovery {
                started: now, confirm_after: now, attempt: 0, waiting: true, streaming_since: None,
            });
        }
        self.account.as_ref().unwrap().request_refresh();
        self.rendered = false;
        self.controls.cancel();
        self.automatic.cancel();
        self.title = "正在恢复远程桌面".into();
        self.detail = "正在重新确认原连接授权。".into();
    }

    fn poll_recovery(&mut self) -> bool {
        let Some(recovery) = self.recovery.as_ref() else { return false };
        if self.rendered && self.viewer.as_ref().is_some_and(Viewer::active) {
            // A single submitted frame does not reset a flapping connection's
            // budget. Keep the original bound until it stays connected for
            // one recovery window. Healthy video is never stopped by this timer.
            if recovery.streaming_since.is_some_and(|at| at.elapsed() >= RECOVERY_LIMIT) {
                self.recovery = None;
                return true;
            }
            return false;
        }
        if !self.account_current() || recovery.started.elapsed() >= RECOVERY_LIMIT {
            let _ = self.cancel();
            self.fail("原授权已失效或恢复超时，请重新连接。");
            return true;
        }
        if !recovery.waiting || self.viewer.is_some() || self.exit_requested
            || self.controller.snapshot()["busy"] == true
            || recovery.confirm_after.elapsed() < Duration::from_millis(BACKOFF_MS[recovery.attempt])
            || !self.account.as_ref().unwrap().confirmed_since(recovery.confirm_after)
        {
            return false;
        }
        let recovery = self.recovery.as_mut().unwrap();
        recovery.attempt += 1;
        recovery.waiting = false;
        self.controls.reset();
        self.automatic.reset();
        self.diagnostic_media = Value::Null;
        // connect_account verifies the pinned host, original app ID and name,
        // and that this desktop is still running before issuing /resume.
        if let Err(error) = self.launch(true) { self.fail(&error); }
        true
    }

    pub fn poll(&mut self, still_current: impl Fn(&Value) -> Result<(), String>) -> bool {
        let mut changed = false;
        if self.is_account() && !self.account_current() && self.busy() && !self.stopping {
            let _ = self.cancel();
            self.fail("账号连接授权已失效，本地连接已结束");
            changed = true;
        }
        if self.controller.poll() {
            changed = true;
            let state = self.controller.snapshot();
            let matches = self.request.as_ref().is_some_and(|r| {
                state["request_id"] == r.request_id
                    && state["generation"] == r.generation
                    && state["consent_generation"] == r.consent_generation
            });
            if matches {
                if state["busy"] == true {
                    self.detail = state["detail"].as_str().unwrap_or("").into();
                }
                match state["phase"].as_str().unwrap_or("") {
                    "failed" => {
                        if let Some(recovery) = self.recovery.as_mut().filter(|r|
                            state["unreachable"] == true && r.attempt < BACKOFF_MS.len()) {
                            self.intent = Intent::None;
                            recovery.confirm_after = Instant::now();
                            recovery.waiting = true;
                            self.account.as_ref().unwrap().request_refresh();
                            self.detail = "等待原设备恢复连接。".into();
                        } else {
                            self.fail(state["detail"].as_str().unwrap_or("设备认证失败"));
                        }
                    }
                    "cancelled" => {
                        self.intent = Intent::None;
                        self.pin.clear();
                        if self.viewer.is_none() {
                            self.stopping = false;
                        }
                    }
                    "inspected" => {
                        self.host = state["host"].clone();
                        let intent = self.intent;
                        self.intent = Intent::None;
                        self.title = "主机可连接".into();
                        self.detail = "已核实保存的身份与授权。".into();
                        if intent == Intent::Desktop {
                            let current = if self.is_account() { if self.account_current() { Ok(()) } else { Err("连接授权已失效".into()) } } else { still_current(self.record.as_ref().unwrap()) };
                            if let Err(error) = current {
                                self.fail(&error);
                                return true;
                            }
                            let choices = self.host["application_catalog"]
                                .as_array()
                                .map(|apps| {
                                    apps.iter()
                                        .filter(|a| {
                                            a["name"].as_str().is_some_and(|n| {
                                                n.eq_ignore_ascii_case("Desktop") || n == "桌面"
                                            })
                                        })
                                        .cloned()
                                        .collect::<Vec<_>>()
                                })
                                .unwrap_or_default();
                            let result = if choices.len() == 1 {
                                self.choose_app(&choices[0])
                            } else {
                                Err("未找到唯一桌面应用，请从应用目录选择".into())
                            };
                            if let Err(error) = result {
                                self.fail(&error);
                            }
                        } else if intent == Intent::Existing {
                            if let (Some(record), Some(request), Some(uuid)) = (
                                self.record.clone(),
                                self.request.clone(),
                                self.host["host_uuid"].as_str(),
                            ) {
                                self.pending_pair = Some((
                                    record.clone(),
                                    PairResult {
                                        request,
                                        address: record["address"].as_str().unwrap().into(),
                                        host_uuid: uuid.into(),
                                    },
                                ));
                            }
                        }
                    }
                    "paired" => {
                        self.intent = Intent::None;
                        self.pin.clear();
                        self.host = state["host"].clone();
                        if let (Some(record), Some(result)) =
                            (self.record.clone(), self.controller.take_pair_result())
                        {
                            if self.request.as_ref() == Some(&result.request)
                                && record["address"] == result.address
                            {
                                self.pending_pair = Some((record, result));
                            } else {
                                self.fail("配对结果不属于当前设备，未保存");
                            }
                        }
                    }
                    "launch_ready" => {
                        if self.intent == Intent::Launch {
                            let current = if self.is_account() { if self.account_current() { Ok(()) } else { Err("连接授权已失效".into()) } } else { still_current(self.record.as_ref().unwrap()) };
                            if let Err(error) = current {
                                self.controller.cancel();
                                self.fail(&error);
                                return true;
                            }
                            self.quality = state["requested"].clone();
                            self.automatic.configure(&self.quality);
                            if let Some(bootstrap) = self.controller.take_bootstrap() {
                                let b = bootstrap.binding();
                                if self.request.as_ref() != Some(&b.request) {
                                    self.fail("启动结果已过期");
                                } else {
                                    let binding = Binding {
                                        request_id: b.request.request_id.clone(),
                                        generation: b.request.generation,
                                        consent_generation: b.request.consent_generation,
                                        host_uuid: b.host_uuid.clone(),
                                        app_id: b.app_id,
                                        width: b.width,
                                        height: b.height,
                                        codec: b.codec.clone(),
                                        resume: b.command == "resume",
                                    };
                                    match Viewer::start(&self.viewer_path, binding, self.x11_parent, move |pipe| {
                                        bootstrap.write_to(pipe)
                                    }) {
                                        Ok(viewer) => {
                                            self.viewer = Some(viewer);
                                            self.intent = Intent::None;
                                            self.title = "等待远程画面".into();
                                        }
                                        Err(error) => self.fail(&error),
                                    }
                                }
                            } else {
                                self.fail("认证启动结果已取消或失效");
                            }
                        }
                    }
                    _ => {}
                }
            }
        }
        if let Some(mut viewer) = self.viewer.take() {
            for event in viewer.poll() {
                changed = true;
                match event["event"].as_str().unwrap_or("") {
                    "statistics" => {
                        let mut sample = json!({});
                        for key in ["sample_sequence","sample_duration_ms","render_fps","decoded_fps",
                            "submitted_decode_units","rendered_frames","mailbox_dropped_frames",
                            "network_drop_pct","physical_scanout_fps","unique_content_fps",
                            "last_decoded_age_ms","paint_calls","texture_redraws","display_refresh_hz"] {
                            if event[key].is_number() || event[key].is_null() { sample[key] = event[key].clone(); }
                        }
                        for key in ["vsync_requested","vsync_request_accepted"] {
                            if event[key].is_boolean() { sample[key] = event[key].clone(); }
                        }
                        self.diagnostic_media = sample;
                    }
                    "streaming" | "resumed" => {
                        if self.stopping || self.is_account() && !self.account_current() { continue; }
                        let resumed = self.recovery.is_some();
                        self.rendered = true;
                        // SDL submission makes the window usable, but a brief
                        // resumed stream keeps the original retry budget.
                        if let Some(recovery) = self.recovery.as_mut() {
                            recovery.streaming_since = Some(Instant::now());
                        }
                        self.title = if resumed { "远程画面已恢复，请点击窗口继续操作" } else { "已连接远程桌面" }.into();
                        self.controls.software = event["negotiated"]["hardware_decoder"] != true;
                        self.detail = if self.controls.software { "当前使用软件解码。" } else { "当前使用硬件解码并下载呈现。" }.into();
                        self.controls.sample = event["negotiated"].clone();
                    }
                    "close_requested" => {
                        self.exit_requested = true;
                        self.exit_app = false;
                    }
                    "stopping" => {
                        self.controller.cancel();
                        if media_interrupted(&event) {
                            self.begin_recovery();
                        }
                        self.stopping = true;
                        if self.recovery.is_none() { self.title = "正在结束本地操作".into(); }
                    }
                    "failed" => {
                        self.controller.cancel();
                        let reason=event["reason"].as_str().filter(|s| s.len() < 512).unwrap_or("远程连接或媒体已中断。");
                        if self.recovery.as_ref().is_some_and(|r| r.waiting) && media_interrupted(&event)
                            && event["held"] == 0 && event["resources_released"] == true {
                            continue;
                        }
                        self.recovery = None;
                        if self.failed { continue; }
                        self.failed = true;
                        self.detail = match reason {
                            "Video progress timed out" => "远程画面更新超时，请检查网络或被控电脑后重新连接。",
                            "Media connection terminated" => "远程媒体连接已中断，请检查网络并重新连接。",
                            "Media connection failed" => "远程媒体连接未建立，请检查被控电脑后重试。",
                            "Decoded frame does not match the requested format or dimensions" => "解码画面与请求的格式或尺寸不符，可尝试软件解码重连。",
                            "Viewer initialization or control transport failed" => "查看器初始化或控制通道失败，请重新连接或尝试软件解码。",
                            "Video presentation failed" => "查看器画面呈现失败，请重新连接。",
                            _ => reason,
                        }.into();
                    }
                    "disconnected" | "cancelled" => { self.recovery = None; }
                    _ => {}
                }
                self.controls.event(&event);
            }
            if let Some(error) = viewer.failure() {
                self.controller.cancel();
                self.recovery = None;
                if !self.failed || self.detail != error {
                    self.failed = true;
                    self.detail = error.into();
                    changed = true;
                }
            }
            if !viewer.active() {
                self.controller.cancel();
                self.last_exit = viewer.exit().cloned().unwrap_or(Value::Null);
                if self.last_exit["clean"] != true || self.last_exit["code"] != 3 {
                    self.recovery = None;
                }
                self.rendered = false;
                self.stopping = false;
                self.exit_requested = false;
                self.pin.clear();
                self.intent = Intent::None;
                self.controls.cancel();
                self.automatic.cancel();
                self.title = if self.recovery.is_some() {
                    "正在恢复远程桌面"
                } else if self.failed {
                    "远程连接已结束"
                } else {
                    "已断开本地连接"
                }
                .into();
                changed = true;
            } else {
                self.viewer = Some(viewer);
            }
        }
        changed |= self.poll_recovery();
        changed |= self.poll_controls();
        changed |= self.controls.poll_transport();
        changed |= self.poll_auto_bitrate();
        changed
    }
    pub fn shutdown(&mut self) -> Result<(), String> {
        if self.viewer.as_ref().is_some_and(Viewer::active) {
            return Err("查看器仍在退出，尚未回收".into());
        }
        self.controller.shutdown(Duration::from_secs(3))
    }
}
