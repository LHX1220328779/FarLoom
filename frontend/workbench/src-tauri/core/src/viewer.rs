//! Private native viewer channel. Only the native controller may supply the
//! one-shot bootstrap writer; no WebView command accepts a bootstrap or path.
use serde_json::{json, Value};
use std::{
    fs::File,
    io::{self, Read, Write},
    num::NonZeroU32,
    os::{
        fd::AsRawFd,
        unix::{
            fs::MetadataExt,
            process::{CommandExt, ExitStatusExt},
        },
    },
    path::Path,
    process::{Child, ChildStdin, Command, Stdio},
    sync::{
        atomic::{AtomicBool, Ordering},
        mpsc::{self, Receiver},
        Arc,
    },
    thread::{self, JoinHandle},
    time::{Duration, Instant},
};

#[derive(Clone)]
pub struct Binding {
    pub request_id: String,
    pub generation: u64,
    pub consent_generation: u64,
    pub host_uuid: String,
    pub app_id: i32,
    pub width: u32,
    pub height: u32,
    pub codec: String,
    pub resume: bool,
}
impl Binding {
    fn valid(&self) -> bool {
        !self.request_id.is_empty()
            && self.request_id.len() <= 128
            && self
                .request_id
                .bytes()
                .all(|b| b.is_ascii_alphanumeric() || b"-_.:".contains(&b))
            && (1..=9_007_199_254_740_991).contains(&self.generation)
            && (1..=9_007_199_254_740_991).contains(&self.consent_generation)
            && !self.host_uuid.is_empty()
            && self.host_uuid.len() <= 128
            && self.app_id != 0
            && self.width > 0
            && self.height > 0
            && matches!(self.codec.as_str(), "h264" | "hevc")
    }
    fn validate_event(&self, event: &Value) -> Result<(), String> {
        if event["protocol"] != "farloom-native"
            || event["protocol_version"] != 1
            || event["request_id"] != self.request_id
            || event["generation"] != self.generation
            || event["consent_generation"] != self.consent_generation
            || event["host_uuid"] != self.host_uuid
            || event["app_id"] != self.app_id
        {
            return Err("查看器事件不属于当前授权会话".into());
        }
        let kind = event["event"].as_str().ok_or("查看器事件无效")?;
        if ![
            "connecting",
            "stage",
            "connected",
            "video_ready",
            "streaming",
            "resumed",
            "statistics",
            "transport_feedback",
            "input_state",
            "input_released",
            "close_requested",
            "stopping",
            "failed",
            "cancelled",
            "disconnected",
            "control_rejected",
            "audio_state",
            "disconnect_requested",
            "focus_requested",
            "text_input_state", "text_result", "clipboard_result", "media_control_sent",
            "host_capabilities_updated", "decoder_state",
        ]
        .contains(&kind)
        {
            return Err("查看器事件尚不支持".into());
        }
        if matches!(kind, "video_ready" | "streaming" | "resumed") {
            let video = &event["negotiated"];
            if video["width"] != self.width
                || video["height"] != self.height
                || video["codec"] != self.codec
                || video["dimensions_source"] != "decoded_avframe"
                || !(video["hardware_decoder"] == false || video["hardware_decoder"] == true
                    && matches!(video["decoder"].as_str(), Some("ffmpeg-vaapi" | "ffmpeg-cuda")))
            {
                return Err("查看器实际画面与请求不匹配".into());
            }
        }
        if matches!(kind, "streaming" | "resumed")
            && (kind != if self.resume { "resumed" } else { "streaming" }
                || event["rendered_frames"].as_u64().unwrap_or(0) == 0
                || event["presentation_evidence"] != "SDL_RenderPresent_returned")
        {
            return Err("查看器尚未报告本次真实呈现".into());
        }
        Ok(())
    }
}

fn nonblocking(fd: i32) -> io::Result<()> {
    let flags = unsafe { libc::fcntl(fd, libc::F_GETFL) };
    if flags < 0 || unsafe { libc::fcntl(fd, libc::F_SETFL, flags | libc::O_NONBLOCK) } < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}

fn spawn(path: &Path, resume: Option<bool>, x11_parent: Option<NonZeroU32>) -> Result<Child, String> {
    let info = std::fs::symlink_metadata(path).map_err(|_| "查看器组件缺失")?;
    if !info.is_file()
        || info.mode() & 0o022 != 0
        || info.mode() & 0o111 == 0
        || std::fs::canonicalize(path).ok().as_deref() != Some(path)
    {
        return Err("查看器组件路径或权限异常".into());
    }
    let mut elf = [0; 20];
    File::open(path)
        .and_then(|mut f| f.read_exact(&mut elf))
        .map_err(|_| "无法读取查看器组件")?;
    if &elf[..6] != b"\x7fELF\x02\x01" || u16::from_le_bytes([elf[18], elf[19]]) != 62 {
        return Err("需要原生查看器组件".into());
    }
    let parent = std::process::id();
    let mut command = Command::new(path);
    command.env_remove("FARLOOM_VIEWER_X11_PARENT");
    if let Some(resume) = resume {
        command
            .arg(if resume { "resume" } else { "start" })
            .arg("--control-stdin");
        if let Some(surface) = x11_parent {
            command.env("FARLOOM_VIEWER_X11_PARENT", surface.to_string());
        }
    } else {
        command.arg("capabilities");
    }
    command
        .env(
            "LD_LIBRARY_PATH",
            path.parent()
                .and_then(Path::parent)
                .ok_or("查看器组件位置无效")?
                .join("lib"),
        )
        .env_remove("QT_PLUGIN_PATH")
        .env_remove("QML2_IMPORT_PATH")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::null());
    unsafe {
        command.pre_exec(move || {
            libc::umask(0o077);
            if libc::setsid() < 0
                || libc::prctl(libc::PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0
                || libc::prctl(libc::PR_SET_PDEATHSIG, libc::SIGTERM, 0, 0, 0) < 0
                || libc::getppid() != parent as i32
            {
                return Err(io::Error::last_os_error());
            }
            Ok(())
        });
    }
    command.spawn().map_err(|_| "无法启动原生查看器".into())
}

/// Called by the native controller owner at connection time, never by a URL or
/// renderer-supplied command. It does not initialize the viewer's SDL session.
pub fn capabilities(path: &Path) -> Result<Value, String> {
    let mut child = spawn(path, None, None)?;
    drop(child.stdin.take());
    let mut output = child.stdout.take().unwrap();
    let result = (|| {
        nonblocking(output.as_raw_fd()).map_err(|_| "查看器能力通道不可用")?;
        let mut bytes = Vec::new();
        let mut part = [0; 4096];
        let deadline = Instant::now() + Duration::from_secs(3);
        loop {
            loop {
                match output.read(&mut part) {
                    Ok(0) => break,
                    Ok(n) => {
                        bytes.extend_from_slice(&part[..n]);
                        if bytes.len() > 16384 {
                            return Err("查看器能力响应过大".into());
                        }
                    }
                    Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                    Err(e) if e.kind() == io::ErrorKind::WouldBlock => break,
                    Err(_) => return Err("查看器能力通道失败".into()),
                }
            }
            if let Some(status) = child.try_wait().map_err(|_| "查看器能力结果未收取")? {
                if !status.success() {
                    return Err("查看器能力读取失败".into());
                }
                loop {
                    match output.read(&mut part) {
                        Ok(0) => break,
                        Ok(n) => {
                            bytes.extend_from_slice(&part[..n]);
                            if bytes.len() > 16384 {
                                return Err("查看器能力响应过大".into());
                            }
                        }
                        Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                        Err(_) => return Err("查看器能力响应未完整收取".into()),
                    }
                }
                let value = crate::json::object(&bytes)?;
                if value["backend"] != "farloom-noqt-viewer"
                    || value["protocol"] != "farloom-native"
                    || value["protocol_version"] != 1
                    || value["viewer_protocol"] != 1
                    || value["requires_native_authorized_launch"] != true
                {
                    return Err("查看器组件合同不匹配".into());
                }
                return Ok(value);
            }
            if Instant::now() >= deadline {
                return Err("查看器能力读取超时".into());
            }
            thread::sleep(Duration::from_millis(10));
        }
    })();
    // try_wait reaps a completed child; only kill if it is still ours and live.
    if child.try_wait().ok().flatten().is_none() {
        unsafe {
            libc::kill(-(child.id() as i32), libc::SIGKILL);
        }
        let _ = child.wait();
    }
    result
}

pub struct PrivateInput {
    pipe: ChildStdin,
    deadline: Instant,
}
impl Write for PrivateInput {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        loop {
            match self.pipe.write(&bytes[..bytes.len().min(4096)]) {
                Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                Err(e) if e.kind() == io::ErrorKind::WouldBlock => {
                    if Instant::now() >= self.deadline {
                        return Err(io::Error::new(
                            io::ErrorKind::TimedOut,
                            "原生控制管道未接收",
                        ));
                    }
                    let mut fd = libc::pollfd {
                        fd: self.pipe.as_raw_fd(),
                        events: libc::POLLOUT,
                        revents: 0,
                    };
                    unsafe {
                        libc::poll(&mut fd, 1, 50);
                    }
                }
                result => return result,
            }
        }
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

pub struct Viewer {
    binding: Binding,
    child: Option<Child>,
    input: Option<PrivateInput>,
    events: Receiver<Value>,
    reader: Option<JoinHandle<()>>,
    reader_stop: Arc<AtomicBool>,
    reader_failed: Arc<AtomicBool>,
    reader_closed: Arc<AtomicBool>,
    sequence: u64,
    stopping: Option<Instant>,
    terminal: bool,
    rendered: bool,
    forced: bool,
    failure: Option<String>,
    exit: Option<Value>,
}
impl Viewer {
    pub fn start(
        path: &Path,
        binding: Binding,
        x11_parent: Option<NonZeroU32>,
        bootstrap: impl FnOnce(&mut PrivateInput) -> Result<(), String>,
    ) -> Result<Self, String> {
        if !binding.valid() {
            return Err("原生会话绑定无效".into());
        }
        let mut child = spawn(path, Some(binding.resume), x11_parent)?;
        let pipe = child.stdin.take().unwrap();
        let mut output = child.stdout.take().unwrap();
        if nonblocking(pipe.as_raw_fd())
            .and_then(|_| nonblocking(output.as_raw_fd()))
            .is_err()
        {
            let _ = child.kill();
            let _ = child.wait();
            return Err("无法建立私有查看器通道".into());
        }
        let (tx, events) = mpsc::sync_channel(64);
        let reader_stop = Arc::new(AtomicBool::new(false));
        let reader_failed = Arc::new(AtomicBool::new(false));
        let reader_closed = Arc::new(AtomicBool::new(false));
        let closed = reader_closed.clone();
        let stop = reader_stop.clone();
        let failed = reader_failed.clone();
        let reader = thread::Builder::new()
            .name("farloom-viewer-events".into())
            .spawn(move || {
                struct Closed(Arc<AtomicBool>);
                impl Drop for Closed {
                    fn drop(&mut self) {
                        self.0.store(true, Ordering::Release);
                    }
                }
                let _closed = Closed(closed);
                let mut incoming = Vec::new();
                let mut bytes = [0u8; 4096];
                loop {
                    match output.read(&mut bytes) {
                        Ok(0) => {
                            if !incoming.is_empty() {
                                failed.store(true, Ordering::Release);
                            }
                            break;
                        }
                        Ok(count) => {
                            incoming.extend_from_slice(&bytes[..count]);
                            while let Some(end) = incoming.iter().position(|b| *b == b'\n') {
                                if end > 131072 {
                                    failed.store(true, Ordering::Release);
                                    return;
                                }
                                let parsed = crate::json::object(&incoming[..end]);
                                incoming.drain(..=end);
                                let event = match parsed {
                                    Ok(event) => event,
                                    Err(_) => {
                                        failed.store(true, Ordering::Release);
                                        return;
                                    }
                                };
                                if tx.try_send(event).is_err() {
                                    failed.store(true, Ordering::Release);
                                    return;
                                }
                            }
                            if incoming.len() > 131072 {
                                failed.store(true, Ordering::Release);
                                break;
                            }
                        }
                        Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
                        Err(e) if e.kind() == io::ErrorKind::WouldBlock => {
                            if stop.load(Ordering::Acquire) {
                                break;
                            }
                            let mut fd = libc::pollfd {
                                fd: output.as_raw_fd(),
                                events: libc::POLLIN,
                                revents: 0,
                            };
                            unsafe {
                                libc::poll(&mut fd, 1, 100);
                            }
                        }
                        Err(_) => {
                            failed.store(true, Ordering::Release);
                            break;
                        }
                    }
                }
            })
            .map_err(|_| {
                let _ = child.kill();
                let _ = child.wait();
                "无法创建查看器事件线程"
            })?;
        let mut viewer = Self {
            binding,
            child: Some(child),
            input: Some(PrivateInput {
                pipe,
                deadline: Instant::now() + Duration::from_secs(3),
            }),
            events,
            reader: Some(reader),
            reader_stop,
            reader_failed,
            reader_closed,
            sequence: 0,
            stopping: None,
            terminal: false,
            rendered: false,
            forced: false,
            failure: None,
            exit: None,
        };
        if bootstrap(viewer.input.as_mut().unwrap()).is_err() {
            viewer.fail("认证启动数据未交付，查看器已取消");
            return Err("认证启动数据未交付，查看器已取消".into());
        }
        Ok(viewer)
    }
    fn signal(&self, signal: i32) {
        if let Some(child) = &self.child {
            unsafe {
                libc::kill(-(child.id() as i32), signal);
            }
        }
    }
    fn fail(&mut self, message: &str) {
        if self.failure.is_none() {
            self.failure = Some(message.into());
        }
        if self.stopping.is_none() {
            self.stopping = Some(Instant::now());
            self.signal(libc::SIGTERM);
        }
    }
    pub fn control(&mut self, command: &str, value: Option<bool>) -> Result<(), String> {
        if ![
            "cancel",
            "disconnect",
            "release_input",
            "set_input_inhibited",
            "set_local_audio",
            "focus",
            "confirm_close",
        ]
        .contains(&command)
            || matches!(command, "set_input_inhibited" | "set_local_audio") != value.is_some()
            || self.child.is_none()
        {
            return Err("查看器操作不可用".into());
        }
        let mut fields = json!({});
        if let Some(value) = value { fields["value"] = value.into(); }
        self.control_fields(command, fields).map(|_| ())
    }
    pub fn control_fields(&mut self, command: &str, fields: Value) -> Result<String, String> {
        let keys: &[&str] = match command {
            "cancel" | "disconnect" | "release_input" | "focus" | "confirm_close" => &[],
            "set_input_inhibited" | "set_local_audio" | "set_text_input" | "set_host_audio" => &["value"],
            "switch_display" => &["slot"], "set_bitrate" => &["percent"],
            "clipboard_read" => &["permission_id"], "clipboard_write" => &["permission_id", "text"],
            "update_host_capabilities" => &["host_capabilities"], _ => return Err("查看器操作不可用".into()),
        };
        if self.child.is_none() || !fields.as_object().is_some_and(|f| f.keys().all(|k| keys.contains(&k.as_str()))) {
            return Err("查看器操作字段无效".into());
        }
        self.sequence += 1;
        let control_id = format!("native-{}", self.sequence);
        let mut packet = json!({"protocol":"farloom-noqt-viewer","protocol_version":1,"request_id":self.binding.request_id,
            "generation":self.binding.generation,"consent_generation":self.binding.consent_generation,"sequence":self.sequence,
            "control_id":control_id,"command":command});
        for (key, value) in fields.as_object().unwrap() { packet[key] = value.clone(); }
        let bytes = serde_json::to_vec(&packet).map_err(|_| "查看器操作编码失败")?;
        if bytes.len() > 131072 { return Err("查看器操作过大".into()); }
        let result = if let Some(input) = &mut self.input {
            input.deadline = Instant::now() + Duration::from_millis(500);
            input.write_all(&bytes).and_then(|_| input.write_all(b"\n"))
        } else {
            Err(io::Error::new(io::ErrorKind::BrokenPipe, "管道已关闭"))
        };
        if result.is_err() {
            self.fail("查看器控制通道不可用");
            return Err("查看器控制通道不可用".into());
        }
        if matches!(command, "cancel" | "disconnect" | "confirm_close") {
            self.stopping.get_or_insert(Instant::now());
        }
        Ok(control_id)
    }
    pub fn poll(&mut self) -> Vec<Value> {
        let mut result = Vec::new();
        if self.reader_closed.load(Ordering::Acquire) {
            if let Some(reader) = self.reader.take() {
                let _ = reader.join();
            }
        }
        while let Ok(event) = self.events.try_recv() {
            if let Err(error) = self.binding.validate_event(&event) {
                self.fail(&error);
                continue;
            }
            match event["event"].as_str().unwrap() {
                "streaming" | "resumed" => self.rendered = true,
                "failed" | "cancelled" | "disconnected" => {
                    self.terminal = event["resources_released"] == true && event["held"] == 0;
                    if !self.terminal {
                        self.fail("查看器未确认本代资源释放");
                    }
                }
                _ => {}
            }
            result.push(event);
        }
        if self.reader_failed.load(Ordering::Acquire) {
            self.fail("查看器事件通道损坏或过载");
        }
        if self.reader_closed.load(Ordering::Acquire) && self.reader.is_none() && !self.terminal {
            self.fail("查看器未确认资源释放就关闭了事件通道");
        }
        if self
            .stopping
            .is_some_and(|at| at.elapsed() >= Duration::from_secs(5))
        {
            self.forced = true;
            self.signal(libc::SIGKILL);
        }
        if let Some(child) = &mut self.child {
            let mut info: libc::siginfo_t = unsafe { std::mem::zeroed() };
            let rc = unsafe {
                libc::waitid(
                    libc::P_PID,
                    child.id(),
                    &mut info,
                    libc::WEXITED | libc::WNOHANG | libc::WNOWAIT,
                )
            };
            if rc == 0 && unsafe { info.si_pid() } == child.id() as i32 {
                // Reap only our anchored child; stop leftover group members
                // before its PID can be reused.
                unsafe {
                    libc::kill(-(child.id() as i32), libc::SIGKILL);
                }
                let status = child.wait();
                self.reader_stop.store(true, Ordering::Release);
                if let Some(reader) = self.reader.take() {
                    let _ = reader.join();
                }
                self.child = None;
                self.input = None;
                result.extend(self.poll());
                match status {
                    Ok(status) => {
                        let code = status.code();
                        // Code 3 is a reported stream failure, with an explicit
                        // native reason and the same resource-release contract.
                        // Preserve that cause instead of replacing it with a
                        // generic process-exit error after clean teardown.
                        let ok = self.terminal && !self.forced
                            && matches!(code, Some(0 | 3 | 4));
                        self.exit = Some(
                            json!({"code":code,"signal":status.signal(),"clean":ok,"forced":self.forced,"rendered":self.rendered}),
                        );
                        if !ok && self.failure.is_none() {
                            self.failure = Some("查看器未正常结束".into());
                        }
                    }
                    Err(_) => self.failure = Some("无法收取查看器退出".into()),
                }
            } else if rc < 0 && io::Error::last_os_error().kind() != io::ErrorKind::Interrupted {
                self.fail("无法收取查看器状态");
            }
        }
        result
    }
    pub fn active(&self) -> bool {
        self.child.is_some()
    }
    pub fn failure(&self) -> Option<&str> {
        self.failure.as_deref()
    }
    pub fn exit(&self) -> Option<&Value> {
        self.exit.as_ref()
    }
}
impl Drop for Viewer {
    fn drop(&mut self) {
        if self.child.is_some() {
            self.signal(libc::SIGTERM);
            let deadline = Instant::now() + Duration::from_secs(6);
            self.stopping.get_or_insert(Instant::now());
            while self.active() && Instant::now() < deadline {
                self.poll();
                thread::sleep(Duration::from_millis(20));
            }
            if self.active() {
                self.signal(libc::SIGKILL);
                if let Some(child) = &mut self.child {
                    let _ = child.wait();
                }
            }
        }
        self.reader_stop.store(true, Ordering::Release);
        if let Some(reader) = self.reader.take() {
            let _ = reader.join();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn binding() -> Binding {
        Binding {
            request_id: "native-test".into(),
            generation: 3,
            consent_generation: 7,
            host_uuid: "known-host".into(),
            app_id: 1,
            width: 1920,
            height: 1080,
            codec: "h264".into(),
            resume: false,
        }
    }
    fn event(kind: &str) -> Value {
        json!({"protocol":"farloom-native","protocol_version":1,"request_id":"native-test","generation":3,
        "consent_generation":7,"host_uuid":"known-host","app_id":1,"event":kind})
    }
    #[test]
    fn first_frame_requires_same_identity_and_real_presentation_evidence() {
        let b = binding();
        let mut e = event("streaming");
        assert!(b.validate_event(&e).is_err());
        e["negotiated"] = json!({"width":1920,"height":1080,"codec":"h264","dimensions_source":"decoded_avframe","hardware_decoder":false});
        e["rendered_frames"] = 1.into();
        e["presentation_evidence"] = "SDL_RenderPresent_returned".into();
        assert!(b.validate_event(&e).is_ok());
        e["generation"] = 2.into();
        assert!(b.validate_event(&e).is_err());
        e["generation"] = 3.into();
        e["host_uuid"] = "other-host".into();
        assert!(b.validate_event(&e).is_err());
    }
    #[test]
    fn a_real_child_exit_without_terminal_event_is_never_connection_success() {
        let mut viewer = Viewer::start(Path::new("/usr/bin/true"), binding(), None, |_| Ok(())).unwrap();
        let deadline = Instant::now() + Duration::from_secs(2);
        while viewer.active() {
            viewer.poll();
            assert!(Instant::now() < deadline);
            thread::sleep(Duration::from_millis(5));
        }
        assert_eq!(viewer.exit().unwrap()["clean"], false);
        assert_eq!(viewer.exit().unwrap()["rendered"], false);
        assert!(viewer.failure().is_some());
    }
}
