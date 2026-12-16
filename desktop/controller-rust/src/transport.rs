//! Bounded direct HTTP/1.1, and mTLS with the exact saved/pairing leaf as sole trust anchor.
use crate::{
    check,
    crypto::{Certificate, Identity, Key, Ptr, Secret},
    wire::Endpoint,
    Result,
};
use libc::{c_int, c_long};
use socket2::{Domain, Protocol, Socket, Type};
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream};
use std::os::fd::AsRawFd;
use std::ptr;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::time::{Duration, Instant};

// Optional diagnostics for one existing bitrate request only. No endpoint,
// credentials, certificate material or payload is recorded. Other services do
// not enable this object, and the ordinary path has no timestamps or log IO.
struct BitrateTrace<'a> {
    row: Option<serde_json::Value>,
    cancelled: &'a AtomicBool,
    session_cancelled: &'a AtomicBool,
    until: Instant,
}
impl<'a> BitrateTrace<'a> {
    fn new(service: &str, body: &serde_json::Value, cancelled: &'a AtomicBool,
           session_cancelled: &'a AtomicBool, until: Instant) -> Self {
        static NEXT_REQUEST: AtomicU64 = AtomicU64::new(1);
        let enabled = service == "bitrate" && std::env::var_os("FARLOOM_BITRATE_TRACE").is_some_and(|v| v == "1");
        let row = enabled.then(|| serde_json::json!({
            "clock":"CLOCK_MONOTONIC_us", "process_id":std::process::id(),
            "request_id":NEXT_REQUEST.fetch_add(1,Ordering::Relaxed).to_string(),
            "op":body["op"], "target_bps":body.get("target_bps"),
            "connection":"new_per_request", "connection_reused":false, "reconnects":0, "replays":0,
            "started_us":null, "tcp_start_us":null, "tcp_complete_us":null,
            "tls_prepare_start_us":null, "tls_handshake_start_us":null, "tls_handshake_complete_us":null,
            "peer_verified_us":null, "tls_ready_us":null,
            "request_write_start_us":null, "request_write_complete_us":null,
            "first_response_byte_us":null, "response_complete_us":null,
            "queued_command":null, "wire_response_valid":false,
            "scope":"Local TCP/TLS/request/response brackets; write completion is not Host consumption; queued/status is not driver execution time"
        }));
        let mut trace = Self { row, cancelled, session_cancelled, until };
        trace.mark("started_us");
        trace
    }
    fn mark(&mut self, key: &str) {
        if let Some(row) = self.row.as_mut() {
            let mut stamp = libc::timespec { tv_sec:0, tv_nsec:0 };
            if unsafe { libc::clock_gettime(libc::CLOCK_MONOTONIC, &mut stamp) } == 0 {
                row[key] = (stamp.tv_sec as u64 * 1_000_000 + stamp.tv_nsec as u64 / 1000).to_string().into();
            }
        }
    }
    fn first_byte(&mut self) {
        if self.row.as_ref().is_some_and(|r| r["first_response_byte_us"].is_null()) {
            self.mark("first_response_byte_us");
        }
    }
    fn success(&mut self, reply: &serde_json::Value) {
        if let Some(row) = self.row.as_mut() {
            row["wire_response_valid"] = true.into();
            row["queued_command"] = reply.get("queued_command").cloned().unwrap_or(serde_json::Value::Null);
        }
    }
    fn connection(&mut self, id: u64, reused: bool) {
        if let Some(row) = self.row.as_mut() {
            row["connection_id"] = id.to_string().into();
            row["connection"] = if reused { "reused" } else { "new" }.into();
            row["connection_reused"] = reused.into();
            row["connection_retained"] = false.into();
            row["response_allows_reuse"] = serde_json::Value::Null;
        }
    }
    fn retained(&mut self, reusable: bool) {
        if let Some(row) = self.row.as_mut() {
            row["response_allows_reuse"] = reusable.into();
            row["connection_retained"] = reusable.into();
        }
    }
}
impl Drop for BitrateTrace<'_> {
    fn drop(&mut self) {
        if self.row.is_none() { return; }
        self.mark("ended_us");
        if let Some(mut row) = self.row.take() {
            row["operation_cancelled"] = self.cancelled.load(Ordering::Acquire).into();
            row["session_cancelled"] = self.session_cancelled.load(Ordering::Acquire).into();
            row["deadline_elapsed"] = (Instant::now() >= self.until).into();
            row["new_connection_established"] = row["tcp_complete_us"].is_string().into();
            let _ = writeln!(std::io::stderr().lock(), "FARLOOM_BITRATE_WIRE {}", row);
        }
    }
}

#[link(name = "ssl")]
extern "C" {
    fn TLS_client_method() -> Ptr;
    fn SSL_CTX_new(method: Ptr) -> Ptr;
    fn SSL_CTX_free(ctx: Ptr);
    fn SSL_CTX_ctrl(ctx: Ptr, cmd: c_int, arg: c_long, p: Ptr) -> c_long;
    fn SSL_CTX_set_verify(
        ctx: Ptr,
        mode: c_int,
        callback: Option<unsafe extern "C" fn(c_int, Ptr) -> c_int>,
    );
    fn SSL_CTX_get_cert_store(ctx: Ptr) -> Ptr;
    fn SSL_CTX_use_certificate(ctx: Ptr, cert: Ptr) -> c_int;
    fn SSL_CTX_use_PrivateKey(ctx: Ptr, key: Ptr) -> c_int;
    fn SSL_CTX_check_private_key(ctx: Ptr) -> c_int;
    fn SSL_new(ctx: Ptr) -> Ptr;
    fn SSL_free(ssl: Ptr);
    fn SSL_set_fd(ssl: Ptr, fd: c_int) -> c_int;
    fn SSL_connect(ssl: Ptr) -> c_int;
    fn SSL_get_error(ssl: Ptr, result: c_int) -> c_int;
    fn SSL_get_verify_result(ssl: Ptr) -> c_long;
    fn SSL_get1_peer_certificate(ssl: Ptr) -> Ptr;
    fn SSL_read(ssl: Ptr, out: Ptr, len: c_int) -> c_int;
    fn SSL_write(ssl: Ptr, input: *const libc::c_void, len: c_int) -> c_int;
}
#[link(name = "crypto")]
extern "C" {
    fn X509_STORE_add_cert(store: Ptr, cert: Ptr) -> c_int;
    fn ERR_clear_error();
}
pub(crate) struct Deadline<'a> {
    pub until: Instant,
    pub cancelled: &'a AtomicBool,
    pub also_cancelled: Option<&'a AtomicBool>,
}
pub(crate) const REQUEST_TIMEOUT: &str = "请求超时，结果未确认；未自动重放";
impl Deadline<'_> {
    pub fn check(&self) -> Result<()> {
        check(
            !self.cancelled.load(Ordering::Acquire) && !self.also_cancelled.is_some_and(|c| c.load(Ordering::Acquire)),
            "请求已取消，未交付结果",
        )?;
        check(
            Instant::now() < self.until,
            REQUEST_TIMEOUT,
        )
    }
    fn wait(&self, fd: c_int, events: i16) -> Result<()> {
        self.check()?;
        let millis = self
            .until
            .saturating_duration_since(Instant::now())
            .min(Duration::from_millis(100))
            .as_millis()
            .max(1) as i32;
        let mut poll = libc::pollfd {
            fd,
            events,
            revents: 0,
        };
        let rc = unsafe { libc::poll(&mut poll, 1, millis) };
        check(
            rc >= 0 || std::io::Error::last_os_error().kind() == std::io::ErrorKind::Interrupted,
            "网络等待失败",
        )?;
        self.check()
    }
}
struct Tls {
    ssl: Ptr,
    ctx: Ptr,
    socket: TcpStream,
}
impl Drop for Tls {
    fn drop(&mut self) {
        unsafe {
            SSL_free(self.ssl);
            SSL_CTX_free(self.ctx);
        }
    }
}
impl Tls {
    fn connect(
        socket: TcpStream,
        identity: &Identity,
        pem: &[u8],
        deadline: &Deadline<'_>,
        mut trace: Option<&mut BitrateTrace<'_>>,
    ) -> Result<Self> {
        let server = Certificate::parse(pem)?;
        let expected = server.der()?;
        let cert = Certificate::parse(&identity.certificate)?;
        let key = Key::parse(&identity.key.0)?;
        let tls = unsafe {
            let ctx = SSL_CTX_new(TLS_client_method());
            check(!ctx.is_null(), "TLS 初始化失败")?;
            let ok = SSL_CTX_ctrl(ctx, 123, 0x0303, ptr::null_mut()) == 1
                && X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx), server.0) == 1
                && SSL_CTX_use_certificate(ctx, cert.0) == 1
                && SSL_CTX_use_PrivateKey(ctx, key.0) == 1
                && SSL_CTX_check_private_key(ctx) == 1;
            if !ok {
                SSL_CTX_free(ctx);
                return Err("无法准备固定证书的客户端 TLS 身份".into());
            }
            SSL_CTX_set_verify(ctx, 1, None);
            let ssl = SSL_new(ctx);
            if ssl.is_null() {
                SSL_CTX_free(ctx);
                return Err("TLS 连接创建失败".into());
            }
            let tls = Self { ssl, ctx, socket };
            check(
                SSL_set_fd(ssl, tls.socket.as_raw_fd()) == 1,
                "TLS 连接初始化失败",
            )?;
            tls
        };
        if let Some(t) = trace.as_deref_mut() { t.mark("tls_handshake_start_us"); }
        loop {
            deadline.check()?;
            unsafe {
                ERR_clear_error();
            }
            let rc = unsafe { SSL_connect(tls.ssl) };
            if rc == 1 {
                break;
            }
            tls.retry(rc, deadline)?;
        }
        if let Some(t) = trace.as_deref_mut() { t.mark("tls_handshake_complete_us"); }
        let peer = Certificate(unsafe { SSL_get1_peer_certificate(tls.ssl) });
        check(!peer.0.is_null(), "主机未提供 TLS 证书")?;
        check(
            unsafe { SSL_get_verify_result(tls.ssl) } == 0 && peer.der()? == expected,
            "主机 TLS pin 不符或证书失效，未发送协议请求",
        )?;
        if let Some(t) = trace { t.mark("peer_verified_us"); }
        Ok(tls)
    }
    fn retry(&self, rc: c_int, deadline: &Deadline<'_>) -> Result<()> {
        let error = unsafe { SSL_get_error(self.ssl, rc) };
        let events = match error {
            2 => libc::POLLIN,
            3 => libc::POLLOUT,
            _ => return Err("TLS 证书或客户端认证失败，或响应未完整接收".into()),
        };
        deadline.wait(self.socket.as_raw_fd(), events)
    }
}
enum Stream {
    Plain(TcpStream),
    Tls(Tls),
}
impl Stream {
    fn write_all(&mut self, data: &[u8], deadline: &Deadline<'_>) -> Result<()> {
        let mut used = 0;
        while used < data.len() {
            deadline.check()?;
            match self {
                Self::Plain(socket) => match socket.write(&data[used..]) {
                    Ok(0) => return Err("协议连接已关闭".into()),
                    Ok(n) => used += n,
                    Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                        deadline.wait(socket.as_raw_fd(), libc::POLLOUT)?
                    }
                    Err(_) => return Err("协议请求发送失败".into()),
                },
                Self::Tls(tls) => {
                    unsafe {
                        ERR_clear_error();
                    }
                    let n = unsafe {
                        SSL_write(
                            tls.ssl,
                            data[used..].as_ptr().cast(),
                            (data.len() - used) as i32,
                        )
                    };
                    if n > 0 {
                        used += n as usize;
                    } else {
                        tls.retry(n, deadline)?;
                    }
                }
            }
        }
        deadline.check()
    }
    fn read(&mut self, buffer: &mut [u8], deadline: &Deadline<'_>) -> Result<usize> {
        loop {
            deadline.check()?;
            match self {
                Self::Plain(socket) => match socket.read(buffer) {
                    Ok(0) => return Ok(0),
                    Ok(n) => return Ok(n),
                    Err(e) if e.kind() == std::io::ErrorKind::WouldBlock => {
                        deadline.wait(socket.as_raw_fd(), libc::POLLIN)?
                    }
                    Err(_) => return Err("协议响应读取失败".into()),
                },
                Self::Tls(tls) => {
                    unsafe {
                        ERR_clear_error();
                    }
                    let n = unsafe {
                        SSL_read(tls.ssl, buffer.as_mut_ptr().cast(), buffer.len() as i32)
                    };
                    if n > 0 {
                        return Ok(n as usize);
                    }
                    tls.retry(n, deadline)?;
                }
            }
        }
    }
}
pub(crate) const UNREACHABLE: &str = "无法连接已选设备地址";
fn connect(endpoint: &Endpoint, tls: bool, deadline: &Deadline<'_>) -> Result<TcpStream> {
    deadline.check()?;
    let address = SocketAddr::new(
        endpoint.ip,
        if tls { endpoint.https } else { endpoint.http },
    );
    let socket = Socket::new(
        if address.is_ipv4() {
            Domain::IPV4
        } else {
            Domain::IPV6
        },
        Type::STREAM,
        Some(Protocol::TCP),
    )
    .map_err(|_| "无法创建协议连接")?;
    socket
        .set_nonblocking(true)
        .map_err(|_| "无法配置协议连接")?;
    match socket.connect(&address.into()) {
        Ok(()) => {}
        Err(e)
            if matches!(
                e.raw_os_error(),
                Some(libc::EINPROGRESS) | Some(libc::EALREADY)
            ) =>
        {
            loop {
                deadline.wait(socket.as_raw_fd(), libc::POLLOUT)?;
                if socket.peer_addr().is_ok() {
                    break;
                }
                if socket
                    .take_error()
                    .map_err(|_| "无法核对连接状态")?
                    .is_some()
                {
                    return Err(UNREACHABLE.into());
                }
            }
        }
        Err(_) => return Err(UNREACHABLE.into()),
    }
    Ok(socket.into())
}

pub(crate) trait Transport {
    fn get(
        &mut self,
        endpoint: &Endpoint,
        identity: &Identity,
        pin: Option<&[u8]>,
        path: &str,
        query: &str,
        deadline: &Deadline<'_>,
    ) -> Result<Vec<u8>>;
}
pub(crate) struct Network;
impl Transport for Network {
    fn get(
        &mut self,
        endpoint: &Endpoint,
        identity: &Identity,
        pin: Option<&[u8]>,
        path: &str,
        query: &str,
        deadline: &Deadline<'_>,
    ) -> Result<Vec<u8>> {
        check(
            matches!(
                path,
                "serverinfo" | "applist" | "pair" | "launch" | "resume"
            ),
            "此协议动作尚未迁移",
        )?;
        check(
            pin.is_some() || matches!(path, "pair" | "serverinfo"),
            "已配对协议不能回退明文 HTTP",
        )?;
        check(
            query.len() <= 65536 && !query.bytes().any(|b| b <= 32 || b >= 127),
            "协议查询编码无效",
        )?;
        let socket = connect(endpoint, pin.is_some(), deadline)?;
        let mut stream = if let Some(pin) = pin {
            Stream::Tls(Tls::connect(socket, identity, pin, deadline, None)?)
        } else {
            Stream::Plain(socket)
        };
        // Queries can include pairing secrets or stream AES keys. Never put them in an error/trace.
        let request=Secret(format!("GET /{path}?{query} HTTP/1.1\r\nHost: {}\r\nConnection: close\r\nAccept: application/xml\r\nContent-Length: 0\r\n\r\n",endpoint.authority(pin.is_some())).into_bytes());
        stream.write_all(&request.0, deadline)?;
        let mut bytes = Vec::new();
        let close_framed_pair = pin.is_none() && path == "pair";
        loop {
            if let Some(body) = response_frame(&bytes, 512 * 1024, false, close_framed_pair)? {
                deadline.check()?;
                return Ok(body.to_vec());
            }
            let mut chunk = [0u8; 4096];
            let n = stream.read(&mut chunk, deadline)?;
            if n == 0 {
                deadline.check()?;
                return response_frame(&bytes, 512 * 1024, true, close_framed_pair)?
                    .map(|body|body.to_vec()).ok_or("协议响应未完整接收".into());
            }
            bytes.extend_from_slice(&chunk[..n]);
        }
    }
}
fn response_limit(bytes: &[u8], limit: usize) -> Result<Option<&[u8]>> {
    response_frame(bytes, limit, false, false)
}
fn response_frame(bytes: &[u8], limit: usize, eof: bool, close_framed_pair: bool) -> Result<Option<&[u8]>> {
    response_with_connection(bytes, limit, eof, close_framed_pair)
        .map(|frame| frame.map(|(body, _)| body))
}
// The existing parser reports persistence together with its complete frame.
// No pipelining, extra bytes, new response parser or EOF reuse is introduced.
fn response_with_connection(bytes: &[u8], limit: usize, eof: bool, close_framed_pair: bool) -> Result<Option<(&[u8], bool)>> {
    check(bytes.len() <= 16384 + limit, "协议响应过大")?;
    let Some(split) = bytes.windows(4).position(|w| w == b"\r\n\r\n") else {
        check(!eof, "协议响应头未完整接收")?;
        check(bytes.len() <= 16384, "协议响应头过大")?;
        return Ok(None);
    };
    check(split + 4 <= 16384, "协议响应头过大")?;
    let text = std::str::from_utf8(&bytes[..split]).map_err(|_| "协议响应头编码无效")?;
    let mut lines = text.split("\r\n");
    let status: Vec<_> = lines.next().unwrap_or("").splitn(3, ' ').collect();
    check(
        status.len() >= 2 && matches!(status[0], "HTTP/1.0" | "HTTP/1.1"),
        "协议 HTTP 状态无效",
    )?;
    check(
        status[1] == "200",
        "设备拒绝请求或要求重定向，未跟随其他端点",
    )?;
    let mut length = None;
    let mut close = false;
    let mut keep_alive = false;
    for line in lines {
        check(
            !line.starts_with([' ', '\t']) && !line.contains(['\r', '\n', '\0']),
            "协议响应头无效",
        )?;
        let (name, value) = line.split_once(':').ok_or("协议响应头无效")?;
        let value = value.trim();
        check(
            !name.is_empty()
                && name
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b"!#$%&'*+-.^_`|~".contains(&c)),
            "协议响应头名称无效",
        )?;
        match name.to_ascii_lowercase().as_str() {
            "connection" => {
                for token in value.split(',').map(str::trim) {
                    close |= token.eq_ignore_ascii_case("close");
                    keep_alive |= token.eq_ignore_ascii_case("keep-alive");
                }
            }
            "content-length" => {
                let n = value.parse::<usize>().map_err(|_| "协议响应长度无效")?;
                check(
                    length.is_none() && n <= limit && n.to_string() == value,
                    "协议响应长度重复或无效",
                )?;
                length = Some(n);
            }
            "transfer-encoding" | "content-encoding" => {
                return Err("当前主机响应封装尚不支持".into())
            }
            _ => {}
        }
    }
    let body = &bytes[split + 4..];
    let Some(n) = length else {
        // Sunshine's asynchronous HTTP getservercert/reject response sets its
        // close flag before writing, and consequently has no Content-Length.
        // Only this fixed plaintext pairing route accepts EOF framing. TLS
        // and all other responses retain exact-length/truncation checks.
        check(close_framed_pair && body.len() <= limit, "协议响应缺少长度")?;
        return Ok(eof.then_some((body, false)));
    };
    check(body.len() <= n, "协议响应包含多余数据")?;
    check(!eof || body.len() == n, "协议响应未完整接收")?;
    Ok((body.len() == n).then_some((body, !eof && !close && (status[0] == "HTTP/1.1" || keep_alive))))
}

/// One connection, owned by one launch-bound FileChannel. The owner moves it
/// between serial jobs, never shares or concurrently calls its OpenSSL object.
#[derive(Default)]
pub(crate) struct BitrateConnection {
    idle: Option<(u64, Stream)>,
}
// OpenSSL 3 objects can move between threads when used exclusively. This type
// has no Clone/Sync, exposes only &mut operations, and owns the SSL, SSL_CTX and
// socket until the complete response has been consumed or the operation ends.
unsafe impl Send for BitrateConnection {}
impl BitrateConnection {
    pub(crate) fn clear(&mut self) { self.idle = None; }
    pub(crate) fn post(
        &mut self, endpoint: &Endpoint, identity: &Identity, pin: &[u8],
        body: &serde_json::Value, cancelled: &AtomicBool, session_cancelled: &AtomicBool,
    ) -> Result<serde_json::Value> {
        static NEXT_CONNECTION: AtomicU64 = AtomicU64::new(1);
        let deadline = Deadline { until: Instant::now() + Duration::from_secs(4), cancelled,
            also_cancelled: Some(session_cancelled) };
        let mut trace = BitrateTrace::new("bitrate", body, cancelled, session_cancelled, deadline.until);
        // Take before any fallible step: every cancellation/error discards the
        // connection. There is exactly one send; an unknown set is not retried.
        let idle = self.idle.take();
        deadline.check()?;
        let payload = Secret(serde_json::to_vec(body).map_err(|_| "files_invalid_request")?);
        check(payload.0.len() <= 8192, "private_request_limit")?;
        let (id, mut stream) = if let Some((id, stream)) = idle {
            trace.connection(id, true);
            (id, stream)
        } else {
            let id = NEXT_CONNECTION.fetch_add(1, Ordering::Relaxed);
            trace.connection(id, false);
            trace.mark("tcp_start_us");
            let socket = connect(endpoint, true, &deadline)?;
            trace.mark("tcp_complete_us");
            trace.mark("tls_prepare_start_us");
            let stream = Stream::Tls(Tls::connect(socket, identity, pin, &deadline, Some(&mut trace))?);
            trace.mark("tls_ready_us");
            (id, stream)
        };
        let mut request = Secret(format!("POST /farloom/bitrate/v1 HTTP/1.1\r\nHost: {}\r\nConnection: keep-alive\r\nAccept: application/json\r\nContent-Type: application/json\r\nContent-Length: {}\r\n\r\n", endpoint.authority(true), payload.0.len()).into_bytes());
        request.0.extend_from_slice(&payload.0);
        trace.mark("request_write_start_us");
        stream.write_all(&request.0, &deadline)?;
        trace.mark("request_write_complete_us");
        let mut bytes = Vec::new();
        loop {
            if let Some(line) = bytes.windows(2).position(|w| w == b"\r\n") {
                if matches!(bytes[..line].split(|b| *b == b' ').nth(1), Some(b"404" | b"405")) {
                    return Err("files_unsupported".into());
                }
            }
            if let Some((body, reusable)) = response_with_connection(&bytes, 8192, false, false)? {
                trace.mark("response_complete_us");
                deadline.check()?;
                let value: serde_json::Value = serde_json::from_slice(body).map_err(|_| "files_invalid_response")?;
                check(value.is_object(), "files_invalid_response")?;
                trace.success(&value);
                trace.retained(reusable);
                if reusable { self.idle = Some((id, stream)); }
                return Ok(value);
            }
            let mut chunk = [0u8; 4096];
            let size = stream.read(&mut chunk, &deadline)?;
            check(size != 0, "协议响应未完整接收")?;
            trace.first_byte();
            bytes.extend_from_slice(&chunk[..size]);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn asynchronous_pairing_accepts_bounded_eof_only_on_explicit_http_route() {
        let bytes=b"HTTP/1.1 200 OK\r\n\r\n<root status_code=\"200\"><paired>1</paired></root>";
        assert!(response_frame(bytes,512*1024,false,true).unwrap().is_none());
        assert!(response_frame(bytes,512*1024,true,true).unwrap().is_some());
        assert!(response_frame(bytes,512*1024,true,false).is_err());
        assert!(response_frame(b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nxx",512*1024,true,true).is_err());
        assert!(response_frame(b"HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nxx",512*1024,true,true).is_err());
    }
    use std::net::{IpAddr, Ipv4Addr, TcpListener};
    #[link(name = "ssl")]
    extern "C" {
        fn TLS_server_method() -> Ptr;
        fn SSL_accept(ssl: Ptr) -> c_int;
    }
    fn fixture(
        server: Identity,
        client_pem: Vec<u8>,
    ) -> (Endpoint, std::thread::JoinHandle<(bool, usize)>) {
        let listener = TcpListener::bind((Ipv4Addr::LOCALHOST, 0)).unwrap();
        let port = listener.local_addr().unwrap().port();
        let worker = std::thread::spawn(move || {
            let (socket, _) = listener.accept().unwrap();
            socket
                .set_read_timeout(Some(Duration::from_secs(2)))
                .unwrap();
            socket
                .set_write_timeout(Some(Duration::from_secs(2)))
                .unwrap();
            let cert = Certificate::parse(&server.certificate).unwrap();
            let key = Key::parse(&server.key.0).unwrap();
            let client = Certificate::parse(&client_pem).unwrap();
            unsafe {
                let ctx = SSL_CTX_new(TLS_server_method());
                assert!(!ctx.is_null());
                assert_eq!(SSL_CTX_use_certificate(ctx, cert.0), 1);
                assert_eq!(SSL_CTX_use_PrivateKey(ctx, key.0), 1);
                assert_eq!(
                    X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx), client.0),
                    1
                );
                SSL_CTX_set_verify(ctx, 3, None);
                let ssl = SSL_new(ctx);
                assert!(!ssl.is_null());
                assert_eq!(SSL_set_fd(ssl, socket.as_raw_fd()), 1);
                let (mut authenticated, mut size) = (false, 0);
                if SSL_accept(ssl) == 1 {
                    let peer = Certificate(SSL_get1_peer_certificate(ssl));
                    authenticated =
                        !peer.0.is_null() && peer.der().unwrap() == client.der().unwrap();
                    let mut bytes = Vec::new();
                    let mut buffer = [0u8; 4096];
                    while !bytes.windows(4).any(|w| w == b"\r\n\r\n") {
                        let n = SSL_read(ssl, buffer.as_mut_ptr().cast(), buffer.len() as i32);
                        if n <= 0 {
                            break;
                        }
                        bytes.extend_from_slice(&buffer[..n as usize]);
                    }
                    size = bytes.len();
                    if size > 0 {
                        let body = b"<root status_code=\"200\"/>";
                        let mut reply = format!(
                            "HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
                            body.len()
                        )
                        .into_bytes();
                        reply.extend_from_slice(body);
                        SSL_write(ssl, reply.as_ptr().cast(), reply.len() as i32);
                    }
                }
                SSL_free(ssl);
                SSL_CTX_free(ctx);
                (authenticated, size)
            }
        });
        (
            Endpoint {
                ip: IpAddr::V4(Ipv4Addr::LOCALHOST),
                http: 47989,
                https: port,
                selected: "127.0.0.1".into(),
            },
            worker,
        )
    }
    #[test]
    fn actual_mtls_preserves_client_identity_and_rejects_wrong_host_before_http() {
        let client = Identity::generate().unwrap();
        let server = Identity::generate().unwrap();
        let pin = server.certificate.clone();
        let (endpoint, worker) = fixture(server, client.certificate.clone());
        let cancel = AtomicBool::new(false);
        let response = Network
            .get(
                &endpoint,
                &client,
                Some(&pin),
                "serverinfo",
                "uniqueid=fixture",
                &Deadline {
                    until: Instant::now() + Duration::from_secs(3),
                    cancelled: &cancel,
                    also_cancelled: None,
                },
            )
            .unwrap();
        assert_eq!(response, b"<root status_code=\"200\"/>");
        let (authenticated, size) = worker.join().unwrap();
        assert!(authenticated && size > 0);
        let server = Identity::generate().unwrap();
        let (endpoint, worker) = fixture(server, client.certificate.clone());
        assert!(Network
            .get(
                &endpoint,
                &client,
                Some(&pin),
                "serverinfo",
                "uniqueid=fixture",
                &Deadline {
                    until: Instant::now() + Duration::from_secs(3),
                    cancelled: &cancel,
                    also_cancelled: None,
                }
            )
            .is_err());
        assert_eq!(worker.join().unwrap().1, 0);
    }
}

/// File data uses the same exact-leaf mTLS code as authenticated controller
/// launch. There is no proxy, DNS, redirect, client-selected URL or HTTP fallback.
pub(crate) fn post_files(
    endpoint: &Endpoint, identity: &Identity, pin: &[u8], body: &serde_json::Value,
    cancelled: &AtomicBool, session_cancelled: &AtomicBool, timeout: Duration,
) -> Result<serde_json::Value> {
    check(body.is_object() && matches!(body["op"].as_str(), Some("capabilities" | "open" | "write" | "file" | "read" | "commit" | "cancel")), "files_invalid_operation")?;
    post_private(endpoint, identity, pin, "files", body, cancelled, session_cancelled, timeout)
}
pub(crate) fn post_private(
    endpoint: &Endpoint, identity: &Identity, pin: &[u8], service: &str, body: &serde_json::Value,
    cancelled: &AtomicBool, session_cancelled: &AtomicBool, timeout: Duration,
) -> Result<serde_json::Value> {
    check(matches!(service, "files" | "clipboard" | "bitrate"), "invalid_private_service")?;
    let limit = if service == "bitrate" { 8192 } else if service == "clipboard" { 131072 } else { 1024 * 1024 };
    let deadline = Deadline { until: Instant::now() + timeout, cancelled, also_cancelled: Some(session_cancelled) };
    let mut trace = BitrateTrace::new(service, body, cancelled, session_cancelled, deadline.until);
    deadline.check()?;
    let payload = Secret(serde_json::to_vec(body).map_err(|_| "files_invalid_request")?);
    check(payload.0.len() <= limit, "private_request_limit")?;
    trace.mark("tcp_start_us");
    let socket = connect(endpoint, true, &deadline)?;
    trace.mark("tcp_complete_us");
    trace.mark("tls_prepare_start_us");
    let mut stream = Stream::Tls(Tls::connect(socket, identity, pin, &deadline, Some(&mut trace))?);
    trace.mark("tls_ready_us");
    let mut request = Secret(format!("POST /farloom/{service}/v1 HTTP/1.1\r\nHost: {}\r\nConnection: close\r\nAccept: application/json\r\nContent-Type: application/json\r\nContent-Length: {}\r\n\r\n", endpoint.authority(true), payload.0.len()).into_bytes());
    request.0.extend_from_slice(&payload.0);
    trace.mark("request_write_start_us");
    stream.write_all(&request.0, &deadline)?;
    trace.mark("request_write_complete_us");
    let mut bytes = Vec::new();
    loop {
        if let Some(line) = bytes.windows(2).position(|w| w == b"\r\n") {
            if matches!(bytes[..line].split(|b| *b == b' ').nth(1), Some(b"404" | b"405")) { return Err("files_unsupported".into()); }
        }
        if let Some(body) = response_limit(&bytes, limit)? {
            trace.mark("response_complete_us");
            deadline.check()?;
            let value: serde_json::Value = serde_json::from_slice(body).map_err(|_| "files_invalid_response")?;
            check(value.is_object(), "files_invalid_response")?;
            trace.success(&value);
            return Ok(value);
        }
        let mut chunk = [0u8; 4096];
        let size = stream.read(&mut chunk, &deadline)?;
        check(size != 0, "协议响应未完整接收")?;
        trace.first_byte();
        bytes.extend_from_slice(&chunk[..size]);
    }
}
