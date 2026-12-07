use farloom_controller::FileChannel;
use farloom_files::{Binding, Channel, Error, Failure, Result};
use serde_json::Value;
use std::{
    sync::atomic::{AtomicBool, Ordering},
    time::Duration,
};

pub(super) struct ControllerChannel {
    inner: FileChannel,
    binding: Binding,
}
impl ControllerChannel {
    pub fn new(inner: FileChannel) -> Self {
        let request = inner.request();
        let binding = Binding {
            request_id: request.request_id.clone(),
            generation: request.generation,
            consent_generation: request.consent_generation,
            host_uuid: inner.host_uuid().into(),
        };
        Self { inner, binding }
    }
}
impl Channel for ControllerChannel {
    fn binding(&self) -> &Binding {
        &self.binding
    }
    fn active(&self) -> bool {
        self.inner.active()
    }
    fn post(&mut self, body: &Value, cancelled: &AtomicBool, timeout: Duration) -> Result<Value> {
        self.inner
            .post_files(body, cancelled, timeout)
            .map_err(|e| {
                if cancelled.load(Ordering::Acquire) {
                    Error::cancelled()
                } else if !self.inner.active() {
                    Error::stale()
                } else if e == "files_unsupported" {
                    Error::local("unsupported")
                } else {
                    Error::new(Failure::Transport, "network_failed")
                }
            })
    }
    fn with_authority(&self, run: &mut dyn FnMut() -> Result<()>) -> Result<()> {
        let mut inner_error = None;
        let result = self.inner.with_authority(&mut || match run() {
            Ok(()) => Ok(()),
            Err(e) => {
                inner_error = Some(e);
                Err("file commit failed".into())
            }
        });
        match (result, inner_error) {
            (_, Some(error)) => Err(error),
            (Err(_), _) => Err(Error::stale()),
            _ => Ok(()),
        }
    }
}
