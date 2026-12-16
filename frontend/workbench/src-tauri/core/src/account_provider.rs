//! Bounded native HTTPS provider transport. Endpoints are selected by native
//! configuration, never by WebView IPC; redirects/proxies/cookies are disabled.
use serde_json::Value;
use std::{
    ffi::{c_char, c_int, c_long, c_void, CString},
    io::Read,
    os::unix::fs::{MetadataExt, OpenOptionsExt},
    path::Path,
    sync::{
        atomic::{AtomicBool, Ordering},
        OnceLock,
    },
};

#[derive(Clone, Debug)]
pub struct ProviderError {
    pub status: u16,
    pub message: String,
    pub transient: bool,
}
impl ProviderError {
    // Fixed classifications only: never send curl's URL-bearing error buffer.
    pub fn service_code(&self) -> &'static str {
        match self.message.as_str() {
            "无法解析设备服务地址，请检查网络后重新检查服务" => "dns_failed",
            "无法连接设备服务，请检查网络后重新检查服务" => "connect_failed",
            "设备服务请求超时，请检查网络后重新检查服务" => "request_timeout",
            "设备服务 TLS 握手失败，请重新检查服务" => "tls_failed",
            "设备服务证书验证失败，请检查客户端服务配置" => "certificate_failed",
            "设备服务 CA 证书无法载入，请检查客户端服务配置" => "ca_failed",
            "账号服务协议或身份提供者不匹配" => "protocol_mismatch",
            _ => match self.status {
                401 => "identity_rejected",
                403 => "authorization_failed",
                429 => "rate_limited",
                500..=599 => "service_unavailable",
                _ => "initialization_failed",
            },
        }
    }
    pub fn local(message: &str) -> Self {
        Self {
            status: 0,
            message: message.into(),
            transient: false,
        }
    }
    fn status(status: u16) -> Self {
        Self {
            status,
            transient: matches!(status, 408 | 429 | 500..=599),
            message: match status {
                401 => "账号登录或设备身份已失效，请重新登录",
                403 => "设备、授权码或连接授权不可用",
                409 => "设备离线、远控未开启或操作已改变",
                410 => "登录请求已过期",
                429 => "尝试过于频繁，请稍后再试",
                _ => "账号服务未确认操作，请重新检查状态",
            }
            .into(),
        }
    }
}
pub type ProviderResult<T> = Result<T, ProviderError>;
pub trait Provider: Send {
    fn kind(&self) -> &str;
    fn request(
        &mut self,
        route: &str,
        data: &Value,
        credential: &str,
        session: &str,
        cancel: &AtomicBool,
    ) -> ProviderResult<Value>;
}
pub struct HttpsProvider {
    origin: String,
    kind: String,
    ca: Option<Vec<u8>>,
}
impl HttpsProvider {
    pub fn scope(&self) -> String {
        format!("{}:{}", self.kind, self.origin)
    }
    pub fn from_file(path: &Path) -> Result<Self, String> {
        if !path.is_absolute() {
            return Err("账号服务配置必须为原生绝对路径".into());
        }
        let mut file = std::fs::OpenOptions::new()
            .read(true)
            .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK | libc::O_CLOEXEC)
            .open(path)
            .map_err(|_| "无法读取账号服务配置")?;
        let meta = file.metadata().map_err(|_| "无法核实账号配置")?;
        if !meta.is_file()
            || meta.nlink() != 1
            || ![0, unsafe { libc::getuid() }].contains(&meta.uid())
            || meta.mode() & (if meta.uid() == 0 { 0o022 } else { 0o077 }) != 0
            || meta.len() > 32768
        {
            return Err("设备服务配置须为用户私有文件或 root 所有且不可由其他用户修改的普通文件".into());
        }
        let mut bytes = Vec::new();
        file.by_ref()
            .take(32769)
            .read_to_end(&mut bytes)
            .map_err(|_| "账号服务配置读取失败")?;
        let value = crate::json::object(&bytes)?;
        Self::from_value(&value)
    }
    pub fn from_value(value: &Value) -> Result<Self, String> {
        let object = value.as_object().ok_or("账号配置无效")?;
        if object
            .keys()
            .any(|k| !["origin", "providerKind", "caCertificate"].contains(&k.as_str()))
        {
            return Err("账号配置包含未知字段".into());
        }
        let origin = value["origin"].as_str().ok_or("账号服务地址缺失")?;
        let url = url::Url::parse(origin).map_err(|_| "账号服务地址无效")?;
        if origin.len() > 2048
            || url.scheme() != "https"
            || !url.username().is_empty()
            || url.password().is_some()
            || url.query().is_some()
            || url.fragment().is_some()
            || url.origin().ascii_serialization() != origin
        {
            return Err("账号服务只接受无附加路径的 HTTPS 源".into());
        }
        let kind = value["providerKind"]
            .as_str()
            .filter(|s| ["device", "private", "wechat"].contains(s))
            .ok_or("必须明确配置账号身份提供者")?;
        let ca = match value.get("caCertificate") {
            None => None,
            Some(v) => Some(
                v.as_str()
                    .filter(|s| {
                        s.len() <= 16384
                            && s.starts_with("-----BEGIN CERTIFICATE-----")
                            && !s.contains("PRIVATE KEY")
                    })
                    .ok_or("私有服务 CA 证书无效")?
                    .as_bytes()
                    .to_vec(),
            ),
        };
        Ok(Self {
            origin: origin.into(),
            kind: kind.into(),
            ca,
        })
    }
}
impl Provider for HttpsProvider {
    fn kind(&self) -> &str {
        &self.kind
    }
    fn request(
        &mut self,
        route: &str,
        data: &Value,
        credential: &str,
        session: &str,
        cancel: &AtomicBool,
    ) -> ProviderResult<Value> {
        if ![
            "capabilities",
            "register",
            "login",
            "login/poll",
            "login/cancel",
            "presence",
            "logout",
            "forget",
            "code",
            "password",
            "connect",
            "grant",
            "disconnect",
            "offline",
        ]
        .contains(&route)
        {
            return Err(ProviderError::local("账号接口不可用"));
        }
        if [credential, session]
            .iter()
            .any(|s| !s.is_empty() && !token(s))
        {
            return Err(ProviderError::local("账号凭据格式无效"));
        }
        let bytes =
            serde_json::to_vec(data).map_err(|_| ProviderError::local("账号请求编码失败"))?;
        if bytes.len() > 32768 || !data.is_object() {
            return Err(ProviderError::local("账号请求过大或无效"));
        }
        let (status, body) = post(
            &format!("{}/v1/{route}", self.origin),
            &bytes,
            credential,
            session,
            self.ca.as_deref(),
            cancel,
            if matches!(route, "grant" | "presence") { 2500 } else { 8000 },
        )?;
        if status != 200 {
            return Err(ProviderError::status(status));
        }
        crate::json::object(&body).map_err(|_| ProviderError::local("账号服务响应无效"))
    }
}
pub fn token(value: &str) -> bool {
    value.len() == 43
        && value
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b"_-".contains(&b))
}

type Set = unsafe extern "C" fn(*mut c_void, c_int, ...) -> c_int;
struct Curl {
    _library: usize,
    init: unsafe extern "C" fn() -> *mut c_void,
    set: Set,
    info: Set,
    perform: unsafe extern "C" fn(*mut c_void) -> c_int,
    cleanup: unsafe extern "C" fn(*mut c_void),
    append: unsafe extern "C" fn(*mut c_void, *const c_char) -> *mut c_void,
    free: unsafe extern "C" fn(*mut c_void),
}
fn library() -> ProviderResult<&'static Curl> {
    static API: OnceLock<ProviderResult<Curl>> = OnceLock::new();
    API.get_or_init(|| unsafe {
        let lib = libc::dlopen(c"libcurl.so.4".as_ptr(), libc::RTLD_NOW | libc::RTLD_LOCAL);
        if lib.is_null() {
            return Err(ProviderError::local("系统 HTTPS 组件不可用"));
        }
        macro_rules! sym {
            ($name:literal,$t:ty) => {{
                let p = libc::dlsym(lib, concat!($name, "\0").as_ptr().cast());
                if p.is_null() {
                    return Err(ProviderError::local("系统 HTTPS 组件版本不匹配"));
                }
                std::mem::transmute::<*mut c_void, $t>(p)
            }};
        }
        if sym!("curl_global_init", unsafe extern "C" fn(c_long) -> c_int)(3) != 0 {
            return Err(ProviderError::local("HTTPS 初始化失败"));
        }
        Ok(Curl {
            _library: lib as usize,
            init: sym!("curl_easy_init", unsafe extern "C" fn() -> *mut c_void),
            set: sym!("curl_easy_setopt", Set),
            info: sym!("curl_easy_getinfo", Set),
            perform: sym!(
                "curl_easy_perform",
                unsafe extern "C" fn(*mut c_void) -> c_int
            ),
            cleanup: sym!("curl_easy_cleanup", unsafe extern "C" fn(*mut c_void)),
            append: sym!(
                "curl_slist_append",
                unsafe extern "C" fn(*mut c_void, *const c_char) -> *mut c_void
            ),
            free: sym!("curl_slist_free_all", unsafe extern "C" fn(*mut c_void)),
        })
    })
    .as_ref()
    .map_err(Clone::clone)
}
struct Sink<'a> {
    bytes: Vec<u8>,
    headers: usize,
    cancel: &'a AtomicBool,
}
unsafe extern "C" fn body(p: *mut c_char, size: usize, n: usize, arg: *mut c_void) -> usize {
    let sink = &mut *(arg as *mut Sink<'_>);
    let Some(n) = size.checked_mul(n) else {
        return 0;
    };
    if sink.cancel.load(Ordering::Acquire) || n > 65536 || sink.bytes.len() + n > 65536 {
        return 0;
    }
    sink.bytes
        .extend_from_slice(std::slice::from_raw_parts(p.cast::<u8>(), n));
    n
}
unsafe extern "C" fn header(_: *mut c_char, size: usize, n: usize, arg: *mut c_void) -> usize {
    let sink = &mut *(arg as *mut Sink<'_>);
    let Some(n) = size.checked_mul(n) else {
        return 0;
    };
    sink.headers = sink.headers.saturating_add(n);
    if sink.headers > 32768 {
        0
    } else {
        n
    }
}
unsafe extern "C" fn progress(arg: *mut c_void, _: i64, _: i64, _: i64, _: i64) -> c_int {
    i32::from((&*(arg as *const Sink<'_>)).cancel.load(Ordering::Acquire))
}
#[repr(C)]
struct Blob {
    data: *const c_void,
    len: usize,
    flags: u32,
}
fn post(
    url: &str,
    data: &[u8],
    credential: &str,
    session: &str,
    ca: Option<&[u8]>,
    cancel: &AtomicBool,
    timeout_ms: c_long,
) -> ProviderResult<(u16, Vec<u8>)> {
    if cancel.load(Ordering::Acquire) {
        return Err(ProviderError::local("账号操作已取消"));
    }
    let api = library()?;
    let url = CString::new(url).map_err(|_| ProviderError::local("账号地址无效"))?;
    struct Guard<'a> {
        api: &'a Curl,
        handle: *mut c_void,
        headers: *mut c_void,
    }
    impl Drop for Guard<'_> {
        fn drop(&mut self) {
            unsafe {
                (self.api.cleanup)(self.handle);
                (self.api.free)(self.headers);
            }
        }
    }
    unsafe {
        let handle = (api.init)();
        if handle.is_null() {
            return Err(ProviderError::local("无法创建账号请求"));
        }
        let mut guard = Guard {
            api,
            handle,
            headers: std::ptr::null_mut(),
        };
        for text in [
            "Content-Type: application/json".into(),
            "Accept: application/json".into(),
            "Expect:".into(),
            format!("Authorization: Bearer {credential}"),
            format!("X-Account-Session: {session}"),
        ] {
            let text = CString::new(text).map_err(|_| ProviderError::local("账号请求头无效"))?;
            let next = (api.append)(guard.headers, text.as_ptr());
            if next.is_null() {
                return Err(ProviderError::local("账号请求头不可用"));
            }
            guard.headers = next;
        }
        let mut sink = Sink {
            bytes: Vec::new(),
            headers: 0,
            cancel,
        };
        let arg = (&mut sink as *mut Sink<'_>).cast::<c_void>();
        let set_ok = |code: c_int| {
            if code == 0 {
                Ok(())
            } else {
                Err(ProviderError::local("无法配置安全账号请求"))
            }
        };
        // NOSIGNAL, POST, no redirect, strict peer/hostname, TLS >=1.2,
        // HTTPS-only, connect/request deadlines, and progress cancellation.
        for (opt, value) in [
            (99, 1),
            (47, 1),
            (52, 0),
            (64, 1),
            (81, 2),
            (32, 6),
            (181, 2),
            (156, 3000),
            (155, timeout_ms),
            (43, 0),
            (60, data.len() as c_long),
        ] {
            set_ok((api.set)(handle, opt, value as c_long))?;
        }
        for (opt, p) in [
            (10002, url.as_ptr()),
            (10004, c"".as_ptr()),
            (10018, c"FarLoom-Account/1".as_ptr()),
        ] {
            set_ok((api.set)(handle, opt, p))?;
        }
        set_ok((api.set)(handle, 10023, guard.headers))?;
        set_ok((api.set)(handle, 10015, data.as_ptr()))?;
        for opt in [10001, 10029, 10057] {
            set_ok((api.set)(handle, opt, arg))?;
        }
        set_ok((api.set)(
            handle,
            20011,
            body as unsafe extern "C" fn(*mut c_char, usize, usize, *mut c_void) -> usize,
        ))?;
        set_ok((api.set)(
            handle,
            20079,
            header as unsafe extern "C" fn(*mut c_char, usize, usize, *mut c_void) -> usize,
        ))?;
        set_ok((api.set)(
            handle,
            20219,
            progress as unsafe extern "C" fn(*mut c_void, i64, i64, i64, i64) -> c_int,
        ))?;
        let blob = ca.map(|bytes| Blob {
            data: bytes.as_ptr().cast(),
            len: bytes.len(),
            flags: 0,
        });
        if let Some(blob) = &blob {
            set_ok((api.set)(handle, 40309, blob as *const Blob))?;
        }
        let result = (api.perform)(handle);
        if cancel.load(Ordering::Acquire) {
            return Err(ProviderError::local("账号操作已取消；服务端结果需重新确认"));
        }
        if result != 0 {
            let mut error = ProviderError::local(match result {
                6 => "无法解析设备服务地址，请检查网络后重新检查服务",
                7 => "无法连接设备服务，请检查网络后重新检查服务",
                28 => "设备服务请求超时，请检查网络后重新检查服务",
                35 => "设备服务 TLS 握手失败，请重新检查服务",
                51 | 60 => "设备服务证书验证失败，请检查客户端服务配置",
                77 => "设备服务 CA 证书无法载入，请检查客户端服务配置",
                _ => "设备服务 HTTPS 请求未完成，结果未确认，请重新检查服务",
            });
            // Cancellation, malformed replies and identity errors also have status zero.
            error.transient = matches!(result, 6 | 7 | 28 | 52 | 55 | 56);
            return Err(error);
        }
        let mut status: c_long = 0;
        set_ok((api.info)(handle, 0x200002, &mut status))?;
        Ok((status as u16, sink.bytes))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use std::{
        io::{BufRead, BufReader, Write},
        process::{Child, Command, Stdio},
        sync::mpsc::{self, Receiver},
        thread,
        time::{Duration, Instant},
    };

    struct Fixture {
        child: Child,
        messages: Receiver<Value>,
        configuration: Value,
    }
    impl Fixture {
        fn start() -> Self {
            let script = Path::new(env!("CARGO_MANIFEST_DIR"))
                .join("../../../../account/https-fixture.mjs");
            let mut child = Command::new("node")
                .arg(script)
                .stdin(Stdio::piped())
                .stdout(Stdio::piped())
                .stderr(Stdio::inherit())
                .spawn()
                .unwrap();
            let output = child.stdout.take().unwrap();
            let (tx, messages) = mpsc::channel();
            thread::spawn(move || {
                for line in BufReader::new(output).lines() {
                    let Ok(line) = line else { break };
                    if let Ok(value) = serde_json::from_str::<Value>(&line) {
                        if tx.send(value).is_err() { break; }
                    }
                }
            });
            let ready = messages.recv_timeout(Duration::from_secs(25)).unwrap();
            assert_eq!(ready["event"], "ready");
            assert_eq!(ready["officialWechat"], false);
            Self { child, messages, configuration: ready["configuration"].clone() }
        }
        fn receive(&self) -> Value {
            self.messages.recv_timeout(Duration::from_secs(10)).unwrap()
        }
        fn command(&mut self, value: Value) -> Value {
            writeln!(self.child.stdin.as_mut().unwrap(), "{value}").unwrap();
            let response = self.receive();
            assert_eq!(response["event"], "command");
            response
        }
    }
    impl Drop for Fixture {
        fn drop(&mut self) {
            if let Some(mut input) = self.child.stdin.take() {
                let _ = writeln!(input, "{{\"action\":\"close\"}}");
            }
            let until = Instant::now() + Duration::from_secs(3);
            while self.child.try_wait().ok().flatten().is_none() {
                if Instant::now() >= until {
                    let _ = self.child.kill();
                    break;
                }
                thread::sleep(Duration::from_millis(10));
            }
            let _ = self.child.wait();
        }
    }
    #[test]
    fn configuration_does_not_imply_provider_authentication() {
        for origin in [
            "http://example.test",
            "https://name:pass@example.test",
            "https://example.test/path",
            "https://example.test?x=1",
            "https://example.test#x",
        ] {
            assert!(
                HttpsProvider::from_value(&json!({"origin":origin,"providerKind":"private"}))
                    .is_err()
            );
        }
        assert!(HttpsProvider::from_value(&json!({"origin":"https://example.test"})).is_err());
        assert!(HttpsProvider::from_value(
            &json!({"origin":"https://example.test","providerKind":"private","session":"forged"})
        )
        .is_err());
        assert_eq!(
            HttpsProvider::from_value(
                &json!({"origin":"https://example.test","providerKind":"private"})
            )
            .unwrap()
            .kind(),
            "private"
        );
    }

    #[test]
    fn native_https_private_login_requires_pipe_confirmation_and_valid_tls() {
        let mut fixture = Fixture::start();
        let mut provider = HttpsProvider::from_value(&fixture.configuration).unwrap();
        let cancelled = AtomicBool::new(false);
        let request = |p: &mut HttpsProvider, route, data, credential: &str, session: &str| {
            p.request(route, &data, credential, session, &cancelled)
        };
        let caps = request(&mut provider, "capabilities", json!({}), "", "").unwrap();
        assert_eq!(caps["loginProvider"], "private");
        let device = request(&mut provider, "register", json!({"name":"Synthetic HTTPS"}), "", "").unwrap();
        let credential = device["credential"].as_str().unwrap();
        let login = request(&mut provider, "login", json!({}), credential, "").unwrap();
        let pending = fixture.receive();
        assert_eq!(pending["event"], "login_pending");
        let poll = json!({"poll":login["poll"]});
        assert_eq!(request(&mut provider, "login/poll", poll.clone(), credential, "").unwrap()["pending"], true);
        let unsigned = request(&mut provider, "presence", json!({}), credential, "").unwrap();
        assert_eq!(unsigned["devices"], json!([]));
        assert_eq!(unsigned["grants"], json!([]));
        assert_eq!(fixture.command(json!({"action":"confirm","handle":pending["handle"],"subject":"synthetic-owner"}))["ok"], true);
        let signed = request(&mut provider, "login/poll", poll.clone(), credential, "").unwrap();
        assert!(token(signed["session"].as_str().unwrap()));
        assert_eq!(request(&mut provider, "login/poll", poll, credential, "").unwrap_err().status, 410);
        let session = signed["session"].as_str().unwrap();
        let presence = request(&mut provider, "presence", json!({"host":null,"applied":[]}), credential, session).unwrap();
        assert_eq!(presence["devices"].as_array().unwrap().len(), 1);
        request(&mut provider, "logout", json!({}), credential, session).unwrap();
        assert_eq!(request(&mut provider, "presence", json!({}), credential, session).unwrap_err().status, 401);

        let login = request(&mut provider, "login", json!({}), credential, "").unwrap();
        let pending = fixture.receive();
        let poll = json!({"poll":login["poll"]});
        request(&mut provider, "login/cancel", poll.clone(), credential, "").unwrap();
        assert_eq!(fixture.command(json!({"action":"confirm","handle":pending["handle"],"subject":"synthetic-owner"}))["ok"], false);
        assert_eq!(request(&mut provider, "login/poll", poll, credential, "").unwrap_err().status, 410);

        let mut untrusted_config = fixture.configuration.clone();
        untrusted_config.as_object_mut().unwrap().remove("caCertificate");
        let mut untrusted = HttpsProvider::from_value(&untrusted_config).unwrap();
        assert!(request(&mut untrusted, "capabilities", json!({}), "", "").is_err());
        let mut wrong_name_config = fixture.configuration.clone();
        wrong_name_config["origin"] = wrong_name_config["origin"].as_str().unwrap().replace("127.0.0.1", "localhost").into();
        let mut wrong_name = HttpsProvider::from_value(&wrong_name_config).unwrap();
        assert!(request(&mut wrong_name, "capabilities", json!({}), "", "").is_err());
        cancelled.store(true, Ordering::Release);
        assert!(request(&mut provider, "register", json!({"name":"Cancelled"}), "", "").is_err());
        let status = fixture.command(json!({"action":"status"}));
        assert_eq!(status["result"]["counters"]["register:200"], 1);
    }
}
