//! Test-only, process-local instance of the actual Sunshine files v1 protocol.
//! Never enable test-support in the delivered product.
use crate::{native::{result, text}, Error, Result};
use serde_json::Value;
use std::ffi::{c_char, c_void};
extern "C" {
    fn fl_fixture_new() -> *mut c_void;
    fn fl_fixture_drop(server: *mut c_void);
    fn fl_fixture_call(server: *mut c_void, cert: *const c_char, generation: *const c_char, raw: *const c_char, management: bool) -> *mut c_char;
    fn fl_fixture_invalidate(server: *mut c_void, generation: *const c_char);
}
pub struct NativeFixture(*mut c_void);
// The protocol object is called only under the test server's mutex.
unsafe impl Send for NativeFixture {}
impl NativeFixture {
    pub fn new() -> Result<Self> { let pointer = unsafe { fl_fixture_new() }; if pointer.is_null() { Err(Error::local("local_io_failed")) } else { Ok(Self(pointer)) } }
    pub fn call(&mut self, certificate: &str, generation: &str, body: &Value, management: bool) -> Result<Value> {
        let certificate = text(certificate)?; let generation = text(generation)?; let body = text(&body.to_string())?;
        unsafe { result(fl_fixture_call(self.0, certificate.as_ptr(), generation.as_ptr(), body.as_ptr(), management)) }
    }
    pub fn invalidate(&mut self, generation: &str) { let generation = text(generation).unwrap(); unsafe { fl_fixture_invalidate(self.0, generation.as_ptr()); } }
}
impl Drop for NativeFixture { fn drop(&mut self) { unsafe { fl_fixture_drop(self.0); } } }
