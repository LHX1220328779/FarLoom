//! Native-only, memory-only identity for one directory-authorized connection.
//! Never serialized to the renderer, devices.json or the manual pairing store.
use crate::{
    check,
    crypto::{Certificate, Identity, Secret},
    wire::Endpoint,
    Result,
};
use serde_json::Value;
use std::sync::{
    atomic::{AtomicBool, Ordering},
    Arc, Mutex,
};
use std::time::{Duration, Instant};

#[derive(Clone)]
pub struct AccountIdentity(Arc<Identity>);
impl AccountIdentity {
    pub fn generate() -> Result<Self> {
        Ok(Self(Arc::new(Identity::generate()?)))
    }
    pub fn certificate(&self) -> Result<String> {
        String::from_utf8(self.0.certificate.clone()).map_err(|_| "临时证书编码无效".into())
    }
    pub(crate) fn identity(&self) -> Identity {
        Identity {
            certificate: self.0.certificate.clone(),
            key: Secret(self.0.key.0.clone()),
            unique_id: self.0.unique_id.clone(),
        }
    }
}

#[derive(Clone)]
pub struct AccountGrant {
    identity: AccountIdentity,
    pub(crate) endpoint: Endpoint,
    pub(crate) pem: Vec<u8>,
    pub(crate) uuid: String,
    pub(crate) cancelled: Arc<AtomicBool>,
    until: Arc<Mutex<Instant>>,
    refresh: Arc<AtomicBool>,
}
impl AccountGrant {
    // Local authority stays shorter than Sunshine (18 s), directory presence
    // (20 s) and the directory grant (24 s). Failed calls never extend it.
    const VALIDITY: Duration = Duration::from_secs(10);
    /// Call only with a host returned by the authenticated directory after its
    /// host reports successful lease installation. This is not an IPC method.
    pub fn new(identity: AccountIdentity, host: &Value) -> Result<Self> {
        let address = host["address"].as_str().ok_or("授权未返回主机地址")?;
        let uuid = host["uuid"].as_str().ok_or("授权未返回主机身份")?;
        check(
            uuid.len() == 36
                && uuid.chars().enumerate().all(|(i, c)| {
                    if [8, 13, 18, 23].contains(&i) {
                        c == '-'
                    } else {
                        c.is_ascii_hexdigit()
                    }
                }),
            "授权主机身份无效",
        )?;
        let pem = host["pem"]
            .as_str()
            .filter(|p| p.len() <= 4096)
            .ok_or("授权未返回主机证书")?
            .as_bytes()
            .to_vec();
        Certificate::parse(&pem)?;
        Ok(Self {
            identity,
            endpoint: Endpoint::parse(address)?,
            pem,
            uuid: uuid.into(),
            cancelled: Arc::new(AtomicBool::new(false)),
            until: Arc::new(Mutex::new(Instant::now() + Self::VALIDITY)),
            refresh: Arc::new(AtomicBool::new(false)),
        })
    }
    pub fn current(&self) -> bool {
        !self.cancelled.load(Ordering::Acquire)
            && Instant::now() < *self.until.lock().unwrap_or_else(|e| e.into_inner())
    }
    pub fn revoke(&self) {
        self.cancelled.store(true, Ordering::Release);
    }
    pub fn renew(&self, host: &Value) -> Result<()> {
        self.renew_requested_at(host, Instant::now())
    }
    pub fn renew_requested_at(&self, host: &Value, requested: Instant) -> Result<()> {
        check(
            host["address"] == self.endpoint.selected
                && host["uuid"] == self.uuid
                && host["pem"].as_str().map(str::as_bytes) == Some(self.pem.as_slice()),
            "连接授权主机身份已改变",
        )?;
        let mut until = self.until.lock().map_err(|_| "授权状态不可用")?;
        let now = Instant::now();
        check(!self.cancelled.load(Ordering::Acquire) && now < *until
            && requested <= now && now < requested + Self::VALIDITY,
            "连接授权已过期，需重新发起")?;
        *until = requested + Self::VALIDITY;
        Ok(())
    }
    pub fn request_refresh(&self) { self.refresh.store(true, Ordering::Release); }
    pub fn take_refresh_request(&self) -> bool { self.refresh.swap(false, Ordering::AcqRel) }
    pub fn confirmed_since(&self, at: Instant) -> bool {
        self.current() && self.deadline() >= at + Self::VALIDITY
    }
    pub fn address(&self) -> &str {
        &self.endpoint.selected
    }
    pub fn host_uuid(&self) -> &str {
        &self.uuid
    }
    pub(crate) fn identity(&self) -> Identity {
        self.identity.identity()
    }
    pub(crate) fn deadline(&self) -> Instant {
        *self.until.lock().unwrap_or_else(|e| e.into_inner())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    #[test]
    fn account_grant_expiry_revocation_and_identity_change_cannot_renew() {
        let client = AccountIdentity::generate().unwrap();
        let server = AccountIdentity::generate().unwrap();
        let host = json!({"address":"192.0.2.42","uuid":"11223344-5566-7788-99aa-bbccddeeff00","pem":server.certificate().unwrap()});
        let grant = AccountGrant::new(client.clone(), &host).unwrap();
        assert!(grant.current());
        grant.renew(&host).unwrap();
        let mut changed = host.clone();
        changed["uuid"] = "11223344-5566-7788-99aa-bbccddeeff11".into();
        assert!(grant.renew(&changed).is_err());
        grant.revoke();
        assert!(!grant.current());
        assert!(grant.renew(&host).is_err());
        let expired = AccountGrant::new(client, &host).unwrap();
        *expired.until.lock().unwrap() = Instant::now() - Duration::from_secs(1);
        assert!(!expired.current());
        assert!(expired.renew(&host).is_err());
    }
}
