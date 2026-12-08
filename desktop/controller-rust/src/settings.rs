//! Minimal lossless edit of Moonlight's actual QSettings INI representation.
//! Read-only inspection never creates identity. Pairing writes one verified host plus a new
//! client identity only after the full protocol completes, under QLockFile-compatible locks.
use crate::{
    check,
    crypto::{self, Identity, Secret},
    wire::{App, Endpoint, ServerInfo},
    Result,
};
use std::collections::{BTreeMap, HashSet};
use std::ffi::CString;
use std::fs::{self, File};
use std::io::{Read, Write};
use std::os::fd::{AsRawFd, FromRawFd};
use std::os::unix::fs::MetadataExt;
use std::path::{Component, Path, PathBuf};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Mutex,
};

const ORG: &str = "Moonlight Game Streaming Project";
const FILE: &str = "Moonlight.conf";
const LIMIT: usize = 8 * 1024 * 1024;
pub(crate) struct Settings {
    root: PathBuf,
    pub ini: Ini,
    pub baseline: Option<Vec<u8>>,
}
pub(crate) struct SavedHost {
    pub uuid: String,
    pub certificate: Vec<u8>,
    pub addresses: Vec<Endpoint>,
    pub prefs: BTreeMap<i32, (String, bool, bool)>,
}

fn directory(path: &Path, create: bool) -> Result<Option<File>> {
    check(
        path.is_absolute()
            && path
                .components()
                .all(|p| matches!(p, Component::RootDir | Component::Normal(_))),
        "客户端配置路径必须由原生层提供规范绝对路径",
    )?;
    let mut dir = File::open("/").map_err(|_| "无法读取配置根目录")?;
    for component in path.components() {
        if let Component::Normal(name) = component {
            let c = CString::new(name.as_encoded_bytes()).map_err(|_| "客户端配置路径无效")?;
            let mut fd = unsafe {
                libc::openat(
                    dir.as_raw_fd(),
                    c.as_ptr(),
                    libc::O_RDONLY | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC,
                )
            };
            if fd < 0 && std::io::Error::last_os_error().kind() == std::io::ErrorKind::NotFound {
                if !create {
                    return Ok(None);
                }
                check(
                    unsafe { libc::mkdirat(dir.as_raw_fd(), c.as_ptr(), 0o700) } == 0,
                    "无法创建客户端私有配置目录",
                )?;
                fd = unsafe {
                    libc::openat(
                        dir.as_raw_fd(),
                        c.as_ptr(),
                        libc::O_RDONLY | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC,
                    )
                };
            }
            check(fd >= 0, "客户端配置目录包含链接或无法读取")?;
            dir = unsafe { File::from_raw_fd(fd) };
        }
    }
    let meta = dir.metadata().map_err(|_| "无法核实客户端配置目录")?;
    check(
        meta.uid() == unsafe { libc::getuid() } && meta.mode() & 0o022 == 0,
        "客户端配置目录不属于当前用户或可被其他用户修改",
    )?;
    Ok(Some(dir))
}
fn read_file(dir: &File, name: &str) -> Result<Option<Vec<u8>>> {
    let c = CString::new(name).map_err(|_| "配置名称无效")?;
    let fd = unsafe {
        libc::openat(
            dir.as_raw_fd(),
            c.as_ptr(),
            libc::O_RDONLY | libc::O_NOFOLLOW | libc::O_CLOEXEC | libc::O_NONBLOCK,
        )
    };
    if fd < 0 {
        if std::io::Error::last_os_error().kind() == std::io::ErrorKind::NotFound {
            return Ok(None);
        }
        return Err("客户端身份文件不可安全读取".into());
    }
    let file = unsafe { File::from_raw_fd(fd) };
    let m = file.metadata().map_err(|_| "客户端身份文件状态无效")?;
    check(
        m.is_file()
            && m.uid() == unsafe { libc::getuid() }
            && m.nlink() == 1
            && m.mode() & 0o022 == 0
            && m.len() <= LIMIT as u64,
        "客户端身份文件权限、类型或大小异常，未覆盖",
    )?;
    // Qt's old QSettings writer commonly left a 0644 file. Tighten only a
    // verified, owned, single-link inode; never replace an identity to recover.
    if m.mode() & 0o077 != 0 {
        check(
            unsafe { libc::fchmod(file.as_raw_fd(), m.mode() & 0o700) } == 0,
            "无法收紧旧客户端身份权限；请将该身份文件权限设为仅本人可读写后重试",
        )?;
    }
    let mut bytes = Vec::new();
    file.take((LIMIT + 1) as u64)
        .read_to_end(&mut bytes)
        .map_err(|_| "客户端身份文件读取失败")?;
    check(bytes.len() <= LIMIT, "客户端身份文件过大")?;
    Ok(Some(bytes))
}
struct Lock {
    dir: File,
    name: CString,
}
impl Lock {
    fn acquire(dir: &File, name: &str) -> Result<Self> {
        let c = CString::new(name).map_err(|_| "身份锁名称无效")?;
        let fd = unsafe {
            libc::openat(
                dir.as_raw_fd(),
                c.as_ptr(),
                libc::O_CREAT | libc::O_EXCL | libc::O_WRONLY | libc::O_NOFOLLOW | libc::O_CLOEXEC,
                0o600,
            )
        };
        check(fd >= 0, "另一个客户端正在配对或写入身份；未覆盖配置")?;
        let mut file = unsafe { File::from_raw_fd(fd) };
        let guard = Self {
            dir: dir.try_clone().map_err(|_| "无法持有身份目录")?,
            name: c,
        };
        let executable = fs::read_link("/proc/self/exe").map_err(|_| "无法核实本机身份锁")?;
        let app = executable
            .file_name()
            .and_then(|n| n.to_str())
            .ok_or("身份锁进程名无效")?;
        let mut hostname = [0u8; 256];
        check(
            unsafe { libc::gethostname(hostname.as_mut_ptr().cast(), hostname.len()) } == 0,
            "身份锁主机名读取失败",
        )?;
        let host = std::str::from_utf8(
            &hostname[..hostname
                .iter()
                .position(|b| *b == 0)
                .unwrap_or(hostname.len())],
        )
        .map_err(|_| "身份锁主机名编码无效")?;
        // The first three fields are QLockFile's PID/application/hostname format. No stale lock
        // removal: Qt's concurrent writer sees our live process and we refuse any existing lock.
        write!(file, "{}\n{app}\n{host}\n", std::process::id())
            .and_then(|_| file.sync_all())
            .map_err(|_| "客户端身份锁写入失败")?;
        Ok(guard)
    }
}
impl Drop for Lock {
    fn drop(&mut self) {
        unsafe {
            libc::unlinkat(self.dir.as_raw_fd(), self.name.as_ptr(), 0);
        }
    }
}

impl Settings {
    pub fn load(config_root: &Path) -> Result<Self> {
        let root = config_root.join(ORG);
        let baseline = match directory(&root, false)? {
            None => None,
            Some(dir) => read_file(&dir, FILE)?,
        };
        let ini = Ini::parse(baseline.as_deref().unwrap_or(b""))?;
        Ok(Self {
            root,
            ini,
            baseline,
        })
    }
    pub fn identity(&self, allow_new: bool) -> Result<Identity> {
        let certificate = self.ini.bytes("General", "certificate")?;
        let key = self.ini.bytes("General", "key")?;
        let uid = self.ini.string("General", "uniqueid")?;
        match (certificate, key, uid) {
            (None, None, None) => {
                check(allow_new, "没有已保存的主控身份，请先明确配对")?;
                check(
                    self.hosts()?.is_empty(),
                    "已有主机信任但客户端身份缺失，未生成替代身份",
                )?;
                Identity::generate()
            }
            (Some(certificate), Some(key), Some(unique_id)) => {
                let identity = Identity {
                    certificate,
                    key: Secret(key),
                    unique_id,
                };
                identity.validate()?;
                Ok(identity)
            }
            _ => Err("已有主控身份不完整，未重置或覆盖".into()),
        }
    }
    pub fn hosts(&self) -> Result<Vec<SavedHost>> {
        let backup = self.ini.number("hostsbackup", "size", 0)?;
        let group = if backup > 0 { "hostsbackup" } else { "hosts" };
        let count = self.ini.number(group, "size", 0)?;
        check(count <= 4096, "已保存主机列表过大")?;
        let mut rows = Vec::new();
        let mut ids = HashSet::new();
        for i in 1..=count {
            let field = |key: &str| format!("{i}\\{key}");
            let uuid = self.ini.string(group, &field("uuid"))?.unwrap_or_default();
            check(
                !uuid.is_empty() && uuid.len() <= 128 && ids.insert(uuid.to_ascii_lowercase()),
                "已保存主机 UUID 缺失或重复",
            )?;
            let certificate = self
                .ini
                .bytes(group, &field("srvcert"))?
                .unwrap_or_default();
            // Unpaired historical entries may be present but cannot become trusted by inspection.
            if !certificate.is_empty() {
                crypto::Certificate::parse(&certificate)?;
            }
            let mut addresses = Vec::new();
            for kind in ["manual", "local", "remote", "ipv6"] {
                if let Some(address) = self.ini.string(group, &field(&format!("{kind}address")))? {
                    if address.is_empty() {
                        continue;
                    }
                    let port = self
                        .ini
                        .number(group, &field(&format!("{kind}port")), 47989)?;
                    check(port > 0 && port <= 65535, "已保存主机端口无效")?;
                    // Do not introduce new DNS or alternate endpoints from a fresh serverinfo.
                    if let Ok(mut endpoint) = Endpoint::parse(&address) {
                        endpoint.http = port as u16;
                        check(port > 5, "已保存主机端口无效")?;
                        let https =
                            self.ini
                                .number(group, &field("farloom_https_port"), port - 5)?;
                        check(https > 0 && https <= 65535, "已保存的认证 HTTPS 端口无效")?;
                        endpoint.https = https as u16;
                        addresses.push(endpoint);
                    }
                }
            }
            let apps = self.ini.number(group, &field("apps\\size"), 0)?;
            check(apps <= 2048, "已保存应用列表过大")?;
            let mut prefs = BTreeMap::new();
            for a in 1..=apps {
                let key = |name: &str| field(&format!("apps\\{a}\\{name}"));
                let id = self
                    .ini
                    .string(group, &key("id"))?
                    .unwrap_or_default()
                    .parse::<i32>()
                    .map_err(|_| "已保存应用 ID 无效")?;
                let name = self.ini.string(group, &key("name"))?.unwrap_or_default();
                check(
                    id != 0
                        && prefs
                            .insert(
                                id,
                                (
                                    name,
                                    self.ini.boolean(group, &key("hidden"), false)?,
                                    self.ini.boolean(group, &key("directlaunch"), false)?,
                                ),
                            )
                            .is_none(),
                    "已保存应用 ID 重复",
                )?;
            }
            rows.push(SavedHost {
                uuid,
                certificate,
                addresses,
                prefs,
            });
        }
        Ok(rows)
    }
    pub fn select(&self, record: &serde_json::Value) -> Result<(SavedHost, Endpoint)> {
        let address = record["address"].as_str().ok_or("原生已选设备缺少地址")?;
        let mut selected = Endpoint::parse(address)?;
        let expected = record.get("native_host_uuid").and_then(|v| v.as_str());
        let mut matches = self
            .hosts()?
            .into_iter()
            .filter(|host| {
                host.addresses
                    .iter()
                    .any(|e| e.ip == selected.ip && e.http == selected.http)
            })
            .collect::<Vec<_>>();
        check(
            matches.len() == 1,
            "已保存设备身份缺失或地址匹配不唯一，请先配对",
        )?;
        let host = matches.remove(0);
        let matched: Vec<_> = host
            .addresses
            .iter()
            .filter(|e| e.ip == selected.ip && e.http == selected.http)
            .collect();
        check(
            matched.iter().all(|e| e.https == matched[0].https),
            "已保存端点的 HTTPS 端口不一致",
        )?;
        selected.https = matched[0].https;
        if let Some(expected) = expected {
            check(
                host.uuid.eq_ignore_ascii_case(expected),
                "设备库 UUID 与已保存配对身份冲突，未替换",
            )?;
        }
        check(
            !host.certificate.is_empty(),
            "所选设备没有已保存的 TLS pin，请先配对",
        )?;
        Ok((host, selected))
    }
    pub fn check_new(&self, endpoint: &Endpoint, uuid: Option<&str>) -> Result<()> {
        check(
            self.ini.number("hostsbackup", "size", 0)? == 0,
            "原生主机配置恢复待完成，暂不追加配对",
        )?;
        for host in self.hosts()? {
            check(
                !host
                    .addresses
                    .iter()
                    .any(|e| e.ip == endpoint.ip && e.http == endpoint.http)
                    && !uuid.is_some_and(|id| host.uuid.eq_ignore_ascii_case(id)),
                "此地址或 UUID 已有保存身份，未通过首次配对替换信任",
            )?;
        }
        Ok(())
    }
    pub fn sops(&self) -> Result<bool> {
        self.ini.boolean("General", "gameopts", true)
    }
    pub fn save_pair(
        &self,
        identity: &Identity,
        endpoint: &Endpoint,
        server: &ServerInfo,
        certificate: &[u8],
        apps: &[App],
        cancelled: &AtomicBool,
        fence: &Mutex<()>,
    ) -> Result<()> {
        check(!cancelled.load(Ordering::Acquire), "配对已取消，未保存信任")?;
        self.check_new(endpoint, Some(&server.uuid))?;
        let dir = directory(&self.root, true)?.ok_or("无法准备客户端配置目录")?;
        let _pair = Lock::acquire(&dir, "Moonlight.conf.farloom-pair.lock")?;
        let _write = Lock::acquire(&dir, "Moonlight.conf.lock")?;
        check(
            read_file(&dir, FILE)? == self.baseline,
            "客户端配置在配对期间已改变，未覆盖过期结果",
        )?;
        let mut ini = self.ini.clone();
        if ini.raw("General", "certificate")?.is_none() {
            ini.set(
                "General",
                "certificate",
                encode_bytes(&identity.certificate),
            );
            ini.set("General", "key", encode_bytes(&identity.key.0));
            ini.set("General", "uniqueid", encode(&identity.unique_id));
        }
        let index = ini.number("hosts", "size", 0)? + 1;
        check(index <= 4096, "已保存主机列表已满")?;
        ini.set("hosts", "size", index.to_string());
        let field = |name: &str| format!("{index}\\{name}");
        for (key, value) in [
            ("hostname", encode(&server.name)),
            ("uuid", encode(&server.uuid)),
            ("customname", "false".into()),
            ("nvidiasw", "false".into()),
            ("manualaddress", encode(&endpoint.ip.to_string())),
            ("manualport", endpoint.http.to_string()),
            ("farloom_https_port", endpoint.https.to_string()),
            ("srvcert", encode_bytes(certificate)),
            ("localaddress", "".into()),
            ("remoteaddress", "".into()),
            ("ipv6address", "".into()),
            ("apps\\size", apps.len().to_string()),
        ] {
            ini.set("hosts", &field(key), value);
        }
        for (i, app) in apps.iter().enumerate() {
            for (key, value) in [
                ("id", app.id.to_string()),
                ("name", encode(&app.name)),
                ("hdr", app.hdr.to_string()),
                ("hidden", app.hidden.to_string()),
                ("directlaunch", app.direct.to_string()),
            ] {
                ini.set("hosts", &field(&format!("apps\\{}\\{key}", i + 1)), value);
            }
        }
        let bytes = Secret(ini.serialize());
        check(bytes.0.len() <= LIMIT, "配对配置过大")?;
        let temp = format!(".farloom-pair-{}", crypto::hex(&crypto::random::<12>()?));
        let name = CString::new(temp.as_str()).unwrap();
        let fd = unsafe {
            libc::openat(
                dir.as_raw_fd(),
                name.as_ptr(),
                libc::O_CREAT | libc::O_EXCL | libc::O_NOFOLLOW | libc::O_CLOEXEC | libc::O_WRONLY,
                0o600,
            )
        };
        check(fd >= 0, "无法暂存配对身份")?;
        let mut file = unsafe { File::from_raw_fd(fd) };
        let outcome = (|| {
            file.write_all(&bytes.0)
                .and_then(|_| file.sync_all())
                .map_err(|_| "配对身份写入失败")?;
            // Cancellation and commit have an explicit linearization point. A cancellation that
            // wins this fence prevents rename; a later cancellation cannot undo verified identity.
            let _guard = fence.lock().map_err(|_| "配对取消状态异常")?;
            check(!cancelled.load(Ordering::Acquire), "配对已取消，未保存身份")?;
            check(
                read_file(&dir, FILE)? == self.baseline,
                "身份在保存前已改变，未覆盖",
            )?;
            check(
                unsafe {
                    libc::renameat(
                        dir.as_raw_fd(),
                        name.as_ptr(),
                        dir.as_raw_fd(),
                        c"Moonlight.conf".as_ptr(),
                    )
                } == 0,
                "配对身份提交失败",
            )?;
            dir.sync_all()
                .map_err(|_| "配对身份目录保存失败".to_string())
        })();
        unsafe {
            libc::unlinkat(dir.as_raw_fd(), name.as_ptr(), 0);
        }
        outcome
    }
}

#[derive(Clone)]
struct Line {
    raw: String,
    section: String,
    key: Option<String>,
    value: Option<String>,
}
#[derive(Clone)]
pub(crate) struct Ini {
    lines: Vec<Line>,
}
impl Ini {
    pub fn parse(bytes: &[u8]) -> Result<Self> {
        let text = std::str::from_utf8(bytes).map_err(|_| "旧客户端 INI 编码无效，未改写")?;
        let mut lines = Vec::new();
        let mut section = "General".to_string();
        for raw in text.split_inclusive('\n') {
            let trimmed = raw.trim();
            let (mut key, mut value) = (None, None);
            if trimmed.starts_with('[') && trimmed.ends_with(']') {
                section = trimmed[1..trimmed.len() - 1].to_string();
            } else if !trimmed.starts_with([';', '#']) {
                if let Some((k, v)) = raw.trim_end_matches(['\r', '\n']).split_once('=') {
                    key = Some(k.trim().into());
                    value = Some(v.trim().into());
                }
            }
            lines.push(Line {
                raw: raw.into(),
                section: section.clone(),
                key,
                value,
            });
        }
        Ok(Self { lines })
    }
    fn raw(&self, section: &str, key: &str) -> Result<Option<&str>> {
        let mut values = self
            .lines
            .iter()
            .filter(|l| l.section == section && l.key.as_deref() == Some(key));
        let value = values.next().and_then(|l| l.value.as_deref());
        check(values.next().is_none(), "已保存身份字段重复，未猜测或覆盖")?;
        Ok(value)
    }
    pub fn string(&self, section: &str, key: &str) -> Result<Option<String>> {
        self.raw(section, key)?
            .map(|v| {
                let text = String::from_utf8(decode(v)?).map_err(|_| "旧客户端字符串编码无效")?;
                Ok(text
                    .strip_prefix("@@")
                    .map_or_else(|| text.clone(), |tail| format!("@{tail}")))
            })
            .transpose()
    }
    fn bytes(&self, section: &str, key: &str) -> Result<Option<Vec<u8>>> {
        self.raw(section, key)?
            .map(|v| {
                let decoded = decode(v)?;
                if decoded.starts_with(b"@ByteArray(") && decoded.ends_with(b")") {
                    Ok(decoded[11..decoded.len() - 1].to_vec())
                } else if decoded.starts_with(b"-----BEGIN ") {
                    Ok(decoded)
                } else {
                    Err("旧客户端证书或私钥编码不支持，未替换".into())
                }
            })
            .transpose()
    }
    fn number(&self, section: &str, key: &str, default: usize) -> Result<usize> {
        match self.string(section, key)? {
            None => Ok(default),
            Some(v) => v.parse().map_err(|_| "旧客户端数字字段无效".into()),
        }
    }
    fn boolean(&self, section: &str, key: &str, default: bool) -> Result<bool> {
        match self.string(section, key)?.as_deref() {
            None => Ok(default),
            Some("true" | "1") => Ok(true),
            Some("false" | "0") => Ok(false),
            _ => Err("旧客户端布尔配置无效".into()),
        }
    }
    fn set(&mut self, section: &str, key: &str, value: String) {
        if let Some(line) = self
            .lines
            .iter_mut()
            .find(|l| l.section == section && l.key.as_deref() == Some(key))
        {
            line.raw = format!("{key}={value}\n");
            line.value = Some(value);
            return;
        }
        // Insert at the end of that section, preserving every unrelated raw line byte for byte.
        let position = self
            .lines
            .iter()
            .rposition(|l| l.section == section)
            .map(|i| i + 1);
        let index = if let Some(i) = position {
            i
        } else {
            if let Some(last) = self.lines.last_mut() {
                if !last.raw.ends_with('\n') {
                    last.raw.push('\n');
                }
            }
            self.lines.push(Line {
                raw: format!("[{section}]\n"),
                section: section.into(),
                key: None,
                value: None,
            });
            self.lines.len()
        };
        if index > 0 && !self.lines[index - 1].raw.ends_with('\n') {
            self.lines[index - 1].raw.push('\n');
        }
        self.lines.insert(
            index,
            Line {
                raw: format!("{key}={value}\n"),
                section: section.into(),
                key: Some(key.into()),
                value: Some(value),
            },
        );
    }
    fn serialize(&self) -> Vec<u8> {
        self.lines
            .iter()
            .flat_map(|l| l.raw.as_bytes().iter().copied())
            .collect()
    }
}
fn decode(text: &str) -> Result<Vec<u8>> {
    let bytes = text.as_bytes();
    let mut out = Vec::new();
    let mut quoted = false;
    let mut index = 0;
    while index < bytes.len() {
        let b = bytes[index];
        index += 1;
        match b {
            b'"' => quoted = !quoted,
            b'\\' => {
                let escaped = *bytes.get(index).ok_or("旧客户端 INI 转义不完整")?;
                index += 1;
                match escaped {
                    b'n' => out.push(b'\n'),
                    b'r' => out.push(b'\r'),
                    b't' => out.push(b'\t'),
                    b'0' => out.push(0),
                    b'a' => out.push(7),
                    b'b' => out.push(8),
                    b'f' => out.push(12),
                    b'v' => out.push(11),
                    b'\\' | b'"' | b'\'' => out.push(escaped),
                    b'x' => {
                        let start = index;
                        let mut value = 0u32;
                        while index < bytes.len()
                            && index - start < 4
                            && bytes[index].is_ascii_hexdigit()
                        {
                            value = value * 16 + (bytes[index] as char).to_digit(16).unwrap();
                            index += 1;
                        }
                        check(index > start, "旧客户端十六进制转义无效")?;
                        if value <= 255 {
                            out.push(value as u8);
                        } else {
                            let c = char::from_u32(value).ok_or("旧客户端 Unicode 转义无效")?;
                            let mut buf = [0; 4];
                            out.extend_from_slice(c.encode_utf8(&mut buf).as_bytes());
                        }
                    }
                    _ => return Err("旧客户端 INI 转义尚不支持，未改写身份".into()),
                }
            }
            b',' if !quoted => return Err("身份字段不能是 INI 字符串列表".into()),
            _ => out.push(b),
        }
    }
    check(!quoted, "旧客户端 INI 引号未结束")?;
    Ok(out)
}
fn encode(value: &str) -> String {
    quoted(&if value.starts_with('@') {
        format!("@{value}")
    } else {
        value.to_owned()
    })
}
fn quoted(value: &str) -> String {
    let mut out = String::from("\"");
    for c in value.chars() {
        match c {
            '\\' => out.push_str("\\\\"),
            '"' => out.push_str("\\\""),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            _ => out.push(c),
        }
    }
    out.push('"');
    out
}
fn encode_bytes(bytes: &[u8]) -> String {
    quoted(&format!("@ByteArray({})", String::from_utf8_lossy(bytes)))
}

#[cfg(test)]
pub(crate) fn temp() -> PathBuf {
    use std::os::unix::fs::DirBuilderExt;
    let root = std::env::temp_dir().join(format!(
        "farloom-controller-{}-{}",
        std::process::id(),
        crypto::hex(&crypto::random::<8>().unwrap())
    ));
    fs::DirBuilder::new().mode(0o700).create(&root).unwrap();
    root
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn legacy_readable_identity_is_secured_without_replacing_any_bytes() {
        use std::os::unix::fs::PermissionsExt;
        let root = temp();
        directory(&root.join(ORG), true).unwrap();
        let path = root.join(ORG).join(FILE);
        let identity = Identity::generate().unwrap();
        let mut ini = Ini::parse(b"[General]\nfuture_option=keep exactly\n").unwrap();
        ini.set("General", "certificate", encode_bytes(&identity.certificate));
        ini.set("General", "key", encode_bytes(&identity.key.0));
        ini.set("General", "uniqueid", encode(&identity.unique_id));
        let bytes = ini.serialize();
        fs::write(&path, &bytes).unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o644)).unwrap();
        let before = fs::metadata(&path).unwrap();
        let loaded = Settings::load(&root).unwrap();
        assert_eq!(loaded.identity(false).unwrap().certificate, identity.certificate);
        assert_eq!(fs::read(&path).unwrap(), bytes);
        assert_eq!(fs::metadata(&path).unwrap().ino(), before.ino());
        assert_eq!(fs::metadata(&path).unwrap().mode() & 0o777, 0o600);
        fs::set_permissions(&path, fs::Permissions::from_mode(0o664)).unwrap();
        assert!(Settings::load(&root).is_err());
        assert_eq!(fs::metadata(&path).unwrap().mode() & 0o777, 0o664);
        fs::remove_dir_all(root).unwrap();
    }
    #[test]
    fn qsettings_bytes_arrays_and_unknown_lines_survive() {
        let raw=b"; keep exact\n[General]\ncertificate=\"@ByteArray(-----BEGIN CERTIFICATE-----\\nTEST\\n-----END CERTIFICATE-----\\n)\"\nfuture=opaque, values\n[hosts]\nsize=1\n1\\uuid=old-id\n1\\opaque=leave-this-alone\n";
        let mut ini = Ini::parse(raw).unwrap();
        assert!(ini
            .bytes("General", "certificate")
            .unwrap()
            .unwrap()
            .starts_with(b"-----BEGIN CERTIFICATE-----\n"));
        ini.set("hosts", "size", "2".into());
        ini.set("hosts", "2\\uuid", encode("new-id"));
        ini.set("General", "at_literal", encode("@ByteArray(name)"));
        assert_eq!(
            ini.string("General", "at_literal").unwrap().as_deref(),
            Some("@ByteArray(name)")
        );
        let text = String::from_utf8(ini.serialize()).unwrap();
        assert!(text.contains("future=opaque, values\n"));
        assert!(text.contains("1\\opaque=leave-this-alone\n"));
        assert_eq!(
            Ini::parse(text.as_bytes())
                .unwrap()
                .string("hosts", "2\\uuid")
                .unwrap()
                .as_deref(),
            Some("new-id")
        );
        assert_eq!(
            decode("\"a\\x4e2d\\n\\\\b\"").unwrap(),
            "a中\n\\b".as_bytes()
        );
    }
    #[test]
    fn no_identity_written_before_success_and_partial_identity_not_replaced() {
        let root = temp();
        let settings = Settings::load(&root).unwrap();
        let identity = settings.identity(true).unwrap();
        identity.validate().unwrap();
        assert!(!root.join(ORG).exists());
        let partial = Settings {
            root: root.join(ORG),
            ini: Ini::parse(b"[General]\nuniqueid=1234\n").unwrap(),
            baseline: None,
        };
        assert!(partial.identity(true).is_err());
        fs::remove_dir_all(root).unwrap();
    }
    #[test]
    fn verified_save_keeps_unknown_fields_and_refuses_cancel_or_stale_baseline() {
        use std::os::unix::fs::OpenOptionsExt;
        let root = temp();
        let dir = directory(&root.join(ORG), true).unwrap().unwrap();
        let file = root.join(ORG).join(FILE);
        let mut initial = fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(0o600)
            .open(&file)
            .unwrap();
        initial
            .write_all(b"[General]\nfuture_option=raw, untouched\n")
            .unwrap();
        initial.sync_all().unwrap();
        let saved = Settings::load(&root).unwrap();
        let identity = saved.identity(true).unwrap();
        let endpoint = Endpoint::parse("127.0.0.1").unwrap();
        let server = ServerInfo {
            uuid: "first".into(),
            name: "Synthetic".into(),
            app_version: "7.1.431.-1".into(),
            gfe_version: String::new(),
            codec: 1,
            current: 0,
            paired: true,
            https: 47984,
        };
        let apps = vec![App {
            id: 1,
            name: "Desktop".into(),
            hdr: false,
            hidden: false,
            direct: false,
        }];
        assert!(saved
            .save_pair(
                &identity,
                &endpoint,
                &server,
                &identity.certificate,
                &apps,
                &AtomicBool::new(true),
                &Mutex::new(())
            )
            .is_err());
        assert_eq!(saved.baseline, read_file(&dir, FILE).unwrap());
        saved
            .save_pair(
                &identity,
                &endpoint,
                &server,
                &identity.certificate,
                &apps,
                &AtomicBool::new(false),
                &Mutex::new(()),
            )
            .unwrap();
        let updated = Settings::load(&root).unwrap();
        assert!(std::str::from_utf8(updated.baseline.as_ref().unwrap())
            .unwrap()
            .contains("future_option=raw, untouched\n"));
        assert_eq!(
            updated.identity(false).unwrap().certificate,
            identity.certificate
        );
        let mut concurrent = updated.baseline.clone().unwrap();
        concurrent.extend_from_slice(b"concurrent_option = keep\n");
        fs::write(&file, &concurrent).unwrap();
        let mut server = server;
        server.uuid = "second".into();
        let endpoint = Endpoint::parse("127.0.0.2").unwrap();
        assert!(updated
            .save_pair(
                &identity,
                &endpoint,
                &server,
                &identity.certificate,
                &apps,
                &AtomicBool::new(false),
                &Mutex::new(())
            )
            .is_err());
        assert_eq!(fs::read(file).unwrap(), concurrent);
        fs::remove_dir_all(root).unwrap();
    }
}
