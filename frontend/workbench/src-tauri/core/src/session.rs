use crate::viewer::{self, Binding, Viewer};
use farloom_controller::{ConnectConsent, Controller, PairResult, PairingCode, RequestIdentity};
use serde_json::{json, Value};
use std::{path::PathBuf, time::Duration};

#[derive(Clone, Copy, PartialEq)]
enum Intent {
    None,
    Inspect,
    Desktop,
    Pair,
    Existing,
    Launch,
}
pub struct Session {
    controller: Controller,
    viewer_path: PathBuf,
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
}
impl Session {
    pub fn new(config_root: PathBuf, viewer_path: PathBuf) -> Result<Self, String> {
        Ok(Self {
            controller: Controller::new(config_root)?,
            viewer_path,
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
        })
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
        self.controller.snapshot()["busy"] == true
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
    pub fn snapshot(&self) -> Value {
        let apps = self.host["application_catalog"]
            .as_array()
            .map(|apps| apps.iter().map(|a| a["name"].clone()).collect::<Vec<_>>())
            .unwrap_or_default();
        json!({"busy":self.busy(),"failed":self.failed,"rendered":self.rendered,"stopping":self.stopping,
            "confirmResume":self.confirm_resume,"exitRequested":self.exit_requested,"exitScope":if self.exit_app{"app"}else{"viewer"},
            "retryable":self.failed&&self.record.is_some()&&!self.busy(),"deviceSaved":self.saved,
            "softwareDecoder":true,"canChooseSoftware":false,"softwareRetryAvailable":false,
            "title":self.title,"detail":self.detail,"pin":self.pin,"apps":apps,
            "quality":self.quality,"lastExit":self.last_exit,"targetName":self.record.as_ref().and_then(|r|r["name"].as_str()),
            "generation":self.request.as_ref().map(|r|r.generation),
            "features":{"clipboard":false,"files":false,"displays":false,"liveQuality":false,"ime":false,"embedded":false}})
    }
    fn begin(&mut self, record: Value, intent: Intent) -> Result<RequestIdentity, String> {
        if self.busy() {
            return Err("请先结束当前连接操作".into());
        }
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
        self.title = "正在核实设备".into();
        self.detail.clear();
        Ok(self.next_request(true))
    }
    pub fn inspect(&mut self, record: Value, connect: bool) -> Result<(), String> {
        let request = self.begin(
            record.clone(),
            if connect {
                Intent::Desktop
            } else {
                Intent::Inspect
            },
        )?;
        let result = self.controller.inspect(record, request);
        if let Err(error) = &result {
            self.fail(error);
        }
        result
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
    fn launch(&mut self, resume: bool) -> Result<(), String> {
        let (app_id, app_name) = self.selected_app.clone().ok_or("请重新选择应用")?;
        let caps = viewer::capabilities(&self.viewer_path)?;
        let request = self.next_request(resume);
        let consent = if resume {
            ConnectConsent::Resume {
                app_id,
                app_name,
                confirmed_generation: request.consent_generation,
            }
        } else {
            ConnectConsent::Launch { app_id, app_name }
        };
        self.controller.connect(
            self.record.clone().ok_or("设备记录已改变")?,
            request,
            consent,
            caps,
        )?;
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
    pub fn poll(&mut self, still_current: impl Fn(&Value) -> Result<(), String>) -> bool {
        let mut changed = false;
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
                    "failed" => self.fail(state["detail"].as_str().unwrap_or("设备认证失败")),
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
                            if let Err(error) = still_current(self.record.as_ref().unwrap()) {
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
                            if let Err(error) = still_current(self.record.as_ref().unwrap()) {
                                self.controller.cancel();
                                self.fail(&error);
                                return true;
                            }
                            self.quality = state["requested"].clone();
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
                                    match Viewer::start(&self.viewer_path, binding, move |pipe| {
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
        if let Some(viewer) = &mut self.viewer {
            for event in viewer.poll() {
                changed = true;
                match event["event"].as_str().unwrap_or("") {
                    "streaming" | "resumed" => {
                        self.rendered = true;
                        self.title = "已连接远程桌面".into();
                        self.detail = "当前使用软件解码。".into();
                    }
                    "close_requested" => {
                        self.exit_requested = true;
                        self.exit_app = false;
                    }
                    "stopping" => {
                        self.controller.cancel();
                        self.stopping = true;
                        self.title = "正在结束本地操作".into();
                    }
                    "failed" => {
                        self.controller.cancel();
                        self.failed = true;
                        self.detail = "远程连接或媒体已中断。".into();
                    }
                    _ => {}
                }
            }
            if let Some(error) = viewer.failure() {
                self.controller.cancel();
                if !self.failed || self.detail != error {
                    self.failed = true;
                    self.detail = error.into();
                    changed = true;
                }
            }
            if !viewer.active() {
                self.controller.cancel();
                self.last_exit = viewer.exit().cloned().unwrap_or(Value::Null);
                self.viewer = None;
                self.rendered = false;
                self.stopping = false;
                self.exit_requested = false;
                self.pin.clear();
                self.intent = Intent::None;
                self.title = if self.failed {
                    "远程连接已结束"
                } else {
                    "已断开本地连接"
                }
                .into();
                changed = true;
            }
        }
        changed
    }
    pub fn shutdown(&mut self) -> Result<(), String> {
        if self.viewer.as_ref().is_some_and(Viewer::active) {
            return Err("查看器仍在退出，尚未回收".into());
        }
        self.controller.shutdown(Duration::from_secs(3))
    }
}
