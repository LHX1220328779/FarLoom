//! Native account lease boundary. No renderer receives management credentials.
use crate::{ensure, Action, Result, Shared};
use serde_json::{json, Value};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    mpsc::{self, SyncSender},
    Arc,
};
use std::time::{Duration, Instant};

#[derive(Clone)]
pub struct AccountHost {
    pub(crate) shared: Arc<Shared>,
    pub(crate) commands: SyncSender<Action>,
}
impl AccountHost {
    /// Prepare the same native Host used by the existing local-control lifecycle.
    /// Completion means a verified host identity exists, or the owned child stopped.
    pub fn access(&self, enabled: bool, cancel: Arc<AtomicBool>) -> Result<()> {
        if enabled {
            if self.identity().is_some() { return Ok(()); }
            let starting = self.shared.view().phase == "starting";
            if !starting { crate::start_shared(&self.shared, &self.commands, "")?; }
        } else {
            crate::stop_shared(&self.shared, &self.commands);
        }
        let until = Instant::now() + Duration::from_secs(if enabled { 45 } else { 12 });
        loop {
            if cancel.load(Ordering::Acquire) {
                if enabled { crate::stop_shared(&self.shared, &self.commands); }
                return Err("本机远控操作已取消".into());
            }
            let state = self.shared.view();
            if enabled && state.phase == "running" && state.account_identity.is_some() { return Ok(()); }
            if !enabled && !state.owned { return Ok(()); }
            if enabled && state.phase == "failed" { return Err(state.detail.clone()); }
            drop(state);
            if Instant::now() >= until {
                if enabled { crate::stop_shared(&self.shared, &self.commands); }
                return Err("本机远控准备或退出尚未完成".into());
            }
            std::thread::sleep(Duration::from_millis(40));
        }
    }
    pub fn identity(&self) -> Option<Value> {
        let state = self.shared.view();
        if state.phase != "running" || self.shared.cancel.load(Ordering::Acquire) {
            return None;
        }
        state.account_identity.clone()
    }
    /// Only native account code calls this. A stopped/restarted host and a
    /// cancelled provider operation cannot apply an old certificate batch.
    pub fn replace(
        &self,
        identity: &Value,
        certificates: Vec<String>,
        cancel: Arc<AtomicBool>,
    ) -> Result<()> {
        ensure(
            certificates.len() <= 8 && !cancel.load(Ordering::Acquire),
            "账号租约已取消或过多",
        )?;
        ensure(
            self.identity().as_ref() == Some(identity),
            "本机身份已改变，未更新账号租约",
        )?;
        let (tx, rx) = mpsc::sync_channel(1);
        self.commands
            .try_send(Action::Account {
                identity: identity.clone(),
                certificates,
                cancel: cancel.clone(),
                reply: tx,
            })
            .map_err(|_| "本机账号租约队列忙")?;
        let until = Instant::now() + Duration::from_secs(12);
        loop {
            if cancel.load(Ordering::Acquire) {
                return Err("账号租约已取消".into());
            }
            match rx.recv_timeout(Duration::from_millis(100)) {
                Ok(result) => return result,
                Err(mpsc::RecvTimeoutError::Disconnected) => {
                    return Err("本机租约任务已结束".into())
                }
                Err(_) if Instant::now() >= until => {
                    cancel.store(true, Ordering::Release);
                    return Err("本机租约结果未确认".into());
                }
                Err(_) => {}
            }
        }
    }
}

impl crate::engine::Engine {
    pub(crate) fn account_leases(
        &self,
        shared: &Shared,
        identity: &Value,
        certificates: Vec<String>,
        cancel: &AtomicBool,
    ) -> Result<()> {
        let current = || {
            let state = shared.view();
            ensure(
                state.phase == "running"
                    && state.account_identity.as_ref() == Some(identity)
                    && !shared.cancel.load(Ordering::Acquire)
                    && !cancel.load(Ordering::Acquire),
                "本机账号租约已过期",
            )
        };
        current()?;
        let api = self.api()?;
        for pem in &certificates {
            ensure(pem.len() <= 4096, "账号证书过大")?;
            crate::tls::der(pem.as_bytes())?;
        }
        let token = api.get("/api/csrf-token", cancel)?;
        let token = token["csrf_token"].as_str().ok_or("账号租约缺少本机授权")?;
        current()?;
        let response = api.post(
            "/api/account/leases",
            &json!({"host":identity["uuid"],"certificates":certificates}),
            token,
            cancel,
        )?;
        current()?;
        ensure(response["status"] == true, "主机未确认应用账号租约")
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn account_bridge_rejects_unowned_host_and_cancelled_or_stale_lease_without_writes() {
        let root =
            std::env::temp_dir().join(format!("account-host-boundary-{}", std::process::id()));
        let mut host = crate::Host::new(root.join("profile"), root.join("runtime")).unwrap();
        let account = host.account_bridge();
        assert!(account.identity().is_none());
        assert!(account
            .replace(
                &json!({"uuid":"synthetic"}),
                vec![],
                Arc::new(AtomicBool::new(false))
            )
            .is_err());
        let identity = json!({"uuid":"synthetic","generation":1});
        host.shared.edit(|s| {
            s.phase = "running";
            s.account_identity = Some(identity.clone());
        });
        assert!(account
            .replace(&identity, vec![], Arc::new(AtomicBool::new(true)))
            .is_err());
        assert!(account
            .replace(
                &json!({"uuid":"synthetic","generation":2}),
                vec![],
                Arc::new(AtomicBool::new(false))
            )
            .is_err());
        host.shared.edit(|s| {
            s.phase = "stopped";
            s.account_identity = None;
        });
        host.shutdown(Duration::from_secs(1)).unwrap();
        assert!(!root.exists());
    }
}
