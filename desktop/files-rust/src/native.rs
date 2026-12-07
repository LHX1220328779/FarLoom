use crate::{check, Error, Result};
use serde_json::{json, Value};
use std::{ffi::{CStr, CString, c_char, c_void}, path::Path, ptr};

type Check = unsafe extern "C" fn(*mut c_void) -> i32;
type Run = unsafe extern "C" fn(*mut c_void);
type Fence = unsafe extern "C" fn(*mut c_void, Run, *mut c_void) -> i32;
extern "C" {
    fn fl_files_free(p: *mut c_char);
    fn fl_local_drop(p: *mut c_void);
    fn fl_source_new(path: *const c_char, check: Check, context: *mut c_void, out: *mut *mut c_void) -> *mut c_char;
    fn fl_receiver_new(path: *const c_char, manifest: *const c_char, out: *mut *mut c_void) -> *mut c_char;
    fn fl_local_call(local: *mut c_void, raw: *const c_char) -> *mut c_char;
    fn fl_local_commit(local: *mut c_void, policy: *const c_char, fence: Fence, context: *mut c_void) -> *mut c_char;
}
pub(crate) fn text(value: &str) -> Result<CString> {
    CString::new(value).map_err(|_| Error::local("invalid_path"))
}
pub(crate) unsafe fn result(raw: *mut c_char) -> Result<Value> {
    check(!raw.is_null(), "local_io_failed")?;
    let parsed = serde_json::from_slice::<Value>(CStr::from_ptr(raw).to_bytes());
    fl_files_free(raw);
    let value = parsed.map_err(|_| Error::local("local_io_failed"))?;
    if value["ok"] != true { return Err(Error::local(value["error"].as_str().unwrap_or("local_io_failed"))); }
    Ok(value)
}
// Check callbacks are synchronous, and no panic crosses the C ABI.
unsafe extern "C" fn checkpoint(context: *mut c_void) -> i32 {
    let check = &*(context as *const &dyn Fn() -> bool);
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(check)).unwrap_or(false) as i32
}
unsafe extern "C" fn fenced(context: *mut c_void, run: Run, operation: *mut c_void) -> i32 {
    let fence = &*(context as *const &dyn Fn(&mut dyn FnMut() -> Result<()>) -> Result<()>);
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        fence(&mut || { run(operation); Ok(()) }).is_ok()
    })).unwrap_or(false) as i32
}
pub(crate) struct Local(*mut c_void);
impl Drop for Local { fn drop(&mut self) { unsafe { fl_local_drop(self.0); } } }
impl Local {
    pub fn source(path: &Path, check: &dyn Fn() -> bool) -> Result<(Self, Value)> {
        let path = text(path.to_str().ok_or_else(|| Error::local("invalid_path"))?)?;
        let mut handle = Self(ptr::null_mut());
        // Source only invokes the checkpoint while building the manifest.
        let value = unsafe { result(fl_source_new(path.as_ptr(), checkpoint, &check as *const _ as *mut _, &mut handle.0))? };
        Ok((handle, value["entries"].clone()))
    }
    pub fn receiver(path: &Path, entries: &Value) -> Result<Self> {
        let path = text(path.to_str().ok_or_else(|| Error::local("invalid_path"))?)?;
        let manifest = text(&entries.to_string())?;
        let mut handle = Self(ptr::null_mut());
        unsafe { result(fl_receiver_new(path.as_ptr(), manifest.as_ptr(), &mut handle.0))?; }
        Ok(handle)
    }
    pub fn call(&mut self, value: &Value) -> Result<Value> {
        let raw = text(&value.to_string())?;
        unsafe { result(fl_local_call(self.0, raw.as_ptr())) }
    }
    pub fn commit(&mut self, policy: &str, fence: &dyn Fn(&mut dyn FnMut() -> Result<()>) -> Result<()>) -> Result<Value> {
        let policy = text(policy)?;
        unsafe { result(fl_local_commit(self.0, policy.as_ptr(), fenced, &fence as *const _ as *mut _)) }
    }
}
pub(crate) fn manifest(entries: &Value) -> Result<u64> {
    let entries = entries.as_array().ok_or_else(|| Error::local("invalid_manifest"))?;
    check(!entries.is_empty() && entries.len() <= 4096, "entry_limit")?;
    let mut total = 0u64;
    for entry in entries {
        let size = entry["size"].as_u64().ok_or_else(|| Error::local("invalid_manifest"))?;
        check(entry["directory"].is_boolean() && entry["path"].is_string(), "invalid_manifest")?;
        total = total.checked_add(size).ok_or_else(|| Error::local("byte_limit"))?;
        check(total <= 16 * 1024 * 1024 * 1024, "byte_limit")?;
    }
    // Native Source/Receiver validates paths, order, depth and tree structure.
    Ok(total)
}
pub(crate) fn block(value: &Value, expected_remaining: u64) -> Result<(u64, bool)> {
    let data = value["data"].as_str().ok_or_else(|| Error::local("invalid_response"))?;
    let eof = value["eof"].as_bool().ok_or_else(|| Error::local("invalid_response"))?;
    check(data.len() <= 87384 && data.len() % 4 == 0 && data.is_ascii(), "invalid_chunk")?;
    let padding = data.bytes().rev().take_while(|b| *b == b'=').count();
    check(padding <= 2, "invalid_chunk")?;
    let size = (data.len() / 4 * 3).checked_sub(padding).ok_or_else(|| Error::local("invalid_chunk"))? as u64;
    check(size <= 65536 && size <= expected_remaining && (size > 0 || (eof && expected_remaining == 0)), "block_order_or_length")?;
    check(eof == (size == expected_remaining), "response_truncated")?;
    if eof {
        let hash = value["sha256"].as_str().unwrap_or("");
        check(hash.len() == 64 && hash.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)), "digest_mismatch")?;
    }
    Ok((size, eof))
}
pub(crate) fn file(index: usize, digest: &Value) -> Value { json!({"op":"file", "index":index, "sha256":digest}) }
