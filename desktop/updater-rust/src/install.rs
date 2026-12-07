//! Privileged half: only a signed, newer FarLoom amd64 package is passed to apt.
//! User-controlled bytes are copied into a root-only directory and rechecked.
use crate::{manifest, storage, system, Result};
use std::{
    fs::{File, OpenOptions},
    io::{Read, Write},
    os::{fd::AsRawFd, unix::fs::OpenOptionsExt},
    path::{Path, PathBuf},
    process::Stdio,
};

pub fn install(bundle: &Path, uid: u32) -> Result<String> {
    if unsafe { libc::geteuid() } != 0 || uid == 0 {
        return Err("需要当前桌面用户的系统安装授权".into());
    }
    let config = storage::config(Path::new("/opt/farloom"))?;
    let source = storage::directory(bundle, uid, false)?;
    let manifest_bytes = storage::read(&source, "desktop-update.json", uid, 65536)?;
    let signature = storage::read(&source, "desktop-update.json.sig", uid, 64)?;
    let tag = manifest::tag_from_manifest(&manifest_bytes, &config)?;
    let release = manifest::parse(manifest_bytes, signature, &config, &tag)?;
    // Scope and signature are verified before root copies any package bytes.
    let mut package = storage::open(&source, "update.deb", uid)?;
    if !manifest::newer(&release.version, &system::installed_version()?)? {
        return Err("系统已安装同版或更新版本，未降级".into());
    }
    let stage = storage::root_stage()?;
    struct Stage(PathBuf);
    impl Drop for Stage {
        fn drop(&mut self) {
            for name in ["update.deb", "apt.log"] {
                let _ = std::fs::remove_file(self.0.join(name));
            }
            let _ = std::fs::remove_dir(&self.0);
        }
    }
    let _stage = Stage(stage.clone());
    let lock = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
        .open("/var/cache/farloom-updates/install.lock")
        .map_err(|_| "无法取得系统更新锁")?;
    if unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 {
        return Err("另一次安装正在进行，请等待完成".into());
    }
    let path = stage.join("update.deb");
    let mut target = OpenOptions::new()
        .read(true)
        .write(true)
        .create_new(true)
        .mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_CLOEXEC)
        .open(&path)
        .map_err(|_| "无法创建系统更新文件")?;
    let copied = std::io::copy(
        &mut Read::by_ref(&mut package).take(release.bytes + 1),
        &mut target,
    )
    .map_err(|_| "无法复制更新包")?;
    if copied != release.bytes {
        return Err("系统暂存包长度不匹配".into());
    }
    target
        .flush()
        .and_then(|_| target.sync_all())
        .map_err(|_| "系统暂存包同步失败")?;
    storage::verify_package(&mut target, &release)?;
    system::package_fields(&path, &release.version)?;
    // Check after taking our own lock as well. Apt/dpkg retain their own locks.
    if !manifest::newer(&release.version, &system::installed_version()?)? {
        return Err("系统版本已改变，未继续安装".into());
    }
    let log = File::create(stage.join("apt.log")).map_err(|_| "无法创建系统安装记录")?;
    let mut cmd = system::command("/usr/bin/apt-get");
    cmd.env_clear()
        .env("PATH", "/usr/sbin:/usr/bin:/sbin:/bin")
        .env("HOME", "/root")
        .env("LC_ALL", "C.UTF-8")
        .env("DEBIAN_FRONTEND", "noninteractive")
        .args([
            "-o",
            "Dpkg::Options::=--force-confold",
            "install",
            "--no-remove",
            "--no-install-recommends",
            "-y",
            "--",
        ])
        .arg(&path)
        .stdin(Stdio::null())
        .stdout(log.try_clone().map_err(|_| "无法记录系统安装")?)
        .stderr(log);
    // Never kill apt on a UI timeout; the system owns its package transaction.
    let status = cmd.status().map_err(|_| "无法启动系统包安装")?;
    if !status.success() {
        return Err("系统包管理器未完成安装，请检查包管理器状态后重试".into());
    }
    let installed = system::installed_version()?;
    if installed != release.version {
        return Err("系统未确认目标版本安装成功".into());
    }
    Ok(installed)
}
