use crate::{ensure, Result};
use serde_json::{json, Value};
use std::io::Read;
use std::os::fd::AsRawFd;
use std::os::unix::process::{CommandExt, ExitStatusExt};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

pub(crate) struct OwnedChild {
    child: Child,
    stop_at: Option<Instant>,
    forced: bool,
    reaped: bool,
}
impl OwnedChild {
    pub fn spawn(command: &mut Command) -> Result<Self> {
        let parent = unsafe { libc::getpid() };
        // Only async-signal-safe syscalls after fork. No shell, Qt supervisor or setpriv subprocess.
        unsafe {
            command.pre_exec(move || {
                libc::umask(0o077);
                if libc::setsid() < 0
                    || libc::prctl(libc::PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0
                    || libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGTERM, 0, 0, 0) < 0
                    || libc::getppid() != parent
                {
                    return Err(std::io::Error::last_os_error());
                }
                Ok(())
            });
        }
        let child = command.spawn().map_err(|_| "无法启动本机原生组件")?;
        Ok(Self {
            child,
            stop_at: None,
            forced: false,
            reaped: false,
        })
    }
    pub fn id(&self) -> u32 {
        self.child.id()
    }
    fn signal(&self, signal: i32) -> Result<()> {
        // The unreaped direct child anchors the process group ID; never find a PID by name.
        let rc = unsafe { libc::kill(-(self.child.id() as i32), signal) };
        ensure(
            rc == 0 || std::io::Error::last_os_error().raw_os_error() == Some(libc::ESRCH),
            "无法停止本轮拥有的子进程",
        )
    }
    pub fn request_stop(&mut self) -> Result<()> {
        if self.stop_at.is_none() {
            self.signal(libc::SIGTERM)?;
            self.stop_at = Some(Instant::now());
        }
        Ok(())
    }
    pub fn poll(&mut self) -> Result<Option<Value>> {
        ensure(!self.reaped, "子进程退出结果已收取")?;
        let mut info: libc::siginfo_t = unsafe { std::mem::zeroed() };
        let rc = unsafe {
            libc::waitid(
                libc::P_PID,
                self.child.id(),
                &mut info,
                libc::WEXITED | libc::WNOHANG | libc::WNOWAIT,
            )
        };
        if rc < 0 && std::io::Error::last_os_error().kind() == std::io::ErrorKind::Interrupted {
            return Ok(None);
        }
        ensure(rc == 0, "无法收取 owned 子进程退出状态，未释放所有权")?;
        if unsafe { info.si_pid() } == self.child.id() as i32 {
            // Kill residual members while the leader is still an unreaped child, avoiding PID reuse.
            self.signal(libc::SIGKILL)?;
            let status = self.child.wait().map_err(|_| "无法收取原生组件退出结果")?;
            self.reaped = true;
            return Ok(Some(
                json!({"code":status.code(), "signal":status.signal(), "success":status.success(),
                "requested":self.stop_at.is_some(), "forced":self.forced}),
            ));
        }
        if self
            .stop_at
            .is_some_and(|t| t.elapsed() >= Duration::from_secs(5))
            && !self.forced
        {
            self.signal(libc::SIGKILL)?;
            self.forced = true;
        }
        Ok(None)
    }
}
impl Drop for OwnedChild {
    fn drop(&mut self) {
        if !self.reaped {
            // Engine normally keeps this object until poll reaps it. The exceptional drop path
            // still targets only its unreaped child and closes the zombie, never an external host.
            let _ = self.signal(libc::SIGKILL);
            let _ = self.child.wait();
        }
    }
}

pub(crate) fn display_query(cancel: &AtomicBool) -> Result<Vec<u8>> {
    let mut command = Command::new("/usr/bin/xrandr");
    command
        .arg("--query")
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());
    for key in ["LD_PRELOAD", "LD_AUDIT", "LD_LIBRARY_PATH"] {
        command.env_remove(key);
    }
    let mut child = OwnedChild::spawn(&mut command)?;
    let mut pipe = child.child.stdout.take().ok_or("无法读取屏幕信息")?;
    ensure(
        unsafe { libc::fcntl(pipe.as_raw_fd(), libc::F_SETFL, libc::O_NONBLOCK) } == 0,
        "无法配置屏幕信息读取",
    )?;
    let began = Instant::now();
    let mut bytes = Vec::new();
    let mut failure = None;
    loop {
        if failure.is_none()
            && (cancel.load(Ordering::Acquire) || began.elapsed() > Duration::from_secs(5))
        {
            failure = Some("屏幕检查已取消或超时");
            child.request_stop()?;
        }
        let mut chunk = [0; 4096];
        loop {
            match pipe.read(&mut chunk) {
                Ok(0) => break,
                Ok(n) => {
                    if failure.is_none() {
                        bytes.extend_from_slice(&chunk[..n]);
                    }
                    if bytes.len() > 128 * 1024 && failure.is_none() {
                        failure = Some("屏幕信息过大");
                        child.request_stop()?;
                    }
                }
                Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => break,
                Err(_) => {
                    failure = Some("无法读取完整屏幕信息");
                    child.request_stop()?;
                    break;
                }
            }
        }
        if let Some(exit) = child.poll()? {
            if let Some(message) = failure {
                return Err(message.into());
            }
            ensure(exit["success"] == true, "本机屏幕检查失败")?;
            // Read the remaining bytes after exit before returning, still with the same bound.
            let mut tail = Vec::new();
            pipe.take(128 * 1024 + 1)
                .read_to_end(&mut tail)
                .map_err(|_| "屏幕响应不完整")?;
            bytes.extend_from_slice(&tail);
            ensure(bytes.len() <= 128 * 1024, "屏幕信息过大")?;
            return Ok(bytes);
        }
        std::thread::sleep(Duration::from_millis(20));
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn reaps_real_exit_and_never_stops_unowned_process() {
        let mut other = Command::new("/usr/bin/sleep").arg("5").spawn().unwrap();
        let mut child = OwnedChild::spawn(Command::new("/usr/bin/sleep").arg("5")).unwrap();
        child.request_stop().unwrap();
        let deadline = Instant::now() + Duration::from_secs(2);
        let result = loop {
            if let Some(exit) = child.poll().unwrap() {
                break exit;
            }
            assert!(Instant::now() < deadline);
            std::thread::sleep(Duration::from_millis(10));
        };
        assert_eq!(result["signal"], libc::SIGTERM);
        assert_eq!(result["requested"], true);
        assert_eq!(result["forced"], false);
        assert!(other.try_wait().unwrap().is_none());
        other.kill().unwrap();
        other.wait().unwrap();
    }
    #[test]
    fn preserves_nonzero_exit() {
        let mut child = OwnedChild::spawn(&mut Command::new("/usr/bin/false")).unwrap();
        let result = loop {
            if let Some(exit) = child.poll().unwrap() {
                break exit;
            }
            std::thread::sleep(Duration::from_millis(10));
        };
        assert_eq!(result["code"], 1);
        assert_eq!(result["success"], false);
        assert_eq!(result["requested"], false);
    }
}
