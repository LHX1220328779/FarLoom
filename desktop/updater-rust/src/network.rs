//! OS libcurl: TLS/CA/hostname verification, bounded streaming and a native
//! HTTPS redirect allowlist. No command-line URL, secret or shell execution.
use crate::Result;
use std::{
    ffi::{c_char, c_int, c_long, c_void, CStr, CString},
    io::Write,
    sync::{
        atomic::{AtomicBool, Ordering},
        OnceLock,
    },
    time::Duration,
};

type Set = unsafe extern "C" fn(*mut c_void, c_int, ...) -> c_int;
struct Curl {
    _library: usize,
    init: unsafe extern "C" fn() -> *mut c_void,
    set: Set,
    perform: unsafe extern "C" fn(*mut c_void) -> c_int,
    info: Set,
    cleanup: unsafe extern "C" fn(*mut c_void),
}
fn library() -> Result<&'static Curl> {
    static API: OnceLock<std::result::Result<Curl, String>> = OnceLock::new();
    API.get_or_init(|| unsafe {
        let lib = libc::dlopen(c"libcurl.so.4".as_ptr(), libc::RTLD_NOW | libc::RTLD_LOCAL);
        if lib.is_null() {
            return Err("系统HTTPS组件不可用".into());
        }
        macro_rules! symbol {
            ($name:literal,$t:ty) => {{
                let p = libc::dlsym(lib, concat!($name, "\0").as_ptr().cast());
                if p.is_null() {
                    return Err("系统HTTPS组件版本不匹配".into());
                }
                std::mem::transmute::<*mut c_void, $t>(p)
            }};
        }
        let global = symbol!("curl_global_init", unsafe extern "C" fn(c_long) -> c_int);
        if global(3) != 0 {
            return Err("HTTPS组件初始化失败".into());
        }
        Ok(Curl {
            _library: lib as usize,
            init: symbol!("curl_easy_init", unsafe extern "C" fn() -> *mut c_void),
            set: symbol!("curl_easy_setopt", Set),
            perform: symbol!(
                "curl_easy_perform",
                unsafe extern "C" fn(*mut c_void) -> c_int
            ),
            info: symbol!("curl_easy_getinfo", Set),
            cleanup: symbol!("curl_easy_cleanup", unsafe extern "C" fn(*mut c_void)),
        })
    })
    .as_ref()
    .map_err(Clone::clone)
}
pub(crate) fn allowed(url: &str) -> bool {
    if url.len() > 8192
        || url.bytes().any(|b| b <= 32 || b >= 127 || b == b'\\')
        || url.contains('#')
    {
        return false;
    }
    let Some(rest) = url.strip_prefix("https://") else {
        return false;
    };
    let host = rest.split('/').next().unwrap_or("");
    matches!(
        host,
        "api.github.com"
            | "github.com"
            | "release-assets.githubusercontent.com"
            | "objects.githubusercontent.com"
    )
}
struct Sink<'a> {
    writer: &'a mut dyn Write,
    progress: &'a dyn Fn(u64),
    cancel: &'a AtomicBool,
    limit: u64,
    written: u64,
    status: u16,
    header_bytes: usize,
    error: bool,
}
unsafe extern "C" fn body(data: *mut c_char, size: usize, count: usize, arg: *mut c_void) -> usize {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let sink = &mut *(arg as *mut Sink<'_>);
        let Some(n) = size.checked_mul(count) else {
            return 0;
        };
        if sink.cancel.load(Ordering::Acquire) {
            return 0;
        }
        // Redirect/error responses never reach the package or manifest sink.
        if sink.status != 200 {
            return n;
        }
        if sink.written.saturating_add(n as u64) > sink.limit {
            sink.error = true;
            return 0;
        }
        let bytes = std::slice::from_raw_parts(data.cast::<u8>(), n);
        if sink.writer.write_all(bytes).is_err() {
            sink.error = true;
            return 0;
        }
        sink.written += n as u64;
        (sink.progress)(sink.written);
        n
    }))
    .unwrap_or(0)
}
unsafe extern "C" fn header(
    data: *mut c_char,
    size: usize,
    count: usize,
    arg: *mut c_void,
) -> usize {
    let sink = &mut *(arg as *mut Sink<'_>);
    let Some(n) = size.checked_mul(count) else {
        return 0;
    };
    sink.header_bytes = sink.header_bytes.saturating_add(n);
    if sink.header_bytes > 65536 {
        return 0;
    }
    let bytes = std::slice::from_raw_parts(data.cast::<u8>(), n);
    if bytes.starts_with(b"HTTP/") {
        sink.status = std::str::from_utf8(bytes)
            .ok()
            .and_then(|s| s.split_whitespace().nth(1))
            .and_then(|s| s.parse().ok())
            .unwrap_or(0);
    }
    n
}
unsafe extern "C" fn progress(
    arg: *mut c_void,
    _total: i64,
    _now: i64,
    _up_total: i64,
    _up_now: i64,
) -> c_int {
    let sink = &*(arg as *const Sink<'_>);
    i32::from(sink.cancel.load(Ordering::Acquire))
}
pub fn get(
    url: &str,
    writer: &mut dyn Write,
    limit: u64,
    cancel: &AtomicBool,
    notify: &dyn Fn(u64),
    timeout: Duration,
) -> Result<u16> {
    let api = library()?;
    let mut url = url.to_string();
    for _ in 0..=5 {
        if cancel.load(Ordering::Acquire) {
            return Err("已取消更新操作".into());
        }
        if !allowed(&url) {
            return Err("更新地址或重定向不属于可信HTTPS来源".into());
        }
        let address = CString::new(url.as_str()).map_err(|_| "更新地址无效")?;
        let handle = unsafe { (api.init)() };
        if handle.is_null() {
            return Err("无法开始HTTPS请求".into());
        }
        struct Guard<'a>(&'a Curl, *mut c_void);
        impl Drop for Guard<'_> {
            fn drop(&mut self) {
                unsafe { (self.0.cleanup)(self.1) }
            }
        }
        let guard = Guard(api, handle);
        let mut sink = Sink {
            writer,
            progress: notify,
            cancel,
            limit,
            written: 0,
            status: 0,
            header_bytes: 0,
            error: false,
        };
        let arg = (&mut sink as *mut Sink<'_>).cast::<c_void>();
        unsafe {
            for (option, value) in [
                (43, 0),
                (52, 0),
                (64, 1),
                (81, 2),
                (99, 1),
                (181, 2),
                (156, 15000),
                (155, timeout.as_millis() as c_long),
                (19, 1),
                (20, 30),
            ] {
                if (api.set)(handle, option, value as c_long) != 0 {
                    return Err("无法配置安全HTTPS请求".into());
                }
            }
            for (option, pointer) in [
                (10002, address.as_ptr()),
                (10018, c"FarLoom-Updater/1".as_ptr()),
            ] {
                if (api.set)(handle, option, pointer) != 0 {
                    return Err("无法配置HTTPS来源".into());
                }
            }
            for (option, pointer) in [(10001, arg), (10029, arg), (10057, arg)] {
                if (api.set)(handle, option, pointer) != 0 {
                    return Err("无法配置HTTPS通道".into());
                }
            }
            if (api.set)(
                handle,
                20011,
                body as unsafe extern "C" fn(*mut c_char, usize, usize, *mut c_void) -> usize,
            ) != 0
                || (api.set)(
                    handle,
                    20079,
                    header as unsafe extern "C" fn(*mut c_char, usize, usize, *mut c_void) -> usize,
                ) != 0
                || (api.set)(
                    handle,
                    20219,
                    progress as unsafe extern "C" fn(*mut c_void, i64, i64, i64, i64) -> c_int,
                ) != 0
            {
                return Err("无法配置下载进度".into());
            }
            let rc = (api.perform)(handle);
            if cancel.load(Ordering::Acquire) {
                return Err("已取消更新操作".into());
            }
            if sink.error {
                return Err("更新响应过大或下载文件写入失败".into());
            }
            if rc != 0 {
                return Err("无法完成HTTPS请求，请检查网络后重试".into());
            }
            let mut status: c_long = 0;
            if (api.info)(handle, 0x200002, &mut status) != 0 {
                return Err("HTTPS状态无效".into());
            }
            if [301, 302, 303, 307, 308].contains(&status) {
                let mut location: *const c_char = std::ptr::null();
                if (api.info)(handle, 0x10001f, &mut location) != 0 || location.is_null() {
                    return Err("更新重定向缺少地址".into());
                }
                url = CStr::from_ptr(location)
                    .to_str()
                    .map_err(|_| "更新重定向编码无效")?
                    .into();
                drop(guard);
                continue;
            }
            return u16::try_from(status).map_err(|_| "HTTPS状态无效".into());
        }
    }
    Err("更新重定向次数过多".into())
}
pub fn bytes(url: &str, limit: u64, cancel: &AtomicBool) -> Result<(u16, Vec<u8>)> {
    let mut bytes = Vec::new();
    let code = get(
        url,
        &mut bytes,
        limit,
        cancel,
        &|_| {},
        Duration::from_secs(30),
    )?;
    Ok((code, bytes))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn actual_curl_symbols_and_callback_cancel_size_boundaries() {
        assert!(library().is_ok());
        let cancel = AtomicBool::new(false);
        let mut output = Vec::new();
        let mut sink = Sink {
            writer: &mut output,
            progress: &|_| {},
            cancel: &cancel,
            limit: 4,
            written: 0,
            status: 200,
            header_bytes: 0,
            error: false,
        };
        let mut bytes = *b"data!";
        assert_eq!(
            unsafe {
                body(
                    bytes.as_mut_ptr().cast(),
                    1,
                    4,
                    (&mut sink as *mut Sink<'_>).cast(),
                )
            },
            4
        );
        assert_eq!(sink.written, 4);
        assert_eq!(
            unsafe {
                body(
                    bytes.as_mut_ptr().cast(),
                    1,
                    1,
                    (&mut sink as *mut Sink<'_>).cast(),
                )
            },
            0
        );
        cancel.store(true, Ordering::Release);
        assert_eq!(
            unsafe { progress((&mut sink as *mut Sink<'_>).cast(), 0, 0, 0, 0) },
            1
        );
        assert_eq!(
            unsafe {
                body(
                    bytes.as_mut_ptr().cast(),
                    1,
                    1,
                    (&mut sink as *mut Sink<'_>).cast(),
                )
            },
            0
        );
        drop(sink);
        assert_eq!(output, b"data");
    }
}
