use crate::{ensure, network, tls, Result};
use base64::{engine::general_purpose::STANDARD, Engine};
use serde_json::Value;
use socket2::{Domain, Protocol, Socket, Type};
use std::net::{Ipv4Addr, SocketAddr, TcpStream};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

const MAX_HEADER: usize = 16384;
const MAX_BODY: usize = 65536;

pub(crate) struct Api {
    address: Ipv4Addr,
    pem: Vec<u8>,
    auth: String,
}
pub(crate) enum Reply {
    Json(Value),
    NeedsSetup,
}
impl Api {
    pub(crate) fn new(
        address: Ipv4Addr,
        pem: Vec<u8>,
        username: &str,
        password: &str,
    ) -> Result<Self> {
        ensure(
            username == "farloom-local"
                && password.len() >= 48
                && password.len() <= 1024
                && !password.chars().any(char::is_control),
            "本机管理身份无效",
        )?;
        tls::der(&pem)?;
        Ok(Self {
            address,
            pem,
            auth: STANDARD.encode(format!("{username}:{password}")),
        })
    }
    pub(crate) fn probe(&self, cancel: &AtomicBool) -> Result<Reply> {
        self.exchange("GET", "/api/pin", &Value::Null, None, true, true, cancel)
    }
    pub(crate) fn get(&self, path: &str, cancel: &AtomicBool) -> Result<Value> {
        self.json("GET", path, &Value::Null, None, true, cancel)
    }
    pub(crate) fn post(
        &self,
        path: &str,
        body: &Value,
        token: &str,
        cancel: &AtomicBool,
    ) -> Result<Value> {
        self.json("POST", path, body, Some(token), true, cancel)
    }
    pub(crate) fn reject_pairing(&self, body: &Value, token: &str, cancel: &AtomicBool) -> Result<Value> {
        self.json("DELETE", "/api/pin", body, Some(token), true, cancel)
    }
    pub(crate) fn setup(&self, body: &Value, cancel: &AtomicBool) -> Result<()> {
        ensure(self.address == Ipv4Addr::LOCALHOST, "初始化仅允许回环地址")?;
        let response = self.json("POST", "/api/password", body, None, false, cancel)?;
        ensure(response["status"] == true, "主机未确认管理身份初始化")
    }
    fn json(
        &self,
        method: &str,
        path: &str,
        body: &Value,
        token: Option<&str>,
        authenticate: bool,
        cancel: &AtomicBool,
    ) -> Result<Value> {
        match self.exchange(method, path, body, token, authenticate, false, cancel)? {
            Reply::Json(value) => Ok(value),
            Reply::NeedsSetup => Err("本机管理身份尚未就绪".into()),
        }
    }
    fn exchange(
        &self,
        method: &str,
        path: &str,
        body: &Value,
        token: Option<&str>,
        authenticate: bool,
        probe: bool,
        cancel: &AtomicBool,
    ) -> Result<Reply> {
        ensure(
            (method == "GET"
                && matches!(path, "/api/pin" | "/api/clients/list" | "/api/csrf-token"))
                || (method == "POST"
                    && matches!(
                        path,
                        "/api/pin"
                            | "/api/password"
                            | "/api/clients/unpair"
                            | "/api/clients/update"
                            | "/api/files"
                            | "/api/account/leases"
                    )) || (method == "DELETE" && path == "/api/pin"),
            "此管理接口尚未迁移",
        )?;
        ensure(
            authenticate
                || (method == "POST"
                    && path == "/api/password"
                    && self.address == Ipv4Addr::LOCALHOST),
            "此动作需要管理认证",
        )?;
        if method != "GET" && path != "/api/password" {
            ensure(
                token.is_some_and(|s| {
                    !s.is_empty() && s.len() <= 4096 && s.bytes().all(|c| (33..=126).contains(&c))
                }),
                "管理动作缺少有效授权令牌",
            )?;
        }
        ensure(!cancel.load(Ordering::Acquire), "操作已取消")?;
        ensure(
            network::is_local(self.address)?,
            "管理地址已不属于本机，未发送凭据",
        )?;
        let deadline = Instant::now()
            + Duration::from_secs(if method == "POST" && path == "/api/pin" {
                20
            } else {
                5
            });
        let socket = Socket::new(Domain::IPV4, Type::STREAM, Some(Protocol::TCP))
            .map_err(|_| "无法创建管理连接")?;
        socket
            .bind(&SocketAddr::from((Ipv4Addr::LOCALHOST, 0)).into())
            .map_err(|_| "无法绑定回环管理来源")?;
        // A local endpoint must answer immediately; there is no proxy, DNS or remote fallback.
        socket
            .connect_timeout(
                &SocketAddr::from((self.address, 47990)).into(),
                Duration::from_millis(250),
            )
            .map_err(|_| "无法连接本机管理服务")?;
        let stream: TcpStream = socket.into();
        ensure(
            stream.local_addr().map_err(|_| "无法核实管理来源")?.ip() == Ipv4Addr::LOCALHOST,
            "管理来源不是回环地址，未发送凭据",
        )?;
        let mut tls = tls::Tls::connect(stream, &self.pem, deadline, cancel)?;
        // Construct authentication only after the exact certificate was verified.
        let payload = if method != "GET" {
            serde_json::to_vec(body).map_err(|_| "无法编码管理请求")?
        } else {
            Vec::new()
        };
        ensure(payload.len() <= MAX_BODY, "管理请求过大")?;
        let mut header = format!("{method} {path} HTTP/1.1\r\nHost: {}:47990\r\nConnection: close\r\nAccept: application/json\r\nContent-Type: application/json\r\nContent-Length: {}\r\n", self.address, payload.len());
        if authenticate {
            header.push_str("Authorization: Basic ");
            header.push_str(&self.auth);
            header.push_str("\r\n");
        }
        if let Some(token) = token {
            header.push_str("X-CSRF-Token: ");
            header.push_str(token);
            header.push_str("\r\n");
        }
        header.push_str("\r\n");
        let mut request = header.into_bytes();
        request.extend_from_slice(&payload);
        tls.write_all(&request, cancel)?;
        // Never include request bytes, API error bodies, credentials or PINs in diagnostics.
        let mut buffer = Vec::new();
        loop {
            if let Some(reply) = parse_reply(&buffer, probe && self.address == Ipv4Addr::LOCALHOST)?
            {
                return Ok(reply);
            }
            let mut chunk = [0; 4096];
            let n = tls.read(&mut chunk, cancel)?;
            buffer.extend_from_slice(&chunk[..n]);
        }
    }
}

pub(crate) fn parse_reply(bytes: &[u8], allow_setup: bool) -> Result<Option<Reply>> {
    ensure(bytes.len() <= MAX_HEADER + MAX_BODY, "管理响应过大")?;
    let Some(split) = bytes.windows(4).position(|w| w == b"\r\n\r\n") else {
        ensure(bytes.len() <= MAX_HEADER, "管理响应头过大")?;
        return Ok(None);
    };
    ensure(split + 4 <= MAX_HEADER, "管理响应头过大")?;
    let text = std::str::from_utf8(&bytes[..split]).map_err(|_| "管理响应头编码无效")?;
    let mut lines = text.split("\r\n");
    let status: Vec<_> = lines.next().unwrap_or("").splitn(3, ' ').collect();
    ensure(
        status.len() >= 2 && matches!(status[0], "HTTP/1.1" | "HTTP/1.0"),
        "管理响应状态无效",
    )?;
    let setup = allow_setup && status[1] == "307";
    ensure(
        setup || status[1] == "200",
        "管理服务未接受请求；结果未确认",
    )?;
    let mut length = None;
    let mut location = None;
    for line in lines {
        ensure(
            !line.starts_with([' ', '\t'])
                && !line.chars().any(|c| c == '\r' || c == '\n' || c == '\0'),
            "管理响应头无效",
        )?;
        let (name, value) = line.split_once(':').ok_or("管理响应头无效")?;
        ensure(
            !name.is_empty()
                && name
                    .bytes()
                    .all(|c| c.is_ascii_alphanumeric() || b"!#$%&'*+-.^_`|~".contains(&c)),
            "管理响应头名称无效",
        )?;
        let value = value.trim();
        match name.to_ascii_lowercase().as_str() {
            "transfer-encoding" => return Err("不接受不确定长度的管理响应".into()),
            "content-length" => {
                let n: usize = value.parse().map_err(|_| "管理响应长度无效")?;
                ensure(
                    length.is_none() && n <= MAX_BODY && n.to_string() == value,
                    "管理响应长度无效",
                )?;
                length = Some(n);
            }
            "location" => {
                ensure(location.is_none(), "管理响应位置重复")?;
                location = Some(value);
            }
            _ => {}
        }
    }
    let length = length.ok_or("管理响应缺少长度")?;
    ensure(
        !setup || (location == Some("/welcome") && length == 0),
        "管理身份初始化响应无效",
    )?;
    let body = &bytes[split + 4..];
    ensure(body.len() <= length, "管理响应包含多余数据")?;
    if body.len() != length {
        return Ok(None);
    }
    if setup {
        return Ok(Some(Reply::NeedsSetup));
    }
    let json: Value = serde_json::from_slice(body).map_err(|_| "管理响应不是有效 JSON")?;
    ensure(json.is_object(), "管理响应不是对象")?;
    Ok(Some(Reply::Json(json)))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn management_framing_and_setup_are_fail_closed() {
        assert!(matches!(
            parse_reply(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}", false).unwrap(),
            Some(Reply::Json(_))
        ));
        assert!(
            parse_reply(b"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\n{}", false)
                .unwrap()
                .is_none()
        );
        for response in [
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\n{}",
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nTransfer-Encoding: chunked\r\n\r\n{}",
            "HTTP/1.1 200 OK\r\nContent-Length: 02\r\n\r\n{}",
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}x",
            "HTTP/1.1 401 Unauthorized\r\nContent-Length: 2\r\n\r\n{}",
            "HTTP/1.1 307 Redirect\r\nContent-Length: 0\r\nLocation: https://elsewhere/welcome\r\n\r\n",
        ] { assert!(parse_reply(response.as_bytes(), true).is_err()); }
        let setup = b"HTTP/1.1 307 Redirect\r\nLocation: /welcome\r\nContent-Length: 0\r\n\r\n";
        assert!(parse_reply(setup, false).is_err());
        assert!(matches!(
            parse_reply(setup, true).unwrap(),
            Some(Reply::NeedsSetup)
        ));
    }
}
