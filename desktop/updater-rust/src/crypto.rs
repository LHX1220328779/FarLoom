use crate::Result;
use std::{ffi::c_void, io::Read, ptr};

#[link(name = "crypto")]
extern "C" {
    fn BIO_new_mem_buf(data: *const c_void, len: i32) -> *mut c_void;
    fn BIO_free(b: *mut c_void) -> i32;
    fn PEM_read_bio_PUBKEY(
        b: *mut c_void,
        x: *mut *mut c_void,
        cb: *mut c_void,
        arg: *mut c_void,
    ) -> *mut c_void;
    fn EVP_PKEY_free(p: *mut c_void);
    fn EVP_MD_CTX_new() -> *mut c_void;
    fn EVP_MD_CTX_free(p: *mut c_void);
    fn EVP_DigestVerifyInit(
        ctx: *mut c_void,
        pctx: *mut *mut c_void,
        md: *const c_void,
        engine: *mut c_void,
        key: *mut c_void,
    ) -> i32;
    fn EVP_DigestVerify(
        ctx: *mut c_void,
        signature: *const u8,
        len: usize,
        message: *const u8,
        size: usize,
    ) -> i32;
    fn EVP_sha256() -> *const c_void;
    fn EVP_DigestInit_ex(ctx: *mut c_void, md: *const c_void, engine: *mut c_void) -> i32;
    fn EVP_DigestUpdate(ctx: *mut c_void, bytes: *const c_void, len: usize) -> i32;
    fn EVP_DigestFinal_ex(ctx: *mut c_void, bytes: *mut u8, len: *mut u32) -> i32;
}
struct Context(*mut c_void);
impl Drop for Context {
    fn drop(&mut self) {
        unsafe {
            EVP_MD_CTX_free(self.0);
        }
    }
}

pub fn verify(message: &[u8], signature: &[u8], public: &[u8]) -> Result<()> {
    if signature.len() != 64 || public.len() > 4096 {
        return Err("发行签名格式无效".into());
    }
    unsafe {
        let bio = BIO_new_mem_buf(public.as_ptr().cast(), public.len() as i32);
        if bio.is_null() {
            return Err("无法读取发行公钥".into());
        }
        let key = PEM_read_bio_PUBKEY(bio, ptr::null_mut(), ptr::null_mut(), ptr::null_mut());
        BIO_free(bio);
        if key.is_null() {
            return Err("发行公钥无效".into());
        }
        let ctx = Context(EVP_MD_CTX_new());
        let good = !ctx.0.is_null()
            && EVP_DigestVerifyInit(ctx.0, ptr::null_mut(), ptr::null(), ptr::null_mut(), key) == 1
            && EVP_DigestVerify(
                ctx.0,
                signature.as_ptr(),
                signature.len(),
                message.as_ptr(),
                message.len(),
            ) == 1;
        EVP_PKEY_free(key);
        if good {
            Ok(())
        } else {
            Err("发行签名不匹配，未接受更新".into())
        }
    }
}

pub fn hash(reader: &mut impl Read) -> Result<(u64, String)> {
    let ctx = Context(unsafe { EVP_MD_CTX_new() });
    if ctx.0.is_null() || unsafe { EVP_DigestInit_ex(ctx.0, EVP_sha256(), ptr::null_mut()) } != 1 {
        return Err("无法校验下载文件".into());
    }
    let mut buffer = [0; 65536];
    let mut length = 0;
    loop {
        let count = reader.read(&mut buffer).map_err(|_| "无法读取下载文件")?;
        if count == 0 {
            break;
        }
        length += count as u64;
        if length > crate::PACKAGE_LIMIT
            || unsafe { EVP_DigestUpdate(ctx.0, buffer.as_ptr().cast(), count) } != 1
        {
            return Err("更新包大小或摘要无效".into());
        }
    }
    let mut bytes = [0; 32];
    let mut size = 0;
    if unsafe { EVP_DigestFinal_ex(ctx.0, bytes.as_mut_ptr(), &mut size) } != 1 || size != 32 {
        return Err("更新摘要未完成".into());
    }
    Ok((length, bytes.iter().map(|b| format!("{b:02x}")).collect()))
}
