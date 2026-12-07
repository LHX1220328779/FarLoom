use crate::Result;
use std::{
    io::Read,
    os::{fd::AsRawFd, unix::process::CommandExt},
    process::{Command, Stdio},
    time::{Duration, Instant},
};

pub fn command(program: &str) -> Command {
    let mut cmd = Command::new(program);
    cmd.env_clear()
        .env("PATH", "/usr/sbin:/usr/bin:/sbin:/bin")
        .env("LC_ALL", "C.UTF-8");
    if program == "/usr/bin/pkexec" {
        for name in [
            "DISPLAY",
            "XAUTHORITY",
            "XDG_RUNTIME_DIR",
            "DBUS_SESSION_BUS_ADDRESS",
        ] {
            if let Some(value) = std::env::var_os(name) {
                cmd.env(name, value);
            }
        }
    }
    cmd
}
pub fn run(
    program: &str,
    args: &[&str],
    limit: usize,
    timeout: Duration,
) -> Result<(i32, Vec<u8>)> {
    let mut cmd = command(program);
    cmd.args(args)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());
    unsafe {
        cmd.pre_exec(|| {
            if libc::setsid() < 0 {
                Err(std::io::Error::last_os_error())
            } else {
                Ok(())
            }
        });
    }
    let mut child = cmd.spawn().map_err(|_| "无法启动系统软件包工具")?;
    let mut pipe = child.stdout.take().unwrap();
    let fd = pipe.as_raw_fd();
    unsafe {
        libc::fcntl(
            fd,
            libc::F_SETFL,
            libc::fcntl(fd, libc::F_GETFL) | libc::O_NONBLOCK,
        );
    }
    let mut bytes = Vec::new();
    let mut part = [0; 4096];
    let start = Instant::now();
    let result = (|| loop {
        loop {
            match pipe.read(&mut part) {
                Ok(0) => break,
                Ok(n) => {
                    bytes.extend_from_slice(&part[..n]);
                    if bytes.len() > limit {
                        return Err("系统工具响应过大".into());
                    }
                }
                Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => break,
                Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                Err(_) => return Err("无法读取系统工具结果".into()),
            }
        }
        if let Some(status) = child.try_wait().map_err(|_| "无法收取系统工具结果")? {
            loop {
                match pipe.read(&mut part) {
                    Ok(0) => break,
                    Ok(n) => {
                        bytes.extend_from_slice(&part[..n]);
                        if bytes.len() > limit {
                            return Err("系统工具响应过大".into());
                        }
                    }
                    Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                    Err(_) => return Err("系统工具响应未完整收取".into()),
                }
            }
            return Ok((status.code().unwrap_or(-1), bytes));
        }
        if start.elapsed() > timeout {
            return Err("系统工具响应超时".into());
        }
        std::thread::sleep(Duration::from_millis(10));
    })();
    if child.try_wait().ok().flatten().is_none() {
        unsafe {
            libc::kill(-(child.id() as i32), libc::SIGKILL);
        }
        let _ = child.wait();
    }
    result
}
pub fn package_fields(path: &std::path::Path, version: &str) -> Result<()> {
    let (code, bytes) = run(
        "/usr/bin/dpkg-deb",
        &[
            "--field",
            path.to_str().ok_or("安装路径编码无效")?,
            "Package",
            "Version",
            "Architecture",
        ],
        4096,
        Duration::from_secs(15),
    )?;
    if code != 0
        || bytes
            != format!("Package: farloom\nVersion: {version}\nArchitecture: amd64\n").as_bytes()
    {
        return Err("安装包名称、架构或版本不匹配".into());
    }
    Ok(())
}
pub fn installed_version() -> Result<String> {
    let (code, bytes) = run(
        "/usr/bin/dpkg-query",
        &[
            "-W",
            "-f=${Status}\n${Version}\n${Architecture}\n",
            "farloom",
        ],
        4096,
        Duration::from_secs(5),
    )?;
    let text = std::str::from_utf8(&bytes).map_err(|_| "系统版本编码无效")?;
    let lines: Vec<_> = text.lines().collect();
    if code != 0 || lines.len() != 3 || lines[0] != "install ok installed" || lines[2] != "amd64" {
        return Err("远岚尚未由系统正确安装".into());
    }
    crate::manifest::validate_version(lines[1])?;
    Ok(lines[1].into())
}
