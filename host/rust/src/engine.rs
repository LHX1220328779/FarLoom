use crate::{
    api::{Api, Reply},
    authorization::{self, Client, Pairing},
    ensure, network,
    process::{self, OwnedChild},
    profile::{Identity, Profile},
    tls, Action, Result, Shared,
};
use serde_json::{json, Value};
use std::fs::{self, File};
use std::io::Read;
use std::net::{Ipv4Addr, TcpListener};
use std::os::unix::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::sync::atomic::Ordering;
use std::time::{Duration, Instant};

pub(crate) struct Engine {
    profile_path: PathBuf,
    runtime: PathBuf,
    profile: Option<Profile>,
    child: Option<OwnedChild>,
    api: Option<Api>,
    requests: Vec<Pairing>,
    clients: Vec<Client>,
    selected_epoch: u64,
    failed: bool,
    last_pair_poll: Instant,
}
impl Engine {
    pub fn new(profile_path: PathBuf, runtime: PathBuf) -> Self {
        Self {
            profile_path,
            runtime,
            profile: None,
            child: None,
            api: None,
            requests: Vec::new(),
            clients: Vec::new(),
            selected_epoch: 0,
            failed: false,
            last_pair_poll: Instant::now(),
        }
    }
    pub fn active(&self) -> bool {
        self.profile.is_some() || self.child.is_some()
    }
    fn cancel(shared: &Shared) -> Result<()> {
        ensure(!shared.cancel.load(Ordering::Acquire), "操作已取消")
    }
    fn check_page(&self, shared: &Shared, epoch: u64, page: &str) -> Result<()> {
        Self::cancel(shared)?;
        let state = shared.view();
        ensure(
            state.epoch == epoch && state.page == page && state.phase == "running",
            "页面或本机服务已改变，未提交过期授权",
        )
    }
    pub fn start(&mut self, shared: &Shared, network: &str) -> Result<()> {
        ensure(!self.active(), "本轮资源尚未释放")?;
        self.failed = false;
        Self::cancel(shared)?;
        ensure(
            unsafe { libc::geteuid() } != 0
                && std::env::var("DISPLAY").is_ok_and(|s| !s.is_empty())
                && std::env::var("XDG_SESSION_TYPE").unwrap_or_else(|_| "x11".into()) == "x11",
            "请在普通用户已登录的 X11 桌面打开本机被控",
        )?;
        validate_runtime(&self.runtime)?;
        self.profile = Some(Profile::open(&self.profile_path)?);
        let selected = if network.is_empty() {
            self.profile.as_ref().unwrap().preferred_network()?
        } else {
            network.into()
        };
        ensure(
            matches!(selected.as_str(), "lan" | "tailnet"),
            "未知网络类型",
        )?;
        shared.edit(|s| {
            s.network = selected.clone();
            s.detail = "正在核对本机屏幕与网络…".into();
        });
        let outputs = network::outputs(&process::display_query(&shared.cancel)?)?;
        Self::cancel(shared)?;
        let address = network::select(&selected)?;
        let (output, identity, mut certificate) =
            self.profile.as_mut().unwrap().prepare(&outputs)?;
        // Existing identity is verified on a loopback-only host before exposing a media listener.
        self.launch(Ipv4Addr::LOCALHOST, &output, shared)?;
        self.probe(
            Ipv4Addr::LOCALHOST,
            &identity,
            &mut certificate,
            shared,
            true,
        )?;
        self.api = None;
        self.child.as_mut().unwrap().request_stop()?;
        let deadline = Instant::now() + Duration::from_secs(8);
        loop {
            if let Some(exit) = self.child.as_mut().unwrap().poll()? {
                self.child = None;
                shared.edit(|s| {
                    s.pid = None;
                    s.last_exit = exit.clone();
                });
                ensure(
                    exit["success"] == true && exit["forced"] == false,
                    "回环初始化组件未正常退出，未开放网络服务",
                )?;
                break;
            }
            Self::cancel(shared)?;
            ensure(
                Instant::now() < deadline,
                "初始化组件仍在退出，未启动第二个主机",
            )?;
            std::thread::sleep(Duration::from_millis(25));
        }
        Self::cancel(shared)?;
        ensure(
            network::is_local(address)?,
            "所选网络地址已失效，未回退其他网络",
        )?;
        self.launch(address, &output, shared)?;
        self.probe(address, &identity, &mut certificate, shared, false)?;
        Self::cancel(shared)?;
        if !network.is_empty() {
            self.profile.as_mut().unwrap().save_network(&selected)?;
        }
        let account_identity = (|| -> Result<Value> {
            let profile = self.profile.as_ref().ok_or("本机配置未准备")?;
            let state = profile.state()?.ok_or("本机身份缺失")?;
            let uuid = state["root"]["uniqueid"].as_str().filter(|s|s.len()==36).ok_or("本机账号身份缺失")?;
            let pem = String::from_utf8(profile.certificate()?.ok_or("本机证书缺失")?).map_err(|_| "本机证书编码无效")?;
            Ok(json!({"uuid":uuid,"pem":pem,"address":address.to_string(),"generation":shared.view().generation}))
        })().ok();
        shared.edit(|s| {
            s.account_identity = account_identity;
            s.phase = "running";
            s.busy = false;
            s.address = address.to_string();
            s.detail = format!("本机已准备好 · {address}");
            s.error = false;
        });
        Ok(())
    }
    fn launch(&mut self, address: Ipv4Addr, output: &str, shared: &Shared) -> Result<()> {
        Self::cancel(shared)?;
        ensure(self.child.is_none(), "上一主机进程尚未退出")?;
        let profile = self.profile.as_ref().ok_or("配置尚未准备")?;
        // Detect an existing listener; never adopt it or send a stop command to it.
        let port = TcpListener::bind((address, 47990))
            .map_err(|_| "本机管理端口已被占用，未接管或停止该服务")?;
        drop(port);
        let mut command = Command::new(self.runtime.join("bin/sunshine"));
        command
            .arg(profile.path.join("sunshine/sunshine.conf"))
            .args([
                format!("bind_address={address}"),
                format!("output_name={output}"),
            ])
            .args([
                "address_family=ipv4",
                "origin_web_ui_allowed=pc",
                "upnp=disabled",
                "capture=x11",
                "system_tray=disabled",
                "min_log_level=none",
                "lan_encryption_mode=2",
                "wan_encryption_mode=2",
                "port=47989",
                "file_apps=apps.json",
                "file_state=sunshine_state.json",
                "credentials_file=sunshine_state.json",
                "cert=credentials/cacert.pem",
                "pkey=credentials/cakey.pem",
            ])
            .arg(format!("log_path={}", profile.log_path()?.display()))
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .env("LD_LIBRARY_PATH", self.runtime.join("lib"))
            .env("CONFIGURATION_DIRECTORY", &profile.path)
            .env("SUNSHINE_MIGRATE_CONFIG", "0")
            .env("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/dev/null");
        for key in [
            "LD_PRELOAD",
            "LD_AUDIT",
            "QT_PLUGIN_PATH",
            "QT_QPA_PLATFORM_PLUGIN_PATH",
            "PYTHONPATH",
            "PYTHONHOME",
        ] {
            command.env_remove(key);
        }
        let child = OwnedChild::spawn(&mut command)?;
        shared.edit(|s| s.pid = Some(child.id()));
        self.child = Some(child);
        Ok(())
    }
    fn probe(
        &mut self,
        address: Ipv4Addr,
        identity: &Identity,
        certificate: &mut Option<Vec<u8>>,
        shared: &Shared,
        allow_setup: bool,
    ) -> Result<()> {
        let deadline = Instant::now() + Duration::from_secs(25);
        let mut setup_attempted = false;
        let mut last_error = "本机原生组件准备超时".to_string();
        loop {
            Self::cancel(shared)?;
            if let Some(exit) = self.child.as_mut().unwrap().poll()? {
                self.child = None;
                shared.edit(|s| {
                    s.pid = None;
                    s.last_exit = exit;
                });
                return Err("本机原生组件在准备期间退出".into());
            }
            ensure(Instant::now() < deadline, &last_error)?;
            if let Some(pem) = self.profile.as_ref().unwrap().certificate()? {
                if let Some(expected) = certificate {
                    ensure(
                        tls::der(expected)? == tls::der(&pem)?,
                        "本机证书在启动期间改变，未发送管理凭据",
                    )?;
                } else {
                    *certificate = Some(pem.clone());
                }
                let api = Api::new(address, pem, &identity.username, &identity.password)?;
                match api.probe(&shared.cancel) {
                    Ok(Reply::Json(value)) => {
                        authorization::pairings(&value)?;
                        self.api = Some(api);
                        return Ok(());
                    }
                    Ok(Reply::NeedsSetup) => {
                        ensure(
                            allow_setup
                                && address == Ipv4Addr::LOCALHOST
                                && !setup_attempted
                                && !self.profile.as_ref().unwrap().admin_ready()?,
                            "已有管理身份未通过验证，未覆盖",
                        )?;
                        setup_attempted = true;
                        // Automatic local management bootstrap is distinct from approving any remote client.
                        api.setup(&json!({"currentUsername":"", "currentPassword":"", "newUsername":identity.username,
                            "newPassword":identity.password, "confirmNewPassword":identity.password}), &shared.cancel)?;
                    }
                    Err(error) => {
                        last_error = error;
                    }
                }
            }
            std::thread::sleep(Duration::from_millis(150));
        }
    }
    pub fn stop(&mut self, shared: &Shared) -> Result<()> {
        self.api = None;
        self.requests.clear();
        self.clients.clear();
        shared.edit(|s| {
            s.account_identity = None;
            s.phase = "stopping";
            s.busy = true;
            s.page.clear();
            s.requests.clear();
            s.clients.clear();
            s.approving = false;
        });
        if let Some(child) = &mut self.child {
            child.request_stop()?;
        } else {
            self.release(shared);
        }
        Ok(())
    }
    fn release(&mut self, shared: &Shared) {
        self.api = None;
        self.profile = None;
        self.requests.clear();
        self.clients.clear();
        shared.edit(|s| {
            s.account_identity = None;
            s.owned = false;
            s.pid = None;
            s.busy = false;
            s.approving = false;
            s.page.clear();
            s.requests.clear();
            s.clients.clear();
            s.address.clear();
            s.phase = if self.failed { "failed" } else { "stopped" };
            if !self.failed {
                s.detail = "本机服务已停止".into();
                s.error = false;
            }
        });
    }
    pub fn failure(&mut self, shared: &Shared, error: String) {
        self.failed = true;
        shared.edit(|s| {
            s.detail = error;
            s.error = true;
        });
        if let Err(error) = self.stop(shared) {
            shared.edit(|s| {
                s.detail = error;
                s.error = true;
            });
        }
    }
    pub fn poll(&mut self, shared: &Shared) -> Result<()> {
        if let Some(child) = &mut self.child {
            if let Some(exit) = child.poll()? {
                self.child = None;
                let stopping = shared.view().phase == "stopping";
                if !stopping || exit["forced"] == true || exit["success"] != true {
                    self.failed = true;
                    shared.edit(|s| {
                        s.error = true;
                        s.detail = if !stopping {
                            "本机原生组件意外退出".into()
                        } else if exit["forced"] == true {
                            "组件未在期限内正常退出，已强制结束；声音与输入恢复未确认".into()
                        } else {
                            "组件已退出，但退出结果异常；请核对本机状态".into()
                        };
                    });
                }
                shared.edit(|s| s.last_exit = exit);
                self.release(shared);
            }
        }
        let view = shared.view();
        if view.phase == "running"
            && view.page == "pair"
            && !view.busy
            && self.last_pair_poll.elapsed() >= Duration::from_millis(1500)
        {
            drop(view);
            self.refresh_pairings(shared)?;
        }
        Ok(())
    }

    fn file_action(&self, shared: &Shared, body: &Value, generation: u64) -> Result<()> {
        let current = || -> Result<()> {
            Self::cancel(shared)?;
            let state = shared.view();
            ensure(state.phase == "running" && state.generation == generation, "本机已停止或换代，未提交文件授权")
        };
        let result = (|| -> Result<()> {
            current()?;
            let token = self.token(shared)?;
            let rows = crate::files::sessions(&self.api()?.post("/api/files", &json!({"op":"sessions"}), &token, &shared.cancel)?)?;
            current()?;
            if body["op"] != "sessions" {
                ensure(rows.as_array().unwrap().iter().any(|s| s["generation"] == body["generation"]), "文件会话已结束，请重新读取")?;
                // Sunshine rechecks the concrete stream generation at its grant fence.
                let reply = self.api()?.post("/api/files", body, &token, &shared.cancel)?;
                ensure(reply["ok"] == true, "文件授权未完成，请检查当前会话和所选项目后重试")?;
                current()?;
            }
            shared.edit(|s| {
                s.files = json!({"busy":false,"supported":true,"sessions":rows,"message":if body["op"] == "sessions" {"选择当前会话，再选择允许发送的项目或接收位置。"} else if body["op"] == "revoke" {"已撤销此会话的全部文件授权。"} else {"已授权所选项目，仅对当前会话有效。"}});
            });
            Ok(())
        })();
        if result.is_err() { shared.edit(|s| s.files = json!({"busy":false,"supported":false,"sessions":[],"message":"文件授权未完成，请重新读取当前会话后重试。"})); }
        result
    }

    pub(crate) fn api(&self) -> Result<&Api> {
        self.api
            .as_ref()
            .ok_or_else(|| "本机管理服务尚未就绪".into())
    }
    fn current_clients(&self, shared: &Shared) -> Result<Vec<Client>> {
        let list = self.api()?.get("/api/clients/list", &shared.cancel)?;
        let state = self.profile.as_ref().ok_or("本机配置未准备")?.state()?;
        authorization::clients(&list, state.as_ref())
    }
    fn token(&self, shared: &Shared) -> Result<String> {
        let value = self.api()?.get("/api/csrf-token", &shared.cancel)?;
        value["csrf_token"]
            .as_str()
            .map(str::to_owned)
            .ok_or_else(|| "缺少当前管理授权令牌".into())
    }
    fn refresh_pairings(&mut self, shared: &Shared) -> Result<()> {
        self.last_pair_poll = Instant::now();
        let epoch = shared.view().epoch;
        let rows = authorization::pairings(&self.api()?.get("/api/pin", &shared.cancel)?)?;
        self.check_page(shared, epoch, "pair")?;
        self.selected_epoch = epoch;
        self.requests = rows;
        shared.edit(|s| s.requests = self.requests.iter().map(Pairing::public).collect());
        Ok(())
    }
    pub fn action(&mut self, action: Action, shared: &Shared) -> Result<()> {
        match action {
            Action::Account { identity, certificates, cancel, reply } => {
                let result = self.account_leases(shared, &identity, certificates, &cancel);
                let _ = reply.send(result);
                return Ok(());
            }
            Action::Reject { target, epoch } => {
                self.check_page(shared, epoch, "pair")?;
                let old = self.requests.iter().find(|r|r.id == target).cloned().ok_or("配对请求已过期")?;
                let token = self.token(shared)?;
                let current = authorization::pairings(&self.api()?.get("/api/pin", &shared.cancel)?)?;
                ensure(current.iter().any(|r|r.id == old.id && r.name == old.name && r.leaf == old.leaf), "配对请求已改变，未拒绝其他请求")?;
                self.check_page(shared, epoch, "pair")?;
                let result = self.api()?.reject_pairing(&json!({"pairing_id":target}), &token, &shared.cancel)?;
                ensure(result["status"] == true, "请求已结束，请重新读取配对列表")?;
                self.refresh_pairings(shared)?;
                shared.edit(|s|s.detail="已拒绝本次配对；对方可重新发起申请".into());
            }
            Action::Start(network) => return self.start(shared, &network),
            Action::Wake => return Ok(()),
            Action::Files { body, generation } => return self.file_action(shared, &body, generation),
            Action::Pair(epoch) => {
                self.check_page(shared, epoch, "pair")?;
                self.refresh_pairings(shared)?;
            }
            Action::Clients(epoch) => {
                self.check_page(shared, epoch, "clients")?;
                let clients = self.current_clients(shared)?;
                self.check_page(shared, epoch, "clients")?;
                self.selected_epoch = epoch;
                self.clients = clients;
                shared.edit(|s| s.clients = self.clients.iter().map(Client::public).collect());
            }
            Action::Approve {
                target,
                pin,
                alias,
                epoch,
            } => {
                self.check_page(shared, epoch, "pair")?;
                ensure(self.selected_epoch == epoch, "配对页面已过期")?;
                let old = self
                    .requests
                    .iter()
                    .find(|r| r.id == target)
                    .cloned()
                    .ok_or("所选配对请求已不在当前页面")?;
                let token = self.token(shared)?;
                let current =
                    authorization::pairings(&self.api()?.get("/api/pin", &shared.cancel)?)?;
                ensure(
                    current.iter().any(|r| old.same_request(r)),
                    "配对请求已改变、重名或过期，未批准",
                )?;
                self.check_page(shared, epoch, "pair")?;
                let response=self.api()?.post("/api/pin",&json!({"pairing_id":target,"pin":pin,"name":if alias.is_empty(){old.name}else{alias}}),&token,&shared.cancel)?;
                ensure(
                    response["status"] == true,
                    "主机未确认配对完成；请核对控制端后重试",
                )?;
                shared.edit(|s| {
                    s.detail = "已批准所选设备，请在控制端继续连接".into();
                    s.page.clear();
                    s.requests.clear();
                    s.epoch += 1;
                });
                self.requests.clear();
            }
            Action::Access {
                target,
                expected,
                epoch,
            } => {
                self.check_page(shared, epoch, "clients")?;
                ensure(self.selected_epoch == epoch, "设备列表已过期")?;
                let old = self
                    .clients
                    .iter()
                    .find(|r| r.uuid == target)
                    .cloned()
                    .ok_or("设备不在当前列表")?;
                ensure(
                    old.can_change() && old.enabled == Some(expected),
                    "设备授权或身份已变化，未操作",
                )?;
                let token = self.token(shared)?;
                let current = self.current_clients(shared)?;
                ensure(
                    current.iter().any(|r| old.matches_access(r, expected)),
                    "设备身份、名称或授权已变化，未操作",
                )?;
                self.check_page(shared, epoch, "clients")?;
                let result = self.api()?.post(
                    "/api/clients/update",
                    &json!({"uuid":target,"enabled":!expected}),
                    &token,
                    &shared.cancel,
                )?;
                ensure(result["status"] == true, "主机未确认授权修改")?;
                let after = self.current_clients(shared)?;
                ensure(
                    after.iter().any(|r| old.matches_access(r, !expected)),
                    "无法核实修改后的授权状态；请刷新",
                )?;
                self.clients = after;
                shared.edit(|s| {
                    s.clients = self.clients.iter().map(Client::public).collect();
                    s.detail = if expected {
                        "已暂停所选设备的连接权限".into()
                    } else {
                        "已恢复所选设备的连接权限".into()
                    };
                });
            }
            Action::Revoke { target, epoch } => {
                self.check_page(shared, epoch, "clients")?;
                ensure(self.selected_epoch == epoch, "设备列表已过期")?;
                let old = self
                    .clients
                    .iter()
                    .find(|r| r.uuid == target)
                    .cloned()
                    .ok_or("设备不在当前列表")?;
                ensure(
                    old.leaf.is_some(),
                    "旧格式设备缺少精确证书绑定，撤销尚不支持",
                )?;
                let token = self.token(shared)?;
                let current = self.current_clients(shared)?;
                ensure(
                    current.iter().any(|r| old.same_identity(r)),
                    "设备身份或名称已变化，未撤销",
                )?;
                self.check_page(shared, epoch, "clients")?;
                let result = self.api()?.post(
                    "/api/clients/unpair",
                    &json!({"uuid":target}),
                    &token,
                    &shared.cancel,
                )?;
                ensure(result["status"] == true, "主机未确认撤销")?;
                let after = self.current_clients(shared)?;
                ensure(
                    !after.iter().any(|r| r.uuid == target),
                    "主机尚未确认所选设备已撤销",
                )?;
                self.clients = after;
                shared.edit(|s| {
                    s.clients = self.clients.iter().map(Client::public).collect();
                    s.detail = "已解除所选设备的配对".into();
                });
            }
        }
        Ok(())
    }
}

fn validate_runtime(runtime: &Path) -> Result<()> {
    ensure(
        crate::profile::clean_absolute(runtime),
        "运行时路径必须为规范绝对路径",
    )?;
    let manifest = fs::read(runtime.join("manifest.json")).map_err(|_| "完整运行时清单缺失")?;
    ensure(manifest.len() <= 512 * 1024, "运行时清单过大")?;
    let record: Value = serde_json::from_slice(&manifest).map_err(|_| "运行时清单无效")?;
    ensure(
        record["format"] == 1 && record["architecture"] == "amd64",
        "运行时不兼容",
    )?;
    let path = runtime.join("bin/sunshine");
    let m = fs::symlink_metadata(&path).map_err(|_| "Sunshine 组件缺失")?;
    ensure(
        m.is_file()
            && m.mode() & 0o111 != 0
            && m.mode() & 0o022 == 0
            && fs::canonicalize(&path).ok().as_ref() == Some(&path),
        "Sunshine 组件路径、类型或权限异常",
    )?;
    let mut bytes = [0; 20];
    File::open(path)
        .and_then(|mut f| f.read_exact(&mut bytes))
        .map_err(|_| "无法读取原生组件")?;
    ensure(
        &bytes[..6] == b"\x7fELF\x02\x01" && u16::from_le_bytes([bytes[18], bytes[19]]) == 62,
        "需要原生 amd64 Sunshine，不能使用脚本或旧服务代理",
    )
}
