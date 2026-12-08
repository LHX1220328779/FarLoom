use crate::{ensure, tls, Result};
use base64::{engine::general_purpose::URL_SAFE_NO_PAD, Engine};
use serde_json::{json, Value};
use std::ffi::CString;
use std::fs::{self, File};
use std::io::{Read, Write};
use std::os::fd::{AsRawFd, FromRawFd};
use std::os::unix::fs::{DirBuilderExt, MetadataExt};
use std::path::{Component, Path, PathBuf};

pub(crate) struct Identity {
    pub username: String,
    pub password: String,
}
pub(crate) struct Profile {
    pub path: PathBuf,
    root: File,
    _lock: File,
    engine: Option<File>,
    network_before: Option<Vec<u8>>,
}
fn cname(name: &str) -> Result<CString> {
    CString::new(name).map_err(|_| "配置名称无效".into())
}
fn openat(dir: &File, name: &str, flags: i32, mode: u32) -> Result<File> {
    let name = cname(name)?;
    let fd = unsafe {
        libc::openat(
            dir.as_raw_fd(),
            name.as_ptr(),
            flags | libc::O_CLOEXEC | libc::O_NOFOLLOW,
            mode,
        )
    };
    ensure(fd >= 0, "无法安全打开本机配置")?;
    Ok(unsafe { File::from_raw_fd(fd) })
}
fn exists(dir: &File, name: &str) -> Result<bool> {
    let name = cname(name)?;
    let mut stat: libc::stat = unsafe { std::mem::zeroed() };
    if unsafe {
        libc::fstatat(
            dir.as_raw_fd(),
            name.as_ptr(),
            &mut stat,
            libc::AT_SYMLINK_NOFOLLOW,
        )
    } == 0
    {
        return Ok(true);
    }
    ensure(
        std::io::Error::last_os_error().kind() == std::io::ErrorKind::NotFound,
        "无法核实配置文件状态",
    )?;
    Ok(false)
}
fn private_dir(dir: File) -> Result<File> {
    let metadata = dir.metadata().map_err(|_| "无法核实配置目录")?;
    ensure(
        metadata.is_dir()
            && metadata.uid() == unsafe { libc::getuid() }
            && metadata.mode() & 0o022 == 0,
        "本机配置目录必须仅属于当前用户",
    )?;
    if metadata.mode() & 0o077 != 0 {
        ensure(
            unsafe { libc::fchmod(dir.as_raw_fd(), metadata.mode() & 0o700) } == 0,
            "无法收紧旧本机配置目录权限，请将该目录设为仅本人可访问后重试",
        )?;
    }
    Ok(dir)
}
fn read(dir: &File, name: &str, limit: usize, public_cert: bool) -> Result<Vec<u8>> {
    let file = openat(dir, name, libc::O_RDONLY | libc::O_NONBLOCK, 0)?;
    let m = file.metadata().map_err(|_| "无法核实配置文件")?;
    ensure(
        m.is_file()
            && m.uid() == unsafe { libc::getuid() }
            && m.nlink() == 1
            && m.mode() & 0o022 == 0
            && m.len() <= limit as u64,
        "本机配置权限、类型或大小异常，未读取或覆盖",
    )?;
    if !public_cert && m.mode() & 0o077 != 0 {
        ensure(
            unsafe { libc::fchmod(file.as_raw_fd(), m.mode() & 0o700) } == 0,
            "无法收紧旧本机身份文件权限，请将该文件设为仅本人可读写后重试",
        )?;
    }
    let mut bytes = Vec::new();
    file.take((limit + 1) as u64)
        .read_to_end(&mut bytes)
        .map_err(|_| "无法读取本机配置")?;
    ensure(bytes.len() <= limit, "本机配置过大")?;
    Ok(bytes)
}
fn create(dir: &File, name: &str, bytes: &[u8]) -> Result<()> {
    let mut file = openat(
        dir,
        name,
        libc::O_WRONLY | libc::O_CREAT | libc::O_EXCL,
        0o600,
    )?;
    file.write_all(bytes)
        .and_then(|_| file.sync_all())
        .map_err(|_| "本机配置写入失败".into())
}
fn object(bytes: &[u8]) -> Result<Value> {
    let value: Value = serde_json::from_slice(bytes).map_err(|_| "本机配置 JSON 无效")?;
    ensure(value.is_object(), "本机配置不是对象")?;
    Ok(value)
}
pub(crate) fn clean_absolute(path: &Path) -> bool {
    path.is_absolute()
        && path
            .components()
            .all(|c| matches!(c, Component::RootDir | Component::Normal(_)))
}

impl Profile {
    pub fn open(path: &Path) -> Result<Self> {
        ensure(clean_absolute(path), "本机配置路径必须为规范绝对路径")?;
        // Walk using directory FDs so intermediate symlinks are refused too.
        let mut dir = File::open("/").map_err(|_| "无法打开配置根目录")?;
        for component in path.components() {
            if let Component::Normal(name) = component {
                let name = name.to_str().ok_or("本机配置路径编码无效")?;
                if !exists(&dir, name)? {
                    let c = cname(name)?;
                    ensure(
                        unsafe { libc::mkdirat(dir.as_raw_fd(), c.as_ptr(), 0o700) } == 0,
                        "无法创建本机私有目录",
                    )?;
                }
                dir = openat(&dir, name, libc::O_RDONLY | libc::O_DIRECTORY, 0)?;
            }
        }
        let root = private_dir(dir)?;
        let lock = openat(
            &root,
            "owner.lock",
            libc::O_RDWR | libc::O_CREAT | libc::O_NONBLOCK,
            0o600,
        )?;
        let m = lock.metadata().map_err(|_| "无法核实所有权锁")?;
        ensure(
            m.is_file()
                && m.nlink() == 1
                && m.uid() == unsafe { libc::getuid() }
                && m.mode() & 0o022 == 0,
            "本机所有权锁异常",
        )?;
        if m.mode() & 0o077 != 0 {
            ensure(unsafe { libc::fchmod(lock.as_raw_fd(), 0o600) } == 0, "无法收紧旧本机所有权锁权限")?;
        }
        ensure(
            unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } == 0,
            "另一个窗口正在管理本机服务，未接管或停止",
        )?;
        let network_before = if exists(&root, "access-network")? {
            Some(read(&root, "access-network", 32, false)?)
        } else {
            None
        };
        Ok(Self {
            path: path.into(),
            root,
            _lock: lock,
            engine: None,
            network_before,
        })
    }
    pub fn preferred_network(&self) -> Result<String> {
        let value = match &self.network_before {
            None => "lan",
            Some(bytes) => std::str::from_utf8(bytes)
                .map_err(|_| "已保存网络编码无效")?
                .trim(),
        };
        ensure(
            matches!(value, "lan" | "tailnet"),
            "已保存网络无效，未回退其他网络",
        )?;
        Ok(value.into())
    }
    pub fn prepare(
        &mut self,
        outputs: &[(String, bool)],
    ) -> Result<(String, Identity, Option<Vec<u8>>)> {
        ensure(!outputs.is_empty(), "没有活动的 X11 采集屏幕")?;
        if !exists(&self.root, "sunshine")? {
            let primary: Vec<_> = outputs.iter().filter(|(_, p)| *p).collect();
            let output = if primary.len() == 1 {
                &primary[0].0
            } else {
                ensure(outputs.len() == 1, "无法唯一确定采集屏幕，请先选择主屏")?;
                &outputs[0].0
            };
            let stage = format!(".prepare-{}", URL_SAFE_NO_PAD.encode(tls::random::<12>()?));
            ensure(
                unsafe { libc::mkdirat(self.root.as_raw_fd(), cname(&stage)?.as_ptr(), 0o700) }
                    == 0,
                "无法准备初始配置",
            )?;
            let directory = openat(&self.root, &stage, libc::O_RDONLY | libc::O_DIRECTORY, 0)?;
            let content = format!("# FarLoom managed initial profile\nsunshine_name = FarLoom\ncapture = x11\noutput_name = {output}\nbind_address = 127.0.0.1\naddress_family = ipv4\nupnp = disabled\norigin_web_ui_allowed = pc\nwan_encryption_mode = 2\nlan_encryption_mode = 2\nsystem_tray = disabled\nport = 47989\n");
            create(&directory, "sunshine.conf", content.as_bytes())?;
            create(
                &directory,
                "apps.json",
                b"{\"env\":{},\"apps\":[{\"name\":\"Desktop\"}]}\n",
            )?;
            directory.sync_all().map_err(|_| "初始配置保存失败")?;
            let rc = unsafe {
                libc::renameat2(
                    self.root.as_raw_fd(),
                    cname(&stage)?.as_ptr(),
                    self.root.as_raw_fd(),
                    cname("sunshine")?.as_ptr(),
                    libc::RENAME_NOREPLACE,
                )
            };
            ensure(rc == 0, "初始配置目录已改变，未覆盖")?;
            self.root.sync_all().map_err(|_| "初始配置目录保存失败")?;
        }
        self.engine = Some(private_dir(openat(
            &self.root,
            "sunshine",
            libc::O_RDONLY | libc::O_DIRECTORY,
            0,
        )?)?);
        let directory = self.engine.as_ref().unwrap();
        let config = read(directory, "sunshine.conf", 1024 * 1024, false)?;
        let output = configured_output(&config)?;
        ensure(
            outputs.iter().filter(|(o, _)| o == &output).count() == 1,
            "原采集屏幕已断开，未改采其他屏幕",
        )?;
        validate_paths(&config)?;
        let apps = object(&read(directory, "apps.json", 1024 * 1024, false)?)?;
        validate_apps(&apps)?;
        let established = exists(directory, "sunshine_state.json")?;
        let certificate = if exists(directory, "credentials")? {
            let credentials = private_dir(openat(
                directory,
                "credentials",
                libc::O_RDONLY | libc::O_DIRECTORY,
                0,
            )?)?;
            if established
                || exists(&credentials, "cacert.pem")?
                || exists(&credentials, "cakey.pem")?
            {
                let pem = read(&credentials, "cacert.pem", 16384, true)?;
                tls::check_key(&pem, &read(&credentials, "cakey.pem", 16384, false)?)?;
                Some(pem)
            } else {
                None
            }
        } else {
            ensure(!established, "既有证书或私钥缺失，未生成替代身份")?;
            None
        };
        let identity = self.identity()?;
        Ok((output, identity, certificate))
    }
    fn identity(&self) -> Result<Identity> {
        if !exists(&self.root, "local-identity.json")? {
            if let Some(state) = self.state()? {
                ensure(
                    ["username", "password", "salt"]
                        .iter()
                        .all(|key| state[*key].as_str().unwrap_or("").is_empty()),
                    "检测到已有手动管理身份，未覆盖",
                )?;
            }
            let record = json!({"version":1, "username":"farloom-local", "password":URL_SAFE_NO_PAD.encode(tls::random::<48>()?)});
            create(
                &self.root,
                "local-identity.json",
                &serde_json::to_vec(&record).map_err(|_| "身份编码失败")?,
            )?;
            self.root.sync_all().map_err(|_| "身份保存失败")?;
        }
        let value = object(&read(&self.root, "local-identity.json", 16384, false)?)?;
        ensure(
            value["version"].as_f64() == Some(1.0) && value["username"] == "farloom-local",
            "本机身份损坏，未重置",
        )?;
        let password = value["password"].as_str().ok_or("本机身份损坏，未重置")?;
        ensure(
            (48..=1024).contains(&password.len()) && !password.chars().any(char::is_control),
            "本机身份损坏，未重置",
        )?;
        Ok(Identity {
            username: "farloom-local".into(),
            password: password.into(),
        })
    }
    pub fn state(&self) -> Result<Option<Value>> {
        let engine = self.engine.as_ref().ok_or("本机配置尚未准备")?;
        if !exists(engine, "sunshine_state.json")? {
            return Ok(None);
        }
        Ok(Some(object(&read(
            engine,
            "sunshine_state.json",
            1024 * 1024,
            false,
        )?)?))
    }
    pub fn admin_ready(&self) -> Result<bool> {
        Ok(self.state()?.is_some_and(|v| {
            ["username", "password", "salt"]
                .iter()
                .all(|k| v[*k].as_str().is_some_and(|s| !s.is_empty()))
        }))
    }
    pub fn certificate(&self) -> Result<Option<Vec<u8>>> {
        let engine = self.engine.as_ref().ok_or("本机配置尚未准备")?;
        if !exists(engine, "credentials")? {
            return Ok(None);
        }
        let credentials = private_dir(openat(
            engine,
            "credentials",
            libc::O_RDONLY | libc::O_DIRECTORY,
            0,
        )?)?;
        if !exists(&credentials, "cacert.pem")? || !exists(&credentials, "cakey.pem")? {
            return Ok(None);
        }
        let pem = read(&credentials, "cacert.pem", 16384, true)?;
        tls::check_key(&pem, &read(&credentials, "cakey.pem", 16384, false)?)?;
        Ok(Some(pem))
    }
    pub fn log_path(&self) -> Result<PathBuf> {
        // This separate log never overwrites the legacy startup log or accepts a symlink.
        for name in [
            "noqt-host.log",
            "noqt-host.log.1",
            "noqt-host.log.2",
            "noqt-host.log.3",
            "noqt-host.log.4",
            "noqt-host.log.5",
        ] {
            if exists(&self.root, name)? {
                read(&self.root, name, 4 * 1024 * 1024, false)?;
            }
        }
        Ok(self.path.join("noqt-host.log"))
    }
    pub fn save_network(&mut self, network: &str) -> Result<()> {
        ensure(matches!(network, "lan" | "tailnet"), "未知网络类型")?;
        let current = if exists(&self.root, "access-network")? {
            Some(read(&self.root, "access-network", 32, false)?)
        } else {
            None
        };
        ensure(
            current == self.network_before,
            "网络设置在启动期间已改变，未覆盖过期设置",
        )?;
        let stage = format!(".network-{}", URL_SAFE_NO_PAD.encode(tls::random::<12>()?));
        let bytes = format!("{network}\n").into_bytes();
        create(&self.root, &stage, &bytes)?;
        ensure(
            unsafe {
                libc::renameat(
                    self.root.as_raw_fd(),
                    cname(&stage)?.as_ptr(),
                    self.root.as_raw_fd(),
                    cname("access-network")?.as_ptr(),
                )
            } == 0,
            "接入网络保存失败",
        )?;
        self.root.sync_all().map_err(|_| "接入网络保存失败")?;
        self.network_before = Some(bytes);
        Ok(())
    }
}

pub(crate) fn configured_output(bytes: &[u8]) -> Result<String> {
    let config = std::str::from_utf8(bytes).map_err(|_| "采集配置编码无效")?;
    let values: Vec<_> = settings(config, "output_name");
    ensure(
        values.len() == 1 && valid_output(values[0]),
        "既有采集屏幕配置无效，未改采其他屏幕",
    )?;
    Ok(values[0].into())
}
pub(crate) fn valid_output(name: &str) -> bool {
    (1..=80).contains(&name.len())
        && name.as_bytes()[0].is_ascii_alphabetic()
        && name
            .bytes()
            .all(|c| c.is_ascii_alphanumeric() || b"_.:-".contains(&c))
}
fn settings<'a>(config: &'a str, key: &str) -> Vec<&'a str> {
    config
        .lines()
        .filter_map(|line| {
            let (k, v) = line.trim().split_once('=')?;
            (k.trim() == key).then(|| v.trim())
        })
        .collect()
}
fn validate_paths(bytes: &[u8]) -> Result<()> {
    let config = std::str::from_utf8(bytes).map_err(|_| "配置编码无效")?;
    for (key, expected) in [
        ("cert", "credentials/cacert.pem"),
        ("pkey", "credentials/cakey.pem"),
        ("file_state", "sunshine_state.json"),
        ("credentials_file", "sunshine_state.json"),
        ("file_apps", "apps.json"),
    ] {
        let values = settings(config, key);
        ensure(
            values.is_empty() || (values.len() == 1 && values[0] == expected),
            "已有自定义身份或应用路径，尚未迁移，未替换",
        )?;
    }
    for key in ["global_prep_cmd"] {
        ensure(
            settings(config, key)
                .iter()
                .all(|s| s.is_empty() || *s == "[]"),
            "自定义准备命令尚未迁移，未启动",
        )?;
    }
    Ok(())
}
fn validate_apps(apps: &Value) -> Result<()> {
    let rows = apps["apps"].as_array().ok_or("应用配置无效")?;
    ensure(!rows.is_empty() && rows.len() <= 128, "应用配置数量无效")?;
    for row in rows {
        ensure(row.is_object(), "应用配置无效")?;
        for key in ["cmd", "prep-cmd", "detached"] {
            ensure(
                row.get(key).is_none_or(|v| {
                    v.is_null() || v.as_str() == Some("") || v.as_array().is_some_and(Vec::is_empty)
                }),
                "自定义应用子进程尚未迁移；配置已保留，未启动",
            )?;
        }
    }
    Ok(())
}

#[cfg(test)]
pub(crate) fn temp_dir() -> PathBuf {
    let path = std::env::temp_dir().join(format!(
        "farloom-host-test-{}-{}",
        std::process::id(),
        URL_SAFE_NO_PAD.encode(tls::random::<12>().unwrap())
    ));
    fs::DirBuilder::new().mode(0o700).create(&path).unwrap();
    path
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn legacy_owned_readable_profile_keeps_identity_and_rejects_shared_writes() {
        use std::os::unix::fs::PermissionsExt;
        let dir = temp_dir();
        fs::set_permissions(&dir, fs::Permissions::from_mode(0o755)).unwrap();
        fs::write(dir.join("access-network"), b"tailnet\n").unwrap();
        fs::set_permissions(dir.join("access-network"), fs::Permissions::from_mode(0o644)).unwrap();
        let profile = Profile::open(&dir).unwrap();
        assert_eq!(profile.preferred_network().unwrap(), "tailnet");
        assert_eq!(fs::metadata(&dir).unwrap().mode() & 0o777, 0o700);
        assert_eq!(fs::metadata(dir.join("access-network")).unwrap().mode() & 0o777, 0o600);
        assert_eq!(fs::read(dir.join("access-network")).unwrap(), b"tailnet\n");
        drop(profile);
        fs::set_permissions(&dir, fs::Permissions::from_mode(0o775)).unwrap();
        assert!(Profile::open(&dir).is_err());
        assert_eq!(fs::metadata(&dir).unwrap().mode() & 0o777, 0o775);
        fs::remove_dir_all(dir).unwrap();
    }
    #[test]
    fn preserves_unknown_config_identity_and_rejects_lost_capture() {
        let dir = temp_dir();
        let mut p = Profile::open(&dir).unwrap();
        let outputs = vec![("DP-1".into(), true)];
        let (_, first, _) = p.prepare(&outputs).unwrap();
        let path = dir.join("sunshine/sunshine.conf");
        let original = fs::read(&path).unwrap();
        let mut changed = original;
        changed.extend_from_slice(b"future_custom_value = keep\n");
        fs::write(&path, &changed).unwrap();
        let (_, second, _) = p.prepare(&outputs).unwrap();
        assert_eq!(first.password, second.password);
        assert_eq!(changed, fs::read(&path).unwrap());
        assert!(p.prepare(&[("HDMI-1".into(), true)]).is_err());
        assert!(Profile::open(&dir).is_err());
        drop(p);
        fs::remove_dir_all(dir).unwrap();
    }
    #[test]
    fn rejects_symlinks_and_stale_network_updates() {
        let dir = temp_dir();
        let alias = dir.join("alias");
        std::os::unix::fs::symlink(&dir, &alias).unwrap();
        assert!(Profile::open(&alias).is_err());
        let mut p = Profile::open(&dir).unwrap();
        create(&p.root, "access-network", b"tailnet\n").unwrap();
        assert!(p.save_network("lan").is_err());
        assert_eq!(fs::read(dir.join("access-network")).unwrap(), b"tailnet\n");
        drop(p);
        fs::remove_dir_all(dir).unwrap();
    }
    #[test]
    fn rejects_custom_identity_and_command_paths_without_rewriting() {
        assert!(validate_paths(b"cert = another.pem\n").is_err());
        assert!(validate_paths(b"file_state = elsewhere.json\n").is_err());
        assert!(validate_paths(b"global_prep_cmd = [{do = qt-helper}]\n").is_err());
        assert!(validate_apps(&json!({"apps":[{"name":"Desktop","cmd":"qt-service"}]})).is_err());
        assert!(configured_output(b"output_name = DP-1\noutput_name = DP-2\n").is_err());
    }
}
