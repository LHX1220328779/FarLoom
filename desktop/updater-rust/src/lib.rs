//! Signed GitHub Release updater. No Qt, frontend paths, privileged shell, or
//! UI-supplied trust flags. The only privileged executable revalidates the input.
mod crypto;
pub mod install;
mod json;
mod manifest;
mod network;
mod release_feed;
mod storage;
mod system;
use manifest::{Config, Release};
use serde_json::{json, Value};
use std::{
    io::Read,
    path::PathBuf,
    process::Stdio,
    sync::{
        atomic::{AtomicBool, Ordering},
        mpsc::{self, Receiver, SyncSender},
        Arc, Mutex,
    },
    thread::{self, JoinHandle},
    time::{Duration, Instant},
};
pub type Result<T> = std::result::Result<T, String>;
const PACKAGE_LIMIT: u64 = 512 * 1024 * 1024;
const REPOSITORY: &str = "LHX1220328779/FarLoom";
const PUBLIC_KEY: &[u8] = include_bytes!("../desktop-update.pub.pem");
#[cfg(test)]
mod tests;
#[cfg(test)]
mod discovery_tests;
type Notify = Arc<dyn Fn() + Send + Sync>;

struct Shared {
    view: Mutex<Value>,
    cancel: AtomicBool,
    quit: AtomicBool,
    dirty: AtomicBool,
    notify: Mutex<Option<Notify>>,
}
impl Shared {
    fn edit(&self, change: impl FnOnce(&mut Value)) {
        {
            let mut v = self.view.lock().unwrap_or_else(|e| e.into_inner());
            change(&mut v);
            let r = v["revision"].as_u64().unwrap_or(0) + 1;
            v["revision"] = r.into();
        }
        self.dirty.store(true, Ordering::Release);
        let callback = self
            .notify
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .clone();
        if let Some(callback) = callback {
            callback();
        }
    }
    fn phase(&self, phase: &str, message: &str) {
        self.edit(|v| {
            v["phase"] = phase.into();
            v["message"] = message.into();
            v["busy"] = matches!(
                phase,
                "checking" | "downloading" | "verifying" | "installing"
            )
            .into();
        });
    }
    fn snapshot(&self) -> Value {
        self.view.lock().unwrap_or_else(|e| e.into_inner()).clone()
    }
}
enum Action {
    Check,
    Download,
    Install,
    Exit,
}
pub struct Updater {
    shared: Arc<Shared>,
    tx: SyncSender<Action>,
    worker: Option<JoinHandle<()>>,
}
impl Updater {
    pub fn new(runtime: PathBuf, cache: PathBuf) -> Result<Self> {
        let config = storage::config(&runtime);
        let (version, message) = match &config {
            Ok(c) => (c.version.clone(), "可检查此通道的签名发行".to_string()),
            Err(e) => (String::new(), e.clone()),
        };
        let shared = Arc::new(Shared {
            view: Mutex::new(
                json!({"phase":if config.is_ok(){"idle"}else{"unconfigured"},"message":message,"current":version,"received":0,"revision":0,"busy":false,"canInstall":false,"repository":REPOSITORY}),
            ),
            cancel: AtomicBool::new(false),
            quit: AtomicBool::new(false),
            dirty: AtomicBool::new(false),
            notify: Mutex::new(None),
        });
        let (tx, rx) = mpsc::sync_channel(2);
        let owner = shared.clone();
        let worker = thread::Builder::new()
            .name("farloom-updates".into())
            .spawn(move || run(owner, rx, config, cache))
            .map_err(|_| "无法创建更新线程")?;
        Ok(Self {
            shared,
            tx,
            worker: Some(worker),
        })
    }
    pub fn snapshot(&self) -> Value {
        self.shared.snapshot()
    }
    pub fn poll(&self) -> bool {
        self.shared.dirty.swap(false, Ordering::AcqRel)
    }
    pub fn set_notify(&self, notify: Notify) {
        *self.shared.notify.lock().unwrap_or_else(|e| e.into_inner()) = Some(notify);
    }
    pub fn busy(&self) -> bool {
        self.snapshot()["busy"] == true
    }
    pub fn installing(&self) -> bool {
        self.snapshot()["phase"] == "installing"
    }
    pub fn installed(&self) -> bool {
        self.snapshot()["phase"] == "installed"
    }
    pub fn dispatch(&self, action: &str) -> Result<()> {
        let v = self.snapshot();
        let phase = v["phase"].as_str().unwrap_or("");
        if action == "update.cancel" {
            if !matches!(phase, "checking" | "downloading" | "verifying") {
                return Err("当前更新操作不能取消".into());
            }
            self.shared.cancel.store(true, Ordering::Release);
            return Ok(());
        }
        if v["busy"] == true {
            return Err("上一更新操作尚未结束".into());
        }
        if self.shared.quit.load(Ordering::Acquire) {
            return Err("更新器正在关闭".into());
        }
        let (request, next, message) = match action {
            "update.check" => (Action::Check, "checking", "正在检查GitHub发行…"),
            "update.download" if phase == "available" => {
                (Action::Download, "downloading", "正在下载签名更新…")
            }
            "update.install"
                if matches!(
                    phase,
                    "ready" | "authorization_cancelled" | "permission_denied" | "install_error"
                ) =>
            {
                (Action::Install, "installing", "正在请求系统安装授权…")
            }
            _ => return Err("该更新操作当前不可用".into()),
        };
        self.shared.cancel.store(false, Ordering::Release);
        self.shared.phase(next, message);
        self.tx.try_send(request).map_err(|_| {
            self.shared.phase("error", "更新请求未提交");
            "更新器正忙，请稍后重试".into()
        })
    }
    pub fn shutdown(&mut self, timeout: Duration) -> Result<()> {
        if self.installing() {
            return Err("系统正在安装，请等待安装结果后再退出".into());
        }
        self.shared.cancel.store(true, Ordering::Release);
        self.shared.quit.store(true, Ordering::Release);
        let _ = self.tx.try_send(Action::Exit);
        let start = Instant::now();
        while self.worker.as_ref().is_some_and(|w| !w.is_finished()) {
            if start.elapsed() > timeout {
                return Err("更新请求仍在收尾，请稍后重试退出".into());
            }
            thread::sleep(Duration::from_millis(10));
        }
        if let Some(worker) = self.worker.take() {
            worker.join().map_err(|_| "更新线程异常退出")?;
        }
        Ok(())
    }
}
impl Drop for Updater {
    fn drop(&mut self) {
        self.shared.cancel.store(true, Ordering::Release);
        self.shared.quit.store(true, Ordering::Release);
        let _ = self.tx.try_send(Action::Exit);
    }
}

fn discover(
    config: &Config,
    cancel: &AtomicBool,
    api_retry_at: &mut Option<Instant>,
) -> Result<Option<Release>> {
    discover_with(config, cancel, api_retry_at, network::bytes)
}

fn discover_with(
    config: &Config,
    cancel: &AtomicBool,
    api_retry_at: &mut Option<Instant>,
    mut fetch: impl FnMut(&str, u64, &AtomicBool) -> Result<(u16, Vec<u8>)>,
) -> Result<Option<Release>> {
    if cancel.load(Ordering::Acquire) {
        return Err("已取消更新检查".into());
    }
    // Manual rechecks during an API restriction use the public feed, without
    // repeatedly hitting the same 403/429 endpoint. Never change channels.
    if config.channel == "development" && api_retry_at.is_some_and(|t| Instant::now() < t) {
        return release_feed::discover(config, cancel, &mut fetch);
    }
    let url = if config.channel == "stable" {
        format!("https://api.github.com/repos/{REPOSITORY}/releases/latest")
    } else {
        format!("https://api.github.com/repos/{REPOSITORY}/releases?per_page=100")
    };
    let (status, bytes) = fetch(&url, 2 * 1024 * 1024, cancel)?;
    if cancel.load(Ordering::Acquire) {
        return Err("已取消更新检查".into());
    }
    if status == 404 {
        return Ok(None);
    }
    if status == 403 || status == 429 {
        if config.channel == "development" {
            *api_retry_at = Some(Instant::now() + Duration::from_secs(5 * 60));
            return release_feed::discover(config, cancel, &mut fetch);
        }
        return Err("GitHub检查请求受限，请稍后重试".into());
    }
    if status != 200 {
        return Err("暂时无法读取GitHub发行列表".into());
    }
    *api_retry_at = None;
    let data: Value = serde_json::from_slice(&bytes).map_err(|_| "GitHub发行列表无效")?;
    let rows = if config.channel == "stable" {
        vec![data]
    } else {
        data.as_array()
            .filter(|r| r.len() <= 100)
            .ok_or("发行列表格式无效")?
            .clone()
    };
    let mut best: Option<Release> = None;
    for row in rows {
        if cancel.load(Ordering::Acquire) {
            return Err("已取消更新检查".into());
        }
        if row["draft"] != false || (config.channel == "stable" && row["prerelease"] != false) {
            continue;
        }
        let Some(tag) = row["tag_name"]
            .as_str()
            .filter(|tag| manifest::tag_valid(tag, &config.channel))
        else {
            continue;
        };
        let Some(assets) = row["assets"].as_array() else {
            continue;
        };
        let exists = |name: &str| {
            assets.iter().any(|a| {
                a["name"] == name
                    && a["state"] == "uploaded"
                    && a["browser_download_url"] == manifest::asset_url(tag, name)
            })
        };
        if !exists("desktop-update.json") || !exists("desktop-update.json.sig") {
            continue;
        }
        let (mstatus, m) = fetch(
            &manifest::asset_url(tag, "desktop-update.json"),
            65536,
            cancel,
        )?;
        let (sstatus, s) = fetch(
            &manifest::asset_url(tag, "desktop-update.json.sig"),
            64,
            cancel,
        )?;
        if mstatus != 200 || sstatus != 200 {
            return Err("签名发行资产未完整发布，请稍后重试".into());
        }
        let release = manifest::parse(m, s, config, tag)?;
        if !exists(&manifest::package_asset(&release.version)) {
            return Err("签名更新包尚未上传完成".into());
        }
        if best
            .as_ref()
            .map(|b| manifest::newer(&release.version, &b.version))
            .transpose()?
            .unwrap_or(true)
        {
            best = Some(release);
        }
    }
    Ok(best)
}
fn download(
    config: &Config,
    release: &Release,
    cache: &std::path::Path,
    shared: &Shared,
) -> Result<storage::Bundle> {
    let bundle = storage::Bundle::create(cache)?;
    bundle.write("desktop-update.json", &release.manifest)?;
    bundle.write("desktop-update.json.sig", &release.signature)?;
    let mut file = bundle.new_file("update.part")?;
    let last = Mutex::new(Instant::now() - Duration::from_secs(1));
    let progress = |bytes: u64| {
        let mut last = last.lock().unwrap_or_else(|e| e.into_inner());
        if last.elapsed() >= Duration::from_millis(100) || bytes == release.bytes {
            *last = Instant::now();
            shared.edit(|v| v["received"] = bytes.into());
        }
    };
    let status = network::get(
        &release.url,
        &mut file,
        release.bytes,
        &shared.cancel,
        &progress,
        Duration::from_secs(1800),
    )?;
    if status != 200 {
        return Err("下载未完成，未安装更新".into());
    }
    file.sync_all().map_err(|_| "更新文件同步失败")?;
    drop(file);
    if shared.cancel.load(Ordering::Acquire) {
        return Err("已取消更新下载".into());
    }
    shared.phase("verifying", "正在核对签名、完整性与软件包信息…");
    std::fs::rename(
        bundle.path.join("update.part"),
        bundle.path.join("update.deb"),
    )
    .map_err(|_| "无法完成下载文件")?;
    bundle.verify(config)?;
    if shared.cancel.load(Ordering::Acquire) {
        return Err("已取消更新校验".into());
    }
    Ok(bundle)
}
fn install_bundle(config: &Config, bundle: &storage::Bundle, shared: &Shared) -> Result<()> {
    let release = bundle.verify(config)?;
    let helper = std::path::Path::new("/opt/farloom/bin/farloom-update-install");
    let parent = storage::directory(helper.parent().unwrap(), 0, false)?;
    let _ = storage::open(&parent, "farloom-update-install", 0)?;
    let mut child = system::command("/usr/bin/pkexec")
        .arg(helper)
        .arg("--install")
        .arg(&bundle.path)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|_| "无法打开系统授权，请确认已安装polkit")?;
    let mut pipe = child.stdout.take().unwrap();
    let reader = thread::spawn(move || {
        let mut b = Vec::new();
        let result = Read::by_ref(&mut pipe).take(65537).read_to_end(&mut b);
        if result.is_err() || b.len() > 65536 {
            None
        } else {
            Some(b)
        }
    });
    // No timeout/kill while the system package manager may own its database.
    let status = child.wait().map_err(|_| "系统安装结果未收取")?;
    let output = reader.join().ok().flatten().unwrap_or_default();
    if matches!(status.code(), Some(126) | Some(127)) {
        shared.phase(
            if status.code() == Some(126) {
                "authorization_cancelled"
            } else {
                "permission_denied"
            },
            if status.code() == Some(126) {
                "已取消系统授权，安装包已保留"
            } else {
                "系统未授予安装权限，安装包已保留"
            },
        );
        return Ok(());
    }
    if !status.success() {
        let message = serde_json::from_slice::<Value>(&output)
            .ok()
            .and_then(|v| v["message"].as_str().map(str::to_owned))
            .unwrap_or("系统未完成安装，请检查软件包管理器后重试".into());
        shared.phase("install_error", &message);
        return Ok(());
    }
    if system::installed_version()? != release.version {
        return Err("安装返回成功，但系统版本未匹配，请检查后重试".into());
    }
    shared.phase(
        "installed",
        "更新已安装，配对与设置保留。重新打开远岚以使用新版本。",
    );
    Ok(())
}
fn run(shared: Arc<Shared>, rx: Receiver<Action>, config: Result<Config>, cache: PathBuf) {
    let mut candidate: Option<Release> = None;
    let mut bundle: Option<storage::Bundle> = None;
    let mut api_retry_at = None;
    let mut next = Instant::now() + Duration::from_secs(10);
    loop {
        if shared.quit.load(Ordering::Acquire) {
            break;
        }
        let wait = next.saturating_duration_since(Instant::now());
        let action = match rx.recv_timeout(wait) {
            Ok(action) => action,
            Err(mpsc::RecvTimeoutError::Disconnected) => break,
            Err(mpsc::RecvTimeoutError::Timeout) => {
                next = Instant::now() + Duration::from_secs(6 * 3600);
                if config.is_err()
                    || !matches!(
                        shared.snapshot()["phase"].as_str(),
                        Some("idle" | "current" | "unpublished" | "error" | "cancelled")
                    )
                {
                    continue;
                }
                shared.cancel.store(false, Ordering::Release);
                shared.phase("checking", "正在自动检查签名发行…");
                Action::Check
            }
        };
        if matches!(action, Action::Exit) {
            break;
        }
        let result = (|| -> Result<()> {
            let config = config.as_ref().map_err(Clone::clone)?;
            match action {
                Action::Check => {
                    next = Instant::now() + Duration::from_secs(6 * 3600);
                    bundle = None;
                    candidate = None;
                    shared.edit(|v| {
                        v["received"] = 0.into();
                        v["path"] = Value::Null;
                        v["version"] = Value::Null;
                        v["notes"] = Value::Null;
                        v["bytes"] = Value::Null;
                    });
                    let found = discover(config, &shared.cancel, &mut api_retry_at)?;
                    if shared.cancel.load(Ordering::Acquire) {
                        return Err("已取消更新检查".into());
                    }
                    if let Some(release) = found {
                        let newer = manifest::newer(&release.version, &config.version)?;
                        shared.edit(|v| {
                            v["version"] = release.version.clone().into();
                            v["tag"] = release.tag.clone().into();
                            v["notes"] = release.notes.clone().into();
                            v["bytes"] = release.bytes.into();
                        });
                        shared.phase(
                            if newer { "available" } else { "current" },
                            if newer {
                                "发现经过签名验证的新版本"
                            } else {
                                "当前已是此通道最新版本"
                            },
                        );
                        candidate = Some(release);
                    } else {
                        shared.phase("unpublished", "此通道尚未发布可用的签名更新。");
                    }
                }
                Action::Download => {
                    let release = candidate.as_ref().ok_or("请重新检查更新")?;
                    shared.edit(|v| v["received"] = 0.into());
                    let saved = download(config, release, &cache, &shared)?;
                    shared.edit(|v| {
                        v["path"] = saved
                            .path
                            .join("update.deb")
                            .to_string_lossy()
                            .into_owned()
                            .into()
                    });
                    bundle = Some(saved);
                    shared.phase(
                        "ready",
                        "更新已校验，可请求系统授权安装。配对与设置将保留。",
                    );
                }
                Action::Install => {
                    install_bundle(config, bundle.as_ref().ok_or("请重新下载更新")?, &shared)?
                }
                Action::Exit => {}
            }
            Ok(())
        })();
        if let Err(error) = result {
            if shared.cancel.load(Ordering::Acquire) {
                shared.phase("cancelled", "已取消，可重新检查或下载更新。");
            } else {
                shared.phase("error", &error);
            }
        }
    }
}
