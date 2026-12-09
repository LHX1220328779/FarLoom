//! Device registration only. Login tokens, authorization codes and TLS keys
//! are never written. Registration is persisted independently of account login.
use super::account_provider::token;
use serde_json::json;
use std::{
    ffi::CString,
    fs::File,
    io::{Read, Write},
    os::{
        fd::{AsRawFd, FromRawFd},
        unix::fs::MetadataExt,
    },
    path::{Component, PathBuf},
};
const NAME: &str = "account-identity.json";
pub struct IdentityStore {
    directory: PathBuf,
    scope: String,
    baseline: Option<Vec<u8>>,
}
fn c(s: &str) -> CString {
    CString::new(s).unwrap()
}
fn open(dir: &File, name: &str, flags: i32) -> Result<File, String> {
    let fd = unsafe {
        libc::openat(
            dir.as_raw_fd(),
            c(name).as_ptr(),
            flags | libc::O_NOFOLLOW | libc::O_CLOEXEC | libc::O_NONBLOCK,
            0o600,
        )
    };
    if fd < 0 {
        return Err("无法安全读取账号身份".into());
    }
    Ok(unsafe { File::from_raw_fd(fd) })
}
impl IdentityStore {
    pub fn new(directory: PathBuf, scope: String) -> Self {
        Self {
            directory,
            scope,
            baseline: None,
        }
    }
    fn directory(&self, create: bool) -> Result<Option<File>, String> {
        if !self.directory.is_absolute() {
            return Err("账号身份路径无效".into());
        }
        let mut dir = File::open("/").map_err(|_| "无法读取账号配置根目录")?;
        for part in self.directory.components() {
            let Component::Normal(name) = part else {
                if part == Component::RootDir {
                    continue;
                }
                return Err("账号配置路径不规范".into());
            };
            let name = CString::new(name.as_encoded_bytes()).map_err(|_| "账号配置路径无效")?;
            let mut fd = unsafe {
                libc::openat(
                    dir.as_raw_fd(),
                    name.as_ptr(),
                    libc::O_RDONLY | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC,
                )
            };
            if fd < 0 && std::io::Error::last_os_error().kind() == std::io::ErrorKind::NotFound {
                if !create {
                    return Ok(None);
                }
                if unsafe { libc::mkdirat(dir.as_raw_fd(), name.as_ptr(), 0o700) } != 0 {
                    return Err("无法创建私有账号目录".into());
                }
                fd = unsafe {
                    libc::openat(
                        dir.as_raw_fd(),
                        name.as_ptr(),
                        libc::O_RDONLY | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC,
                    )
                };
            }
            if fd < 0 {
                return Err("账号目录包含链接或无法读取".into());
            }
            dir = unsafe { File::from_raw_fd(fd) };
        }
        let meta = dir.metadata().map_err(|_| "无法核实账号目录")?;
        if meta.uid() != unsafe { libc::getuid() } || meta.mode() & 0o022 != 0 {
            return Err("账号目录权限不安全".into());
        }
        Ok(Some(dir))
    }
    fn bytes(dir: &File) -> Result<Option<Vec<u8>>, String> {
        let fd = unsafe {
            libc::openat(
                dir.as_raw_fd(),
                c(NAME).as_ptr(),
                libc::O_RDONLY | libc::O_NOFOLLOW | libc::O_CLOEXEC | libc::O_NONBLOCK,
            )
        };
        if fd < 0 {
            return if std::io::Error::last_os_error().kind() == std::io::ErrorKind::NotFound {
                Ok(None)
            } else {
                Err("账号身份不可读取".into())
            };
        }
        let mut file = unsafe { File::from_raw_fd(fd) };
        let meta = file.metadata().map_err(|_| "账号身份不可核实")?;
        if !meta.is_file()
            || meta.nlink() != 1
            || meta.uid() != unsafe { libc::getuid() }
            || meta.mode() & 0o077 != 0
            || meta.len() > 4096
        {
            return Err("账号身份权限或大小无效".into());
        }
        let mut bytes = Vec::new();
        std::io::Read::by_ref(&mut file)
            .take(4097)
            .read_to_end(&mut bytes)
            .map_err(|_| "账号身份读取失败")?;
        if bytes.len() > 4096 {
            return Err("账号身份过大".into());
        }
        Ok(Some(bytes))
    }
    pub fn load(&mut self) -> Result<Option<(String, String)>, String> {
        self.baseline = match self.directory(false)? {
            Some(dir) => Self::bytes(&dir)?,
            None => None,
        };
        let Some(bytes) = &self.baseline else {
            return Ok(None);
        };
        let value = crate::json::object(bytes)?;
        let id = value["id"]
            .as_str()
            .filter(|s| s.len() == 9 && s.bytes().all(|c| c.is_ascii_digit()))
            .ok_or("账号设备号无效")?;
        let credential = value["credential"]
            .as_str()
            .filter(|s| token(s))
            .ok_or("账号设备凭据无效")?;
        if value["version"] != 1 || value["provider"] != self.scope {
            return Err("账号身份属于其他提供者，未替换身份".into());
        }
        Ok(Some((id.into(), credential.into())))
    }
    pub fn commit(&mut self, id: &str, credential: &str) -> Result<(), String> {
        let bytes = serde_json::to_vec(
            &json!({"version":1,"provider":self.scope,"id":id,"credential":credential}),
        )
        .map_err(|_| "账号身份编码失败")?;
        let dir = self.directory(true)?.ok_or("账号目录缺失")?;
        let lock = open(&dir, "account-identity.lock", libc::O_RDWR | libc::O_CREAT)?;
        let meta = lock.metadata().map_err(|_| "账号身份锁不可核实")?;
        if !meta.is_file()
            || meta.nlink() != 1
            || meta.uid() != unsafe { libc::getuid() }
            || meta.mode() & 0o077 != 0
            || unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0
        {
            return Err("账号身份正在更改".into());
        }
        if Self::bytes(&dir)? != self.baseline {
            return Err("账号身份已在其他窗口更改，未覆盖".into());
        }
        if self.baseline.as_ref() == Some(&bytes) {
            return Ok(());
        }
        let name = format!(".account-identity-{}.tmp", std::process::id());
        let mut file = open(&dir, &name, libc::O_WRONLY | libc::O_CREAT | libc::O_EXCL)?;
        let result = (|| {
            file.write_all(&bytes)
                .and_then(|_| file.sync_all())
                .map_err(|_| "账号身份保存失败")?;
            if Self::bytes(&dir)? != self.baseline {
                return Err("账号身份已改变，未覆盖".into());
            }
            if unsafe {
                libc::renameat(
                    dir.as_raw_fd(),
                    c(&name).as_ptr(),
                    dir.as_raw_fd(),
                    c(NAME).as_ptr(),
                )
            } != 0
            {
                return Err("账号身份替换失败".into());
            }
            dir.sync_all().map_err(|_| "账号身份同步未确认")?;
            Ok(())
        })();
        if result.is_err() {
            unsafe { libc::unlinkat(dir.as_raw_fd(), c(&name).as_ptr(), 0) };
        }
        if result.is_ok() {
            self.baseline = Some(bytes);
        }
        result
    }
}
