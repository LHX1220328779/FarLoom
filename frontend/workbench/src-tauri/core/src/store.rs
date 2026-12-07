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
fn check_private(file: &File, strict: bool) -> Result<(), String> {
    let m = file.metadata().map_err(|_| "无法核对配置属性")?;
    if !m.is_file()
        || m.uid() != unsafe { libc::getuid() }
        || m.nlink() != 1
        || m.mode() & if strict { 0o077 } else { 0o022 } != 0
    {
        return Err("配置文件类型、所有者或权限异常，未读取或覆盖".into());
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
    for part in path.components() {
        let name = match part {
            Component::RootDir => continue,
            Component::Normal(name) => name.to_str().ok_or("配置目录编码无效")?,
            _ => return Err("配置目录必须规范化".into()),
        };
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
            Err(_) => return Err("配置目录不可访问或包含符号链接".into()),
        }
    }
    let m = dir.metadata().map_err(|_| "无法核对配置目录")?;
    if m.uid() != unsafe { libc::getuid() } || m.mode() & 0o022 != 0 {
        return Err("配置目录所有者或权限异常".into());
    }
    Ok(Some(dir))
}

fn read(dir: &File, name: &str, limit: u64) -> Result<Option<(Vec<u8>, Stamp)>, String> {
    let mut file = match checked_file(dir, name, libc::O_RDONLY, 0) {
        Ok(file) => file,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(_) => return Err("无法安全读取配置文件".into()),
    };
    // Old version-1 libraries may be 0644. Read these, but every successful
    // mutation writes 0600. Group/other write access and hardlinks are refused.
    check_private(&file, false)?;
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
fn snapshot(dir: Option<&File>) -> Result<Snapshot, String> {
    let Some(dir) = dir else {
        return Ok(empty());
    };
    let Some((bytes, stamp)) = read(dir, NAME, LIMIT)? else {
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
        snapshot(directory(&self.directory, false)?.as_ref())
    }
    pub fn appearance(&self) -> Result<Value, String> {
        let mut prefs = serde_json::json!({"theme":"system","solid":false,"reduceMotion":false,"contrast":false});
        let Some(dir) = directory(&self.directory, false)? else {
            return Ok(prefs);
        };
        let Some((bytes, _)) = read(&dir, "workbench-appearance.ini", 64 * 1024)? else {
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
        check_private(&lock, true)?;
        if unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 {
            return Err("设备库正由其他窗口更新，请刷新后重试".into());
        }
        let matches = || -> Result<(), String> {
            let current = snapshot(Some(&dir))?;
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
            "name":"首次配对设备","address":"100.80.185.94","profile":"balanced",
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
