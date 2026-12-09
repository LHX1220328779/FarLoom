//! Current normal-session transport observation. Native counters/times remain
//! strings; this module never subtracts common-C time from Rust Instant.
use serde_json::{json, Value};
use std::io::Write;
use std::time::{Duration, Instant};

pub(super) struct TransportObservation {
    feedback: Option<Value>,
    received_at: Option<Instant>,
    ended: bool,
    was_stale: bool,
    trace: bool,
}
impl TransportObservation {
    pub fn new() -> Self {
        Self { feedback: None, received_at: None, ended: false, was_stale: false,
            trace: std::env::var_os("FARLOOM_TRANSPORT_TRACE").is_some_and(|v| v == "1") }
    }
    pub fn receive(&mut self, feedback: &Value) {
        self.feedback = Some(feedback.clone());
        self.received_at = Some(Instant::now());
        self.ended = false;
        self.was_stale = false;
        self.trace_current();
    }
    pub fn end(&mut self) {
        self.feedback = None;
        self.received_at = None;
        self.ended = true;
        self.was_stale = false;
        self.trace_current();
    }
    fn stale(&self) -> bool {
        self.received_at.is_some_and(|at| at.elapsed() > Duration::from_secs(2))
    }
    // Reuse the existing Core poll to notify consumers once if the native
    // event stream goes quiet. No timer thread or per-packet work is added.
    pub fn poll(&mut self) -> bool {
        let stale = self.stale();
        let changed = stale != self.was_stale;
        self.was_stale = stale;
        changed
    }
    pub fn snapshot(&self) -> Value {
        let state = if self.ended { "disconnected" }
            else if self.feedback.is_none() { "waiting" }
            else if self.stale() { "stale" }
            else if self.feedback.as_ref().is_some_and(|f| f["status"] != "ok") { "unavailable" }
            else { "received" };
        json!({"delivery_state":state,
               "core_received_age_us":self.received_at.map(|at| at.elapsed().as_micros().to_string()),
               "transit_age_us":Value::Null,
               "feedback":self.feedback})
    }
    fn trace_current(&self) {
        // Opt-in, low-frequency observation for normal-session diagnostics.
        // No account/authorization or input content is included. The ordinary
        // path has no log IO; a diagnostic consumer must keep stderr drained.
        if self.trace {
            let mut value = self.snapshot();
            let mut stamp = libc::timespec { tv_sec: 0, tv_nsec: 0 };
            if unsafe { libc::clock_gettime(libc::CLOCK_MONOTONIC, &mut stamp) } == 0 {
                value["observed_clock"] = "CLOCK_MONOTONIC_us".into();
                value["observed_us"] = (stamp.tv_sec as u64 * 1_000_000 + stamp.tv_nsec as u64 / 1000).to_string().into();
            }
            let _ = writeln!(std::io::stderr().lock(), "FARLOOM_TRANSPORT_OBSERVATION {}", value);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn normal_feedback_is_available_and_clears_on_disconnect() {
        let mut observation = TransportObservation::new();
        assert_eq!(observation.snapshot()["delivery_state"], "waiting");
        let feedback = json!({"feedback_version":1,"status":"ok","counter_epoch":"7",
            "video":{"sequence":"12","age_us":"5000","total":{"received_socket_bytes":"24000000"}},
            "control_rtt":{"sequence":"38","age_us":"3000","sample_ms":14},
            "network_loss_pct":null,"available_capacity_bps":null});
        observation.receive(&feedback);
        let current = observation.snapshot();
        assert_eq!(current["delivery_state"], "received");
        assert_eq!(current["feedback"], feedback);
        assert!(current["core_received_age_us"].is_string());
        observation.end();
        assert_eq!(observation.snapshot()["delivery_state"], "disconnected");
        assert!(observation.snapshot()["feedback"].is_null());
        observation.receive(&json!({"status":"ok","counter_epoch":"8"}));
        assert_eq!(observation.snapshot()["feedback"]["counter_epoch"], "8");
    }
}
