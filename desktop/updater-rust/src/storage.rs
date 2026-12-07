use crate::{
    crypto,
    manifest::{self, Config, Release},
    system, Result,
};
use std::{
    ffi::CString,
    fs::{File, OpenOptions},
    io::{Read, Seek, SeekFrom, Write},
    os::{
        fd::{AsRawFd, FromRawFd},
        unix::fs::{DirBuilderExt, MetadataExt, OpenOptionsExt},
    },
    path::{Component, Path, PathBuf},
};

pub fn directory(path: &Path, owner: u32, create: bool) -> Result<File> {
    if !path.is_absolute() {
        return Err("更新目录不是绝对路径".into());
    }
    let mut dir = File::open("/").map_err(|_| "无法打开更新目录")?;
    for part in path.components() {
        let name = match part {
            Component::RootDir => continue,
            Component::Normal(v) => v.to_str().ok_or("目录编码无效")?,
            _ => return Err("更新目录路径无效".into()),
        };
        let name = CString::new(name).map_err(|_| "目录无效")?;
        let open = || unsafe {
            libc::openat(
                dir.as_raw_fd(),
                name.as_ptr(),
                libc::O_RDONLY | libc::O_DIRECTORY | libc::O_NOFOLLOW | libc::O_CLOEXEC,
            )
        };
        let mut fd = open();
        if fd < 0
            && create
            && std::io::Error::last_os_error().kind() == std::io::ErrorKind::NotFound
        {
            if unsafe { libc::mkdirat(dir.as_raw_fd(), name.as_ptr(), 0o700) } != 0 {
                return Err("无法创建私有更新目录".into());
            }
            fd = open();
        }
        if fd < 0 {
            return Err("更新目录缺失或包含符号链接".into());
        }
        dir = unsafe { File::from_raw_fd(fd) };
    }
    let m = dir.metadata().map_err(|_| "无法核对更新目录")?;
    if m.uid() != owner || m.mode() & 0o022 != 0 {
        return Err("更新目录所有者或权限异常".into());
    }
    Ok(dir)
}
pub fn open(dir: &File, name: &str, owner: u32) -> Result<File> {
    let name = CString::new(name).map_err(|_| "文件名无效")?;
    let fd = unsafe {
        libc::openat(
            dir.as_raw_fd(),
            name.as_ptr(),
            libc::O_RDONLY | libc::O_CLOEXEC | libc::O_NOFOLLOW | libc::O_NONBLOCK,
        )
    };
    if fd < 0 {
        return Err("更新文件不可安全读取".into());
    }
    let file = unsafe { File::from_raw_fd(fd) };
    let m = file.metadata().map_err(|_| "更新文件属性无效")?;
    if !m.is_file() || m.uid() != owner || m.nlink() != 1 || m.mode() & 0o022 != 0 {
        return Err("更新文件所有者或类型异常".into());
    }
    Ok(file)
}
pub fn read(dir: &File, name: &str, owner: u32, max: u64) -> Result<Vec<u8>> {
    let file = open(dir, name, owner)?;
    let mut bytes = Vec::new();
    file.take(max + 1)
        .read_to_end(&mut bytes)
        .map_err(|_| "无法读取更新记录")?;
    if bytes.len() as u64 > max {
        return Err("更新记录过大".into());
    }
    Ok(bytes)
}
pub fn config(runtime: &Path) -> Result<Config> {
    let dir = directory(runtime, 0, false)?;
    Config::parse(&read(&dir, "release.json", 0, 65536)?)
}
pub struct Bundle {
    pub path: PathBuf,
}
impl Bundle {
    pub fn create(cache: &Path) -> Result<Self> {
        let root = directory(cache, unsafe { libc::getuid() }, true)?;
        let mut random = [0u8; 16];
        if unsafe { libc::getrandom(random.as_mut_ptr().cast(), 16, 0) } != 16 {
            return Err("无法创建私有更新标识".into());
        }
        let name = format!(
            "download-{}",
            random
                .iter()
                .map(|b| format!("{b:02x}"))
                .collect::<String>()
        );
        let c = CString::new(name.as_str()).unwrap();
        if unsafe { libc::mkdirat(root.as_raw_fd(), c.as_ptr(), 0o700) } != 0 {
            return Err("无法创建下载临时目录".into());
        }
        Ok(Self {
            path: cache.join(name),
        })
    }
    pub fn write(&self, name: &str, bytes: &[u8]) -> Result<()> {
        let mut file = self.new_file(name)?;
        file.write_all(bytes)
            .and_then(|_| file.sync_all())
            .map_err(|_| "无法保存签名更新记录".into())
    }
    pub fn new_file(&self, name: &str) -> Result<File> {
        OpenOptions::new()
            .write(true)
            .create_new(true)
            .mode(0o600)
            .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
            .open(self.path.join(name))
            .map_err(|_| "无法创建更新文件".into())
    }
    pub fn verify(&self, config: &Config) -> Result<Release> {
        let uid = unsafe { libc::getuid() };
        let dir = directory(&self.path, uid, false)?;
        let bytes = read(&dir, "desktop-update.json", uid, 65536)?;
        let signature = read(&dir, "desktop-update.json.sig", uid, 64)?;
        let tag = manifest::tag_from_manifest(&bytes, config)?;
        let release = manifest::parse(bytes, signature, config, &tag)?;
        let mut file = open(&dir, "update.deb", uid)?;
        verify_package(&mut file, &release)?;
        system::package_fields(&self.path.join("update.deb"), &release.version)?;
        Ok(release)
    }
}
impl Drop for Bundle {
    fn drop(&mut self) {
        // Remove only fixed, owned names; never recursively follow a replacement tree.
        for name in [
            "desktop-update.json",
            "desktop-update.json.sig",
            "update.part",
            "update.deb",
        ] {
            let _ = std::fs::remove_file(self.path.join(name));
        }
        let _ = std::fs::remove_dir(&self.path);
    }
}
pub fn verify_package(file: &mut File, release: &Release) -> Result<()> {
    file.seek(SeekFrom::Start(0))
        .map_err(|_| "无法读取更新文件")?;
    let before = file.metadata().map_err(|_| "更新文件状态无效")?;
    let (size, hash) = crypto::hash(file)?;
    let after = file.metadata().map_err(|_| "更新文件状态无效")?;
    if size != release.bytes
        || hash != release.sha256
        || before.len() != after.len()
        || before.mtime() != after.mtime()
        || before.mtime_nsec() != after.mtime_nsec()
    {
        return Err("更新文件长度或SHA256校验失败，未安装".into());
    }
    Ok(())
}
pub fn root_stage() -> Result<PathBuf> {
    let root = Path::new("/var/cache/farloom-updates");
    let _ = std::fs::DirBuilder::new().mode(0o700).create(root);
    directory(root, 0, false)?;
    let mut random = [0; 16];
    if unsafe { libc::getrandom(random.as_mut_ptr().cast(), 16, 0) } != 16 {
        return Err("无法创建系统安装临时目录".into());
    }
    let stage = root.join(format!(
        "install-{}",
        random
            .iter()
            .map(|b| format!("{b:02x}"))
            .collect::<String>()
    ));
    std::fs::DirBuilder::new()
        .mode(0o700)
        .create(&stage)
        .map_err(|_| "无法创建系统安装临时目录")?;
    Ok(stage)
}
