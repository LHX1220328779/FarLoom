//! GameStream's existing RSA/SHA-256 and AES-128-ECB pairing primitives, via OpenSSL 3.
//! No shell, Qt object, secret argument or global TLS verification override.
use crate::{check, Result};
use libc::{c_char, c_int, c_long, c_void};
use std::ptr;

pub(crate) type Ptr = *mut c_void;
pub(crate) type Password = Option<unsafe extern "C" fn(*mut c_char, c_int, c_int, Ptr) -> c_int>;
#[link(name = "crypto")]
extern "C" {
    fn BIO_new_mem_buf(data: *const c_void, len: c_int) -> Ptr;
    fn BIO_new(method: Ptr) -> Ptr;
    fn BIO_s_mem() -> Ptr;
    fn BIO_ctrl_pending(bio: Ptr) -> usize;
    fn BIO_read(bio: Ptr, out: Ptr, len: c_int) -> c_int;
    fn BIO_free(bio: Ptr) -> c_int;
    fn PEM_read_bio_X509(bio: Ptr, out: *mut Ptr, cb: Password, user: Ptr) -> Ptr;
    fn PEM_read_bio_PrivateKey(bio: Ptr, out: *mut Ptr, cb: Password, user: Ptr) -> Ptr;
    fn PEM_write_bio_X509(bio: Ptr, cert: Ptr) -> c_int;
    fn PEM_write_bio_PrivateKey(
        bio: Ptr,
        key: Ptr,
        cipher: Ptr,
        password: *const u8,
        len: c_int,
        cb: Password,
        user: Ptr,
    ) -> c_int;
    fn X509_free(cert: Ptr);
    fn EVP_PKEY_free(key: Ptr);
    fn X509_check_private_key(cert: Ptr, key: Ptr) -> c_int;
    fn X509_get_pubkey(cert: Ptr) -> Ptr;
    fn i2d_X509(cert: Ptr, out: *mut *mut u8) -> c_int;
    fn X509_get0_signature(signature: *mut Ptr, algorithm: *mut Ptr, cert: Ptr);
    fn ASN1_STRING_get0_data(value: Ptr) -> *const u8;
    fn ASN1_STRING_length(value: Ptr) -> c_int;
    fn SHA256(data: *const u8, len: usize, out: *mut u8) -> *mut u8;
    fn RAND_bytes(out: *mut u8, len: c_int) -> c_int;
    fn CRYPTO_memcmp(a: *const c_void, b: *const c_void, len: usize) -> c_int;
    fn EVP_CIPHER_CTX_new() -> Ptr;
    fn EVP_CIPHER_CTX_free(ctx: Ptr);
    fn EVP_aes_128_ecb() -> Ptr;
    fn EVP_CipherInit_ex(
        ctx: Ptr,
        cipher: Ptr,
        engine: Ptr,
        key: *const u8,
        iv: *const u8,
        encrypt: c_int,
    ) -> c_int;
    fn EVP_CIPHER_CTX_set_padding(ctx: Ptr, padding: c_int) -> c_int;
    fn EVP_CipherUpdate(
        ctx: Ptr,
        out: *mut u8,
        out_len: *mut c_int,
        input: *const u8,
        len: c_int,
    ) -> c_int;
    fn EVP_CipherFinal_ex(ctx: Ptr, out: *mut u8, out_len: *mut c_int) -> c_int;
    fn EVP_MD_CTX_new() -> Ptr;
    fn EVP_MD_CTX_free(ctx: Ptr);
    fn EVP_sha256() -> Ptr;
    fn EVP_DigestSignInit(ctx: Ptr, pctx: *mut Ptr, md: Ptr, engine: Ptr, key: Ptr) -> c_int;
    fn EVP_DigestSignUpdate(ctx: Ptr, data: *const c_void, len: usize) -> c_int;
    fn EVP_DigestSignFinal(ctx: Ptr, out: *mut u8, len: *mut usize) -> c_int;
    fn EVP_DigestVerifyInit(ctx: Ptr, pctx: *mut Ptr, md: Ptr, engine: Ptr, key: Ptr) -> c_int;
    fn EVP_DigestVerifyUpdate(ctx: Ptr, data: *const c_void, len: usize) -> c_int;
    fn EVP_DigestVerifyFinal(ctx: Ptr, signature: *const u8, len: usize) -> c_int;
    fn EVP_PKEY_CTX_new_id(kind: c_int, engine: Ptr) -> Ptr;
    fn EVP_PKEY_CTX_free(ctx: Ptr);
    fn EVP_PKEY_keygen_init(ctx: Ptr) -> c_int;
    fn EVP_PKEY_CTX_set_rsa_keygen_bits(ctx: Ptr, bits: c_int) -> c_int;
    fn EVP_PKEY_keygen(ctx: Ptr, key: *mut Ptr) -> c_int;
    fn X509_new() -> Ptr;
    fn X509_set_version(cert: Ptr, version: c_long) -> c_int;
    fn X509_get_serialNumber(cert: Ptr) -> Ptr;
    fn ASN1_INTEGER_set(serial: Ptr, value: c_long) -> c_int;
    fn X509_getm_notBefore(cert: Ptr) -> Ptr;
    fn X509_getm_notAfter(cert: Ptr) -> Ptr;
    fn X509_gmtime_adj(time: Ptr, offset: c_long) -> Ptr;
    fn X509_set_pubkey(cert: Ptr, key: Ptr) -> c_int;
    fn X509_NAME_new() -> Ptr;
    fn X509_NAME_free(name: Ptr);
    fn X509_NAME_add_entry_by_txt(
        name: Ptr,
        field: *const c_char,
        kind: c_int,
        value: *const u8,
        len: c_int,
        loc: c_int,
        set: c_int,
    ) -> c_int;
    fn X509_set_subject_name(cert: Ptr, name: Ptr) -> c_int;
    fn X509_set_issuer_name(cert: Ptr, name: Ptr) -> c_int;
    fn X509_sign(cert: Ptr, key: Ptr, md: Ptr) -> c_int;
}

/// Intentionally not Serialize or Debug. This does not claim to wipe every library/allocator copy.
pub(crate) struct Secret(pub Vec<u8>);
impl Drop for Secret {
    fn drop(&mut self) {
        for byte in &mut self.0 {
            unsafe { ptr::write_volatile(byte, 0) }
        }
        std::sync::atomic::compiler_fence(std::sync::atomic::Ordering::SeqCst);
    }
}
pub(crate) struct Certificate(pub Ptr);
pub(crate) struct Key(pub Ptr);
struct Bio(Ptr);
struct Cipher(Ptr);
struct Digest(Ptr);
impl Drop for Certificate {
    fn drop(&mut self) {
        unsafe { X509_free(self.0) }
    }
}
impl Drop for Key {
    fn drop(&mut self) {
        unsafe { EVP_PKEY_free(self.0) }
    }
}
impl Drop for Bio {
    fn drop(&mut self) {
        unsafe {
            BIO_free(self.0);
        }
    }
}
impl Drop for Cipher {
    fn drop(&mut self) {
        unsafe { EVP_CIPHER_CTX_free(self.0) }
    }
}
impl Drop for Digest {
    fn drop(&mut self) {
        unsafe { EVP_MD_CTX_free(self.0) }
    }
}
unsafe extern "C" fn no_password(_: *mut c_char, _: c_int, _: c_int, _: Ptr) -> c_int {
    0
}
impl Bio {
    fn input(bytes: &[u8]) -> Result<Self> {
        check(
            !bytes.is_empty() && bytes.len() <= 16384,
            "证书或私钥长度无效",
        )?;
        let p = unsafe { BIO_new_mem_buf(bytes.as_ptr().cast(), bytes.len() as i32) };
        check(!p.is_null(), "无法读取证书或私钥")?;
        Ok(Self(p))
    }
    fn memory() -> Result<Self> {
        let p = unsafe { BIO_new(BIO_s_mem()) };
        check(!p.is_null(), "身份编码失败")?;
        Ok(Self(p))
    }
    fn bytes(&self) -> Result<Vec<u8>> {
        let n = unsafe { BIO_ctrl_pending(self.0) };
        check(n > 0 && n <= 16384, "身份编码大小无效")?;
        let mut out = vec![0; n];
        check(
            unsafe { BIO_read(self.0, out.as_mut_ptr().cast(), n as i32) } == n as i32,
            "身份编码失败",
        )?;
        Ok(out)
    }
}
impl Certificate {
    pub fn parse(pem: &[u8]) -> Result<Self> {
        let text = std::str::from_utf8(pem).map_err(|_| "证书编码无效")?.trim();
        check(
            text.starts_with("-----BEGIN CERTIFICATE-----")
                && text.ends_with("-----END CERTIFICATE-----")
                && text.matches("-----BEGIN CERTIFICATE-----").count() == 1,
            "必须提供唯一证书",
        )?;
        let bio = Bio::input(pem)?;
        let p = unsafe {
            PEM_read_bio_X509(bio.0, ptr::null_mut(), Some(no_password), ptr::null_mut())
        };
        check(!p.is_null(), "证书无效")?;
        Ok(Self(p))
    }
    pub fn der(&self) -> Result<Vec<u8>> {
        let n = unsafe { i2d_X509(self.0, ptr::null_mut()) };
        check(n > 0 && n <= 16384, "证书编码无效")?;
        let mut out = vec![0; n as usize];
        let mut cursor = out.as_mut_ptr();
        check(
            unsafe { i2d_X509(self.0, &mut cursor) } == n,
            "证书编码失败",
        )?;
        Ok(out)
    }
    pub fn signature(&self) -> Result<Vec<u8>> {
        let mut signature = ptr::null_mut();
        unsafe { X509_get0_signature(&mut signature, ptr::null_mut(), self.0) };
        check(!signature.is_null(), "证书签名缺失")?;
        let n = unsafe { ASN1_STRING_length(signature) };
        check(n > 0 && n <= 4096, "证书签名无效")?;
        Ok(
            unsafe { std::slice::from_raw_parts(ASN1_STRING_get0_data(signature), n as usize) }
                .to_vec(),
        )
    }
}
impl Key {
    pub fn parse(pem: &[u8]) -> Result<Self> {
        let bio = Bio::input(pem)?;
        let p = unsafe {
            PEM_read_bio_PrivateKey(bio.0, ptr::null_mut(), Some(no_password), ptr::null_mut())
        };
        check(!p.is_null(), "客户端私钥无效，未替换身份")?;
        Ok(Self(p))
    }
}
pub(crate) struct Identity {
    pub certificate: Vec<u8>,
    pub key: Secret,
    pub unique_id: String,
}
impl Identity {
    pub fn validate(&self) -> Result<()> {
        check(
            !self.unique_id.is_empty()
                && self.unique_id.len() <= 64
                && self.unique_id.bytes().all(|c| c.is_ascii_hexdigit()),
            "客户端 uniqueid 无效，未替换身份",
        )?;
        let cert = Certificate::parse(&self.certificate)?;
        let key = Key::parse(&self.key.0)?;
        check(
            unsafe { X509_check_private_key(cert.0, key.0) } == 1,
            "客户端证书和私钥不匹配，未替换身份",
        )
    }
    pub fn generate() -> Result<Self> {
        unsafe {
            let ctx = EVP_PKEY_CTX_new_id(6, ptr::null_mut());
            check(!ctx.is_null(), "无法生成客户端身份")?;
            let mut key = ptr::null_mut();
            let ok = EVP_PKEY_keygen_init(ctx) == 1
                && EVP_PKEY_CTX_set_rsa_keygen_bits(ctx, 2048) == 1
                && EVP_PKEY_keygen(ctx, &mut key) == 1;
            EVP_PKEY_CTX_free(ctx);
            check(ok && !key.is_null(), "客户端密钥生成失败")?;
            let key = Key(key);
            let cert = Certificate(X509_new());
            check(!cert.0.is_null(), "客户端证书创建失败")?;
            check(
                X509_set_version(cert.0, 2) == 1
                    && ASN1_INTEGER_set(X509_get_serialNumber(cert.0), 0) == 1
                    && !X509_gmtime_adj(X509_getm_notBefore(cert.0), 0).is_null()
                    && !X509_gmtime_adj(X509_getm_notAfter(cert.0), 60 * 60 * 24 * 365 * 20)
                        .is_null()
                    && X509_set_pubkey(cert.0, key.0) == 1,
                "客户端证书创建失败",
            )?;
            let name = X509_NAME_new();
            check(!name.is_null(), "客户端证书名称创建失败")?;
            let label = b"NVIDIA GameStream Client";
            let ok = X509_NAME_add_entry_by_txt(
                name,
                c"CN".as_ptr(),
                0x1001,
                label.as_ptr(),
                label.len() as i32,
                -1,
                0,
            ) == 1
                && X509_set_subject_name(cert.0, name) == 1
                && X509_set_issuer_name(cert.0, name) == 1;
            X509_NAME_free(name);
            check(
                ok && X509_sign(cert.0, key.0, EVP_sha256()) > 0,
                "客户端证书签名失败",
            )?;
            let certbio = Bio::memory()?;
            let keybio = Bio::memory()?;
            check(
                PEM_write_bio_X509(certbio.0, cert.0) == 1
                    && PEM_write_bio_PrivateKey(
                        keybio.0,
                        key.0,
                        ptr::null_mut(),
                        ptr::null(),
                        0,
                        None,
                        ptr::null_mut(),
                    ) == 1,
                "客户端身份编码失败",
            )?;
            let identity = Self {
                certificate: certbio.bytes()?,
                key: Secret(keybio.bytes()?),
                unique_id: hex(&random::<8>()?),
            };
            identity.validate()?;
            Ok(identity)
        }
    }
}
pub(crate) fn random<const N: usize>() -> Result<[u8; N]> {
    let mut out = [0; N];
    check(
        unsafe { RAND_bytes(out.as_mut_ptr(), N as i32) } == 1,
        "安全随机数生成失败",
    )?;
    Ok(out)
}
pub(crate) fn sha256(data: &[u8]) -> [u8; 32] {
    let mut out = [0; 32];
    unsafe {
        SHA256(data.as_ptr(), data.len(), out.as_mut_ptr());
    }
    out
}
pub(crate) fn equal(a: &[u8], b: &[u8]) -> bool {
    a.len() == b.len()
        && unsafe { CRYPTO_memcmp(a.as_ptr().cast(), b.as_ptr().cast(), a.len()) } == 0
}
pub(crate) fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}
pub(crate) fn unhex(text: &str, max: usize) -> Result<Vec<u8>> {
    check(
        !text.is_empty()
            && text.len() % 2 == 0
            && text.len() <= max * 2
            && text.bytes().all(|b| b.is_ascii_hexdigit()),
        "协议十六进制字段无效",
    )?;
    (0..text.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&text[i..i + 2], 16).map_err(|_| "协议十六进制字段无效".into()))
        .collect()
}
#[cfg(test)]
pub(crate) fn leaf(pem: &[u8]) -> Result<String> {
    Ok(hex(&sha256(&Certificate::parse(pem)?.der()?)))
}
pub(crate) fn aes(input: &[u8], key: &[u8], encrypt: bool) -> Result<Secret> {
    check(
        !input.is_empty() && input.len() % 16 == 0 && input.len() <= 4096 && key.len() == 16,
        "配对加密参数无效",
    )?;
    let ctx = Cipher(unsafe { EVP_CIPHER_CTX_new() });
    check(!ctx.0.is_null(), "配对加密初始化失败")?;
    let mut out = Secret(vec![0; input.len() + 16]);
    let (mut used, mut tail) = (0, 0);
    let ok = unsafe {
        EVP_CipherInit_ex(
            ctx.0,
            EVP_aes_128_ecb(),
            ptr::null_mut(),
            key.as_ptr(),
            ptr::null(),
            encrypt as i32,
        ) == 1
            && EVP_CIPHER_CTX_set_padding(ctx.0, 0) == 1
            && EVP_CipherUpdate(
                ctx.0,
                out.0.as_mut_ptr(),
                &mut used,
                input.as_ptr(),
                input.len() as i32,
            ) == 1
            && EVP_CipherFinal_ex(ctx.0, out.0.as_mut_ptr().add(used as usize), &mut tail) == 1
    };
    check(ok && used + tail == input.len() as i32, "配对加解密失败")?;
    out.0.truncate(input.len());
    Ok(out)
}
pub(crate) fn sign(key: &Key, data: &[u8]) -> Result<Vec<u8>> {
    let ctx = Digest(unsafe { EVP_MD_CTX_new() });
    check(!ctx.0.is_null(), "配对签名初始化失败")?;
    let mut n = 0;
    check(
        unsafe {
            EVP_DigestSignInit(ctx.0, ptr::null_mut(), EVP_sha256(), ptr::null_mut(), key.0) == 1
                && EVP_DigestSignUpdate(ctx.0, data.as_ptr().cast(), data.len()) == 1
                && EVP_DigestSignFinal(ctx.0, ptr::null_mut(), &mut n) == 1
        },
        "配对签名失败",
    )?;
    check(n > 0 && n <= 4096, "配对签名长度无效")?;
    let mut out = vec![0; n];
    check(
        unsafe { EVP_DigestSignFinal(ctx.0, out.as_mut_ptr(), &mut n) } == 1,
        "配对签名失败",
    )?;
    out.truncate(n);
    Ok(out)
}
pub(crate) fn verify(cert: &Certificate, data: &[u8], signature: &[u8]) -> Result<()> {
    let key = Key(unsafe { X509_get_pubkey(cert.0) });
    check(!key.0.is_null(), "主机签名公钥无效")?;
    let ctx = Digest(unsafe { EVP_MD_CTX_new() });
    check(!ctx.0.is_null(), "主机签名验证失败")?;
    check(
        unsafe {
            EVP_DigestVerifyInit(ctx.0, ptr::null_mut(), EVP_sha256(), ptr::null_mut(), key.0) == 1
                && EVP_DigestVerifyUpdate(ctx.0, data.as_ptr().cast(), data.len()) == 1
                && EVP_DigestVerifyFinal(ctx.0, signature.as_ptr(), signature.len()) == 1
        },
        "主机配对签名不符，未保存身份",
    )
}
