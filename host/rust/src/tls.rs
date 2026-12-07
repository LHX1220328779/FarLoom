//! Small OpenSSL 3 adapter. No subprocess, global trust store or accept-all callback.
//! The only trust anchor is the profile leaf; no HTTP bytes precede exact leaf comparison.
use crate::{ensure, Result};
use libc::{c_char, c_int, c_long, c_void};
use std::net::TcpStream;
use std::os::fd::AsRawFd;
use std::ptr;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

type Ptr = *mut c_void;
#[link(name = "ssl")]
extern "C" {
    fn TLS_client_method() -> Ptr;
    fn SSL_CTX_new(method: Ptr) -> Ptr;
    fn SSL_CTX_free(ctx: Ptr);
    fn SSL_CTX_ctrl(ctx: Ptr, cmd: c_int, arg: c_long, ptr: Ptr) -> c_long;
    fn SSL_CTX_set_verify(
        ctx: Ptr,
        mode: c_int,
        callback: Option<unsafe extern "C" fn(c_int, Ptr) -> c_int>,
    );
    fn SSL_CTX_get_cert_store(ctx: Ptr) -> Ptr;
    fn SSL_new(ctx: Ptr) -> Ptr;
    fn SSL_free(ssl: Ptr);
    fn SSL_set_fd(ssl: Ptr, fd: c_int) -> c_int;
    fn SSL_connect(ssl: Ptr) -> c_int;
    fn SSL_get_error(ssl: Ptr, result: c_int) -> c_int;
    fn SSL_get_verify_result(ssl: Ptr) -> c_long;
    fn SSL_get1_peer_certificate(ssl: Ptr) -> Ptr;
    fn SSL_read(ssl: Ptr, buffer: Ptr, length: c_int) -> c_int;
    fn SSL_write(ssl: Ptr, buffer: *const c_void, length: c_int) -> c_int;
}
#[link(name = "crypto")]
extern "C" {
    fn BIO_new_mem_buf(buffer: *const c_void, length: c_int) -> Ptr;
    fn BIO_free(bio: Ptr) -> c_int;
    fn PEM_read_bio_X509(bio: Ptr, out: *mut Ptr, callback: Ptr, userdata: Ptr) -> Ptr;
    fn PEM_read_bio_PrivateKey(
        bio: Ptr,
        out: *mut Ptr,
        callback: Option<unsafe extern "C" fn(*mut c_char, c_int, c_int, Ptr) -> c_int>,
        userdata: Ptr,
    ) -> Ptr;
    fn X509_free(cert: Ptr);
    fn EVP_PKEY_free(key: Ptr);
    fn X509_check_private_key(cert: Ptr, key: Ptr) -> c_int;
    fn X509_STORE_add_cert(store: Ptr, cert: Ptr) -> c_int;
    fn i2d_X509(cert: Ptr, out: *mut *mut u8) -> c_int;
    fn SHA256(buffer: *const u8, length: usize, output: *mut u8) -> *mut u8;
    fn RAND_bytes(buffer: *mut u8, length: c_int) -> c_int;
    fn ERR_clear_error();
}

struct Certificate(Ptr);
impl Drop for Certificate {
    fn drop(&mut self) {
        unsafe { X509_free(self.0) }
    }
}
impl Certificate {
    fn parse(pem: &[u8]) -> Result<Self> {
        ensure(pem.len() <= 16384, "证书过大")?;
        let text = std::str::from_utf8(pem).map_err(|_| "证书编码无效")?.trim();
        ensure(
            text.starts_with("-----BEGIN CERTIFICATE-----")
                && text.ends_with("-----END CERTIFICATE-----")
                && text.matches("-----BEGIN CERTIFICATE-----").count() == 1
                && text.matches("-----END CERTIFICATE-----").count() == 1,
            "需要唯一的本机证书",
        )?;
        // BIO borrows pem only until PEM_read_bio_X509 returns.
        unsafe {
            let bio = BIO_new_mem_buf(pem.as_ptr().cast(), pem.len() as c_int);
            ensure(!bio.is_null(), "无法读取证书")?;
            let cert = PEM_read_bio_X509(bio, ptr::null_mut(), ptr::null_mut(), ptr::null_mut());
            BIO_free(bio);
            ensure(!cert.is_null(), "本机证书无效")?;
            Ok(Self(cert))
        }
    }
    fn der(&self) -> Result<Vec<u8>> {
        unsafe {
            let n = i2d_X509(self.0, ptr::null_mut());
            ensure(n > 0 && n <= 16384, "证书编码无效")?;
            let mut out = vec![0u8; n as usize];
            let mut cursor = out.as_mut_ptr();
            ensure(i2d_X509(self.0, &mut cursor) == n, "证书编码失败")?;
            Ok(out)
        }
    }
}
pub(crate) fn der(pem: &[u8]) -> Result<Vec<u8>> {
    Certificate::parse(pem)?.der()
}
pub(crate) fn leaf(pem: &[u8]) -> Result<String> {
    let der = der(pem)?;
    let mut digest = [0; 32];
    unsafe {
        SHA256(der.as_ptr(), der.len(), digest.as_mut_ptr());
    }
    Ok(digest.iter().map(|b| format!("{b:02x}")).collect())
}
unsafe extern "C" fn no_password(_: *mut c_char, _: c_int, _: c_int, _: Ptr) -> c_int {
    0
}
pub(crate) fn check_key(pem: &[u8], key: &[u8]) -> Result<()> {
    let cert = Certificate::parse(pem)?;
    ensure(key.len() <= 16384, "本机私钥过大")?;
    unsafe {
        let bio = BIO_new_mem_buf(key.as_ptr().cast(), key.len() as c_int);
        ensure(!bio.is_null(), "无法读取本机私钥")?;
        let key = PEM_read_bio_PrivateKey(bio, ptr::null_mut(), Some(no_password), ptr::null_mut());
        BIO_free(bio);
        ensure(!key.is_null(), "本机私钥无效，未生成替代身份")?;
        let valid = X509_check_private_key(cert.0, key) == 1;
        EVP_PKEY_free(key);
        ensure(valid, "本机证书与私钥不匹配，未替换身份")
    }
}
pub(crate) fn random<const N: usize>() -> Result<[u8; N]> {
    let mut bytes = [0; N];
    ensure(
        unsafe { RAND_bytes(bytes.as_mut_ptr(), N as c_int) } == 1,
        "无法安全生成本机身份",
    )?;
    Ok(bytes)
}

pub(crate) struct Tls {
    ssl: Ptr,
    ctx: Ptr,
    socket: TcpStream,
    deadline: Instant,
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
    pub(crate) fn connect(
        socket: TcpStream,
        pem: &[u8],
        deadline: Instant,
        cancel: &AtomicBool,
    ) -> Result<Self> {
        let cert = Certificate::parse(pem)?;
        let expected = cert.der()?;
        socket
            .set_nonblocking(true)
            .map_err(|_| "无法配置管理连接")?;
        let mut tls = unsafe {
            let ctx = SSL_CTX_new(TLS_client_method());
            ensure(!ctx.is_null(), "无法准备 TLS")?;
            // TLS 1.2 minimum; normal chain/time verification with one explicit trust anchor.
            if SSL_CTX_ctrl(ctx, 123, 0x0303, ptr::null_mut()) != 1
                || X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx), cert.0) != 1
            {
                SSL_CTX_free(ctx);
                return Err("无法固定本机 TLS 身份".into());
            }
            SSL_CTX_set_verify(ctx, 1, None);
            let ssl = SSL_new(ctx);
            if ssl.is_null() {
                SSL_CTX_free(ctx);
                return Err("无法准备 TLS".into());
            }
            let tls = Self {
                ssl,
                ctx,
                socket,
                deadline,
            };
            ensure(
                SSL_set_fd(ssl, tls.socket.as_raw_fd()) == 1,
                "无法准备 TLS 连接",
            )?;
            tls
        };
        loop {
            tls.check(cancel)?;
            unsafe {
                ERR_clear_error();
            }
            let result = unsafe { SSL_connect(tls.ssl) };
            if result == 1 {
                break;
            }
            tls.retry(result, cancel)?;
        }
        let peer = Certificate(unsafe { SSL_get1_peer_certificate(tls.ssl) });
        ensure(!peer.0.is_null(), "本机管理端未提供证书，未发送凭据")?;
        ensure(
            unsafe { SSL_get_verify_result(tls.ssl) } == 0 && peer.der()? == expected,
            "本机管理证书不符或已过期，未发送凭据",
        )?;
        Ok(tls)
    }
    fn check(&self, cancel: &AtomicBool) -> Result<()> {
        ensure(!cancel.load(Ordering::Acquire), "操作已取消")?;
        ensure(
            Instant::now() < self.deadline,
            "本机管理请求超时；结果未确认",
        )
    }
    fn retry(&mut self, result: c_int, cancel: &AtomicBool) -> Result<()> {
        let error = unsafe { SSL_get_error(self.ssl, result) };
        let events = match error {
            2 => libc::POLLIN,
            3 => libc::POLLOUT,
            _ => return Err("无法验证或完整读取本机管理服务".into()),
        };
        self.check(cancel)?;
        let mut fd = libc::pollfd {
            fd: self.socket.as_raw_fd(),
            events,
            revents: 0,
        };
        let remaining = self
            .deadline
            .saturating_duration_since(Instant::now())
            .min(Duration::from_millis(100));
        let n = unsafe { libc::poll(&mut fd, 1, remaining.as_millis().max(1) as c_int) };
        ensure(
            n >= 0 || std::io::Error::last_os_error().kind() == std::io::ErrorKind::Interrupted,
            "管理连接等待失败",
        )
    }
    pub(crate) fn write_all(&mut self, data: &[u8], cancel: &AtomicBool) -> Result<()> {
        let mut sent = 0;
        while sent < data.len() {
            self.check(cancel)?;
            unsafe {
                ERR_clear_error();
            }
            let n = unsafe {
                SSL_write(
                    self.ssl,
                    data[sent..].as_ptr().cast(),
                    (data.len() - sent) as c_int,
                )
            };
            if n > 0 {
                sent += n as usize;
            } else {
                self.retry(n, cancel)?;
            }
        }
        Ok(())
    }
    pub(crate) fn read(&mut self, bytes: &mut [u8], cancel: &AtomicBool) -> Result<usize> {
        loop {
            self.check(cancel)?;
            unsafe {
                ERR_clear_error();
            }
            let n = unsafe { SSL_read(self.ssl, bytes.as_mut_ptr().cast(), bytes.len() as c_int) };
            if n > 0 {
                return Ok(n as usize);
            }
            self.retry(n, cancel)?;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::CString;
    use std::net::TcpListener;
    use std::path::PathBuf;
    use std::process::{Command, Stdio};

    #[link(name = "ssl")]
    extern "C" {
        fn TLS_server_method() -> Ptr;
        fn SSL_CTX_use_certificate_file(ctx: Ptr, path: *const c_char, kind: c_int) -> c_int;
        fn SSL_CTX_use_PrivateKey_file(ctx: Ptr, path: *const c_char, kind: c_int) -> c_int;
        fn SSL_accept(ssl: Ptr) -> c_int;
    }
    struct Fixture {
        path: PathBuf,
    }
    impl Fixture {
        fn new() -> Self {
            let path = crate::profile::temp_dir();
            let status = Command::new("/usr/bin/openssl")
                .args([
                    "req",
                    "-x509",
                    "-newkey",
                    "rsa:2048",
                    "-nodes",
                    "-sha256",
                    "-days",
                    "1",
                    "-subj",
                    "/CN=farloom-synthetic-test",
                ])
                .arg("-keyout")
                .arg(path.join("key.pem"))
                .arg("-out")
                .arg(path.join("cert.pem"))
                .stdin(Stdio::null())
                .stdout(Stdio::null())
                .stderr(Stdio::null())
                .status()
                .unwrap();
            assert!(status.success());
            Self { path }
        }
        fn pem(&self) -> Vec<u8> {
            std::fs::read(self.path.join("cert.pem")).unwrap()
        }
        fn server(&self) -> (std::net::SocketAddr, std::thread::JoinHandle<usize>) {
            let listener = TcpListener::bind((std::net::Ipv4Addr::LOCALHOST, 0)).unwrap();
            let address = listener.local_addr().unwrap();
            let certificate = CString::new(self.path.join("cert.pem").to_str().unwrap()).unwrap();
            let key = CString::new(self.path.join("key.pem").to_str().unwrap()).unwrap();
            let worker = std::thread::spawn(move || {
                let (stream, _) = listener.accept().unwrap();
                stream
                    .set_read_timeout(Some(Duration::from_secs(2)))
                    .unwrap();
                stream
                    .set_write_timeout(Some(Duration::from_secs(2)))
                    .unwrap();
                unsafe {
                    let ctx = SSL_CTX_new(TLS_server_method());
                    assert!(!ctx.is_null());
                    assert_eq!(
                        SSL_CTX_use_certificate_file(ctx, certificate.as_ptr(), 1),
                        1
                    );
                    assert_eq!(SSL_CTX_use_PrivateKey_file(ctx, key.as_ptr(), 1), 1);
                    let ssl = SSL_new(ctx);
                    assert!(!ssl.is_null());
                    assert_eq!(SSL_set_fd(ssl, stream.as_raw_fd()), 1);
                    let mut read = 0;
                    if SSL_accept(ssl) == 1 {
                        let mut buffer = [0u8; 256];
                        let n = SSL_read(ssl, buffer.as_mut_ptr().cast(), buffer.len() as i32);
                        if n > 0 {
                            read = n as usize;
                        }
                    }
                    SSL_free(ssl);
                    SSL_CTX_free(ctx);
                    read
                }
            });
            (address, worker)
        }
    }
    impl Drop for Fixture {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.path);
        }
    }
    #[test]
    fn exact_certificate_is_required_before_application_bytes() {
        let expected = Fixture::new();
        let substituted = Fixture::new();
        let (address, server) = substituted.server();
        let socket = TcpStream::connect(address).unwrap();
        let cancel = AtomicBool::new(false);
        assert!(Tls::connect(
            socket,
            &expected.pem(),
            Instant::now() + Duration::from_secs(2),
            &cancel
        )
        .is_err());
        assert_eq!(server.join().unwrap(), 0);
        assert!(check_key(
            &expected.pem(),
            &std::fs::read(substituted.path.join("key.pem")).unwrap()
        )
        .is_err());
    }
    #[test]
    fn pinned_leaf_and_matching_key_accept_normal_tls() {
        let fixture = Fixture::new();
        let (address, server) = fixture.server();
        let socket = TcpStream::connect(address).unwrap();
        let cancel = AtomicBool::new(false);
        let mut tls = Tls::connect(
            socket,
            &fixture.pem(),
            Instant::now() + Duration::from_secs(2),
            &cancel,
        )
        .unwrap();
        tls.write_all(b"synthetic", &cancel).unwrap();
        drop(tls);
        assert_eq!(server.join().unwrap(), 9);
        check_key(
            &fixture.pem(),
            &std::fs::read(fixture.path.join("key.pem")).unwrap(),
        )
        .unwrap();
    }
}
