use serde_json::Value;
use std::{
    ffi::CString,
    fs::{File, OpenOptions},
    io::{Read, Write},
    os::{
        fd::{AsRawFd, FromRawFd},
        unix::fs::{MetadataExt, OpenOptionsExt},
    },
    path::{Component, Path, PathBuf},
    sync::atomic::{AtomicU64, Ordering},
};

const LIMIT: u64 = 512 * 1024;
const NAME: &str = "devices.json";

#[derive(Clone, PartialEq, Eq)]
struct Stamp {
    device: u64,
    inode: u64,
    length: u64,
    seconds: i64,
    nanos: i64,
}
#[derive(Clone)]
pub struct Snapshot {
    pub root: Value,
    bytes: Option<Vec<u8>>,
    stamp: Option<Stamp>,
}
pub struct Store {
    directory: PathBuf,
}

fn cstr(value: &str) -> CString {
    CString::new(value).expect("fixed local filename")
}
fn checked_file(dir: &File, name: &str, flags: i32, mode: u32) -> Result<File, std::io::Error> {
    let name = CString::new(name)
        .map_err(|_| std::io::Error::new(std::io::ErrorKind::InvalidInput, "无效文件名"))?;
    let fd = unsafe {
        libc::openat(
            dir.as_raw_fd(),
            name.as_ptr(),
            flags | libc::O_CLOEXEC | libc::O_NOFOLLOW | libc::O_NONBLOCK,
            mode,
        )
    };
    if fd < 0 {
        Err(std::io::Error::last_os_error())
    } else {
        Ok(unsafe { File::from_raw_fd(fd) })
    }
}
fn permission_recovery(path: &Path, mode: u32, directory: bool) -> String {
    let kind = if directory { "配置目录" } else { "配置文件" };
    let private_mode = if directory { "700" } else { "600" };
    // This advice is only emitted after checking ownership and object type.
    // Quote one exact object; never suggest recursive permission changes.
    let quoted = format!("'{}'", path.to_string_lossy().replace('\'', "'\\''"));
    format!("{kind}「{}」权限为 {:04o}，组或其他用户可写，已拒绝读取或覆盖。确认该对象是你的配置后，仅执行 chmod {private_mode} -- {quoted}；完成后刷新或重新打开远岚重试，原内容不会被替换。", path.display(), mode & 0o7777)
}
fn check_private(file: &File, strict: bool, path: &Path) -> Result<(), String> {
    let m = file.metadata().map_err(|_| format!("无法核对配置文件「{}」的属性", path.display()))?;
    if !m.is_file() {
        return Err(format!("配置对象「{}」不是普通文件，未读取或覆盖；请恢复原普通配置文件后重试。", path.display()));
    }
    if m.uid() != unsafe { libc::getuid() } {
        return Err(format!("配置文件「{}」不属于当前用户，未读取或覆盖；请使用原所属账户，或选择当前用户的私有配置目录。", path.display()));
    }
    if m.nlink() != 1 {
        return Err(format!("配置文件「{}」存在多个硬链接，未读取或覆盖；请核对并恢复独立普通配置文件后重试。", path.display()));
    }
    if m.mode() & 0o022 != 0 {
        return Err(permission_recovery(path, m.mode(), false));
    }
    if strict && m.mode() & 0o077 != 0 && unsafe { libc::fchmod(file.as_raw_fd(), 0o600) } != 0 {
        return Err(format!("无法收紧旧配置锁「{}」权限，请关闭其他窗口后重试。", path.display()));
    }
    Ok(())
}
fn stamp(file: &File) -> Result<Stamp, String> {
    let m = file.metadata().map_err(|_| "无法核对设备库版本")?;
    Ok(Stamp {
        device: m.dev(),
        inode: m.ino(),
        length: m.len(),
        seconds: m.mtime(),
        nanos: m.mtime_nsec(),
    })
}

// Resolve each directory through a held descriptor; no symlink is followed.
// Loading a missing legacy directory is an empty library, not permission to
// create a profile or replace identity files during startup.
fn directory(path: &Path, create: bool) -> Result<Option<File>, String> {
    if !path.is_absolute() {
        return Err("配置目录必须是绝对路径".into());
    }
    let mut dir = OpenOptions::new()
        .read(true)
        .custom_flags(libc::O_DIRECTORY | libc::O_CLOEXEC)
        .open("/")
        .map_err(|_| "无法打开配置目录")?;
    let mut resolved = PathBuf::from("/");
    for part in path.components() {
        let name = match part {
            Component::RootDir => continue,
            Component::Normal(name) => name.to_str().ok_or("配置目录编码无效")?,
            _ => return Err("配置目录必须规范化".into()),
        };
        resolved.push(name);
        match checked_file(&dir, name, libc::O_RDONLY | libc::O_DIRECTORY, 0) {
            Ok(next) => dir = next,
            Err(e) if e.kind() == std::io::ErrorKind::NotFound && create => {
                let name_c = CString::new(name).map_err(|_| "配置目录名无效")?;
                let result = unsafe { libc::mkdirat(dir.as_raw_fd(), name_c.as_ptr(), 0o700) };
                if result != 0
                    && std::io::Error::last_os_error().kind() != std::io::ErrorKind::AlreadyExists
                {
                    return Err("无法创建私有设备库目录".into());
                }
                dir = checked_file(&dir, name, libc::O_RDONLY | libc::O_DIRECTORY, 0)
                    .map_err(|_| "无法安全打开新设备库目录")?;
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
            Err(_) => return Err(format!("配置目录「{}」不可访问、不是目录或包含符号链接，未读取或覆盖；请核对原目录后重试。", resolved.display())),
        }
    }
    let m = dir.metadata().map_err(|_| "无法核对配置目录")?;
    if m.uid() != unsafe { libc::getuid() } {
        return Err(format!("配置目录「{}」不属于当前用户，未读取或覆盖；请使用原所属账户，或选择当前用户的私有配置目录。", path.display()));
    }
    if m.mode() & 0o022 != 0 {
        return Err(permission_recovery(path, m.mode(), true));
    }
    Ok(Some(dir))
}

fn read(dir: &File, root: &Path, name: &str, limit: u64) -> Result<Option<(Vec<u8>, Stamp)>, String> {
    let path = root.join(name);
    let mut file = match checked_file(dir, name, libc::O_RDONLY, 0) {
        Ok(file) => file,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(_) => return Err(format!("无法安全读取配置文件「{}」，请核对访问权限及符号链接；原内容未改动。", path.display())),
    };
    // Old version-1 libraries may be 0644. Read these, but every successful
    // mutation writes 0600. Group/other write access and hardlinks are refused.
    check_private(&file, false, &path)?;
    let before = stamp(&file)?;
    if before.length > limit {
        return Err("配置文件过大".into());
    }
    let mut bytes = Vec::new();
    Read::by_ref(&mut file)
        .take(limit + 1)
        .read_to_end(&mut bytes)
        .map_err(|_| "配置读取失败")?;
    if bytes.len() as u64 > limit || stamp(&file)? != before {
        return Err("配置在读取时发生变化，请刷新".into());
    }
    Ok(Some((bytes, before)))
}
fn empty() -> Snapshot {
    Snapshot {
        root: serde_json::json!({"version":1,"devices":[]}),
        bytes: None,
        stamp: None,
    }
}
fn snapshot(dir: Option<&File>, path: &Path) -> Result<Snapshot, String> {
    let Some(dir) = dir else {
        return Ok(empty());
    };
    let Some((bytes, stamp)) = read(dir, path, NAME, LIMIT)? else {
        return Ok(empty());
    };
    let root = crate::json::object(&bytes)?;
    crate::model::devices(&root)?;
    Ok(Snapshot {
        root,
        bytes: Some(bytes),
        stamp: Some(stamp),
    })
}

struct Temporary<'a> {
    dir: &'a File,
    name: String,
    renamed: bool,
}
impl Drop for Temporary<'_> {
    fn drop(&mut self) {
        if !self.renamed {
            unsafe {
                libc::unlinkat(self.dir.as_raw_fd(), cstr(&self.name).as_ptr(), 0);
            }
        }
    }
}

impl Store {
    pub fn new(directory: PathBuf) -> Self {
        Self { directory }
    }
    pub fn load(&self) -> Result<Snapshot, String> {
        snapshot(directory(&self.directory, false)?.as_ref(), &self.directory)
    }
    pub fn appearance(&self) -> Result<Value, String> {
        let mut prefs = serde_json::json!({"theme":"system","solid":false,"reduceMotion":false,"contrast":false});
        let Some(dir) = directory(&self.directory, false)? else {
            return Ok(prefs);
        };
        let Some((bytes, _)) = read(&dir, &self.directory, "workbench-appearance.ini", 64 * 1024)? else {
            return Ok(prefs);
        };
        let text = std::str::from_utf8(&bytes).map_err(|_| "外观配置编码无效")?;
        let mut general = true;
        for line in text.lines().map(str::trim) {
            if line.starts_with('[') {
                general = line == "[General]";
                continue;
            }
            if !general || line.starts_with([';', '#']) || line.is_empty() {
                continue;
            }
            let Some((key, value)) = line.split_once('=') else {
                continue;
            };
            let value = value.trim();
            match key.trim() {
                "theme" if matches!(value, "system" | "light" | "dark") => {
                    prefs["theme"] = value.into()
                }
                key @ ("solid" | "reduceMotion" | "contrast")
                    if matches!(value, "true" | "false" | "1" | "0") =>
                {
                    prefs[key] = matches!(value, "true" | "1").into()
                }
                _ => {}
            }
        }
        Ok(prefs)
    }

    pub fn save_appearance(&self, expected: &Value, prefs: &Value) -> Result<(), String> {
        let map = prefs.as_object().ok_or("外观配置无效")?;
        if map.len() != 4 || !matches!(prefs["theme"].as_str(), Some("system" | "light" | "dark"))
            || ["solid", "reduceMotion", "contrast"].iter().any(|k| !prefs[*k].is_boolean()) {
            return Err("外观配置字段无效".into());
        }
        let dir = directory(&self.directory, true)?.ok_or("外观配置目录缺失")?;
        let lock = checked_file(&dir, "workbench-appearance.lock", libc::O_RDWR | libc::O_CREAT, 0o600)
            .map_err(|_| "无法取得外观配置锁")?;
        check_private(&lock, true, &self.directory.join("workbench-appearance.lock"))?;
        if unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 { return Err("外观设置正由其他窗口更新，请重试".into()); }
        let before = read(&dir, &self.directory, "workbench-appearance.ini", 64 * 1024)?;
        if &self.appearance()? != expected { return Err("外观设置已由其他窗口改变，请重新打开设置".into()); }
        let original = before.as_ref().map(|v| v.0.as_slice()).unwrap_or(b"");
        let original = std::str::from_utf8(original).map_err(|_| "外观配置编码无效")?;
        let settings = format!("theme={}\nsolid={}\nreduceMotion={}\ncontrast={}\n",
            prefs["theme"].as_str().unwrap(),prefs["solid"],prefs["reduceMotion"],prefs["contrast"]);
        let mut text = String::new();
        let mut general = true;
        let mut inserted = false;
        for line in original.split_inclusive('\n') {
            let trimmed = line.trim();
            if trimmed.starts_with('[') {
                general = trimmed == "[General]";
                if general && !inserted {
                    text.push_str(line);
                    if !line.ends_with('\n') { text.push('\n'); }
                    text.push_str(&settings);
                    inserted = true;
                    continue;
                }
            }
            let known = general && trimmed.split_once('=').is_some_and(|(key,_)| ["theme","solid","reduceMotion","contrast"].contains(&key.trim()));
            if !known { text.push_str(line); }
        }
        if !inserted { text = format!("[General]\n{settings}{text}"); }
        if text.len() > 64 * 1024 { return Err("外观配置过大，未保存".into()); }
        static SERIAL: AtomicU64 = AtomicU64::new(0);
        let name = format!(".appearance-{}-{}.tmp",std::process::id(),SERIAL.fetch_add(1,Ordering::Relaxed));
        let mut output = checked_file(&dir, &name, libc::O_WRONLY | libc::O_CREAT | libc::O_EXCL, 0o600).map_err(|_| "无法准备外观配置")?;
        let mut temporary = Temporary { dir:&dir, name, renamed:false };
        output.write_all(text.as_bytes()).and_then(|_|output.sync_all()).map_err(|_| "外观设置保存失败，原配置保留")?;
        if read(&dir, &self.directory, "workbench-appearance.ini", 64 * 1024)? != before { return Err("外观配置在保存时改变，未覆盖".into()); }
        if unsafe { libc::renameat(dir.as_raw_fd(),cstr(&temporary.name).as_ptr(),dir.as_raw_fd(),cstr("workbench-appearance.ini").as_ptr()) } != 0 {
            return Err("外观配置替换失败，原配置保留".into());
        }
        temporary.renamed = true;
        dir.sync_all().map_err(|_| "外观设置已写入，请重新读取确认".into())
    }

    pub fn commit(&self, expected: &Snapshot, mut next: Value) -> Result<Snapshot, String> {
        next["version"] = 2.into();
        crate::model::devices(&next)?;
        let mut bytes = serde_json::to_vec_pretty(&next).map_err(|_| "无法序列化设备库")?;
        bytes.push(b'\n');
        if bytes.len() as u64 > LIMIT {
            return Err("设备库过大，未保存".into());
        }
        let dir =
            directory(&self.directory, expected.bytes.is_none())?.ok_or("设备库已移除，请刷新")?;
        let lock = checked_file(
            &dir,
            "devices.json.lock",
            libc::O_RDWR | libc::O_CREAT,
            0o600,
        )
        .map_err(|_| "无法取得设备库锁")?;
        check_private(&lock, true, &self.directory.join("devices.json.lock"))?;
        if unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 {
            return Err("设备库正由其他窗口更新，请刷新后重试".into());
        }
        let matches = || -> Result<(), String> {
            let current = snapshot(Some(&dir), &self.directory)?;
            if current.bytes != expected.bytes || current.stamp != expected.stamp {
                return Err("设备库已在其他窗口改变，请取消修改并刷新后重试".into());
            }
            Ok(())
        };
        matches()?;
        static SEQUENCE: AtomicU64 = AtomicU64::new(0);
        let name = format!(
            ".devices-{}-{}.tmp",
            std::process::id(),
            SEQUENCE.fetch_add(1, Ordering::Relaxed)
        );
        let mut output = checked_file(
            &dir,
            &name,
            libc::O_WRONLY | libc::O_CREAT | libc::O_EXCL,
            0o600,
        )
        .map_err(|_| "无法创建设备库临时文件")?;
        let mut temporary = Temporary {
            dir: &dir,
            name,
            renamed: false,
        };
        output
            .write_all(&bytes)
            .and_then(|_| output.sync_all())
            .map_err(|_| "设备库写入失败，原记录已保留")?;
        matches()?;
        if unsafe {
            libc::renameat(
                dir.as_raw_fd(),
                cstr(&temporary.name).as_ptr(),
                dir.as_raw_fd(),
                cstr(NAME).as_ptr(),
            )
        } != 0
        {
            return Err("设备库替换失败，原记录已保留".into());
        }
        temporary.renamed = true;
        dir.sync_all()
            .map_err(|_| "设备库已写入但目录同步失败，请重新读取确认")?;
        // Return the descriptor's own stamp; do not trust a subsequent path read.
        Ok(Snapshot {
            root: next,
            bytes: Some(bytes),
            stamp: Some(stamp(&output)?),
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn first_commit_creates_private_library_and_rejects_an_old_empty_snapshot() {
        let base = std::env::temp_dir().join(format!("farloom-first-save-{}", std::process::id()));
        std::fs::create_dir(&base).unwrap();
        let path = base.join("config/farloom");
        let store = Store::new(path.clone());
        let initial = store.load().unwrap();
        assert!(!path.exists());
        let first = serde_json::json!({"version":1,"devices":[{
            "name":"首次配对设备","address":"192.168.2.94","profile":"balanced",
            "native_host_uuid":"approved-host-identity"}]});
        store.commit(&initial, first).unwrap();
        assert_eq!(std::fs::metadata(&path).unwrap().mode() & 0o777, 0o700);
        assert_eq!(
            std::fs::metadata(path.join(NAME)).unwrap().mode() & 0o777,
            0o600
        );
        let bytes = std::fs::read(path.join(NAME)).unwrap();
        assert!(store
            .commit(&initial, serde_json::json!({"version":1,"devices":[]}))
            .is_err());
        assert_eq!(std::fs::read(path.join(NAME)).unwrap(), bytes);
        assert_eq!(
            store.load().unwrap().root["devices"][0]["native_host_uuid"],
            "approved-host-identity"
        );
        std::fs::remove_dir_all(base).unwrap();
    }
}
