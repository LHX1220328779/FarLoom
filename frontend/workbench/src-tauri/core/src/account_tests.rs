use super::*;
use std::{
    io::{BufRead, BufReader, Write},
    process::{Child, ChildStdin, ChildStdout, Command as Process, Stdio},
};

struct Pipe {
    child: Child,
    input: Option<ChildStdin>,
    output: BufReader<ChildStdout>,
}
impl Pipe {
    fn new() -> Self {
        let fixture = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../../../account/bridge-fixture.mjs");
        let mut child = Process::new("node")
            .arg("--disable-warning=ExperimentalWarning")
            .arg(fixture)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()
            .unwrap();
        Self {
            input: child.stdin.take(),
            output: BufReader::new(child.stdout.take().unwrap()),
            child,
        }
    }
    fn call(
        &mut self,
        route: &str,
        data: &Value,
        credential: &str,
        session: &str,
    ) -> ProviderResult<Value> {
        writeln!(
            self.input.as_mut().unwrap(),
            "{}",
            json!({"route":route,"data":data,"credential":credential,"session":session})
        )
        .unwrap();
        let mut line = String::new();
        self.output.read_line(&mut line).unwrap();
        let reply: Value = serde_json::from_str(&line).unwrap();
        if reply["ok"] == true {
            Ok(reply["value"].clone())
        } else {
            Err(ProviderError {
                status: reply["status"].as_u64().unwrap() as u16,
                transient: false,
                message: "私有服务拒绝请求".into(),
            })
        }
    }
}
impl Drop for Pipe {
    fn drop(&mut self) {
        self.input.take();
        let _ = self.child.wait();
    }
}
struct PipeProvider(Arc<Mutex<Pipe>>);
impl Provider for PipeProvider {
    fn kind(&self) -> &str {
        "private"
    }
    fn request(
        &mut self,
        route: &str,
        data: &Value,
        credential: &str,
        session: &str,
        cancel: &AtomicBool,
    ) -> ProviderResult<Value> {
        require(!cancel.load(Ordering::Acquire), "已取消")?;
        self.0
            .lock()
            .unwrap()
            .call(route, data, credential, session)
    }
}
#[derive(Default)]
struct Applied {
    calls: usize,
    certificates: Vec<String>,
    fail: bool,
    stops: usize,
}
struct FixtureHost {
    identity: Value,
    applied: Arc<Mutex<Applied>>,
}
impl LeaseHost for FixtureHost {
    fn identity(&self) -> Option<Value> {
        Some(self.identity.clone())
    }
    fn access(&self, enabled: bool, _cancel: Arc<AtomicBool>) -> Result<(), String> {
        if !enabled {
            self.applied.lock().unwrap().stops += 1;
        }
        Ok(())
    }
    fn replace(
        &self,
        identity: &Value,
        certificates: Vec<String>,
        cancel: Arc<AtomicBool>,
    ) -> Result<(), String> {
        if cancel.load(Ordering::Acquire) || identity != &self.identity {
            return Err("过期主机".into());
        }
        let mut state = self.applied.lock().unwrap();
        state.calls += 1;
        if state.fail {
            return Err("合成主机拒绝租约".into());
        }
        state.certificates = certificates;
        Ok(())
    }
}
fn actor(
    pipe: &Arc<Mutex<Pipe>>,
    host: Option<Box<dyn LeaseHost>>,
    store: Option<IdentityStore>,
) -> Actor {
    let (changes, _) = mpsc::sync_channel(1);
    let shared = Arc::new(Shared {
        view: Mutex::new(empty(true, "private")),
        cancel: Mutex::new(Arc::new(AtomicBool::new(false))),
        fence: Mutex::new(()),
        connection: Mutex::new(None),
        active: Mutex::new(None),
        changes,
    });
    Actor::new(Box::new(PipeProvider(pipe.clone())), host, store, shared)
}
fn cancel(actor: &Actor) -> Arc<AtomicBool> {
    actor.shared.cancel.lock().unwrap().clone()
}
fn sign(actor: &mut Actor, pipe: &Arc<Mutex<Pipe>>, subject: &str) {
    let c = cancel(actor);
    actor.action("login", json!({}), &c).unwrap();
    assert_eq!(actor.view()["signed"], false);
    assert_eq!(actor.view()["qr"], "");
    assert_eq!(actor.view()["wechatAvailable"], false);
    pipe.lock()
        .unwrap()
        .call(
            "fixture/confirm",
            &json!({"subject":subject}),
            &actor.credential,
            "",
        )
        .unwrap();
    actor.login_poll(&c).unwrap();
    assert_eq!(actor.view()["signed"], true);
}
fn fixture_identity() -> Value {
    let identity = AccountIdentity::generate().unwrap();
    json!({"uuid":"11223344-5566-7788-99aa-bbccddeeff00","address":"192.0.2.42","pem":identity.certificate().unwrap(),"generation":1})
}
#[test]
fn startup_service_failure_can_be_rechecked_without_enabling_access() {
    // Regression for the reported startup failure state, using the existing
    // directory fixture. No real network or user configuration is changed.
    struct StartupProvider { inner: PipeProvider, first: bool }
    impl Provider for StartupProvider {
        fn kind(&self) -> &str { "private" }
        fn request(&mut self, route: &str, data: &Value, credential: &str, session: &str,
            cancel: &AtomicBool) -> ProviderResult<Value> {
            if route == "capabilities" && self.first {
                self.first = false;
                return Err(ProviderError::local("无法连接设备服务，请检查网络后重新检查服务"));
            }
            self.inner.request(route, data, credential, session, cancel)
        }
    }
    fn settled(account: &Account) -> Value {
        let end = Instant::now() + Duration::from_secs(5);
        loop {
            let s = account.snapshot();
            if s["working"] == false { return s; }
            assert!(Instant::now() < end, "Account did not finish ordinary initialization");
            thread::sleep(Duration::from_millis(10));
        }
    }
    let pipe = Arc::new(Mutex::new(Pipe::new()));
    let mut account = Account::configured(Box::new(StartupProvider {
        inner: PipeProvider(pipe), first: true,
    }), None, None);
    let failed = settled(&account);
    assert_eq!(failed["pairingMessage"], failed["error"], "Startup error must replace the stale waiting text");
    assert_eq!(failed["servicePhase"], "error");
    assert_eq!(failed["serviceStage"], "capabilities");
    assert_eq!(failed["serviceErrorCode"], "connect_failed");
    assert_eq!(failed["pairingReady"], false);
    account.dispatch("account.refresh", &json!({})).unwrap();
    let recovered = settled(&account);
    assert_eq!(recovered["servicePhase"], "ready");
    assert_eq!(recovered["pairingReady"], true);
    assert_eq!(recovered["deviceRegistered"], true);
    assert_eq!(recovered["error"], "");
    assert_eq!(recovered["serviceErrorCode"], "");
    assert_eq!(recovered["access"], false);
    assert_eq!(recovered["code"], "");
    assert_eq!(recovered["signed"], false);
    account.shutdown().unwrap();
}
#[test]
fn normal_device_pairing_without_login_persists_and_reconnects() {
    let pipe = Arc::new(Mutex::new(Pipe::new()));
    let root = std::env::temp_dir().join(format!("device-pairing-{}", std::process::id()));
    let applied = Arc::new(Mutex::new(Applied::default()));
    let identity = fixture_identity();
    let mut host = actor(&pipe, Some(Box::new(FixtureHost {
        identity: identity.clone(), applied: applied.clone(),
    })), Some(IdentityStore::new(root.clone(), "normal-device-service".into())));
    let mut controller = actor(&pipe, None, None);
    let h = cancel(&host); let c = cancel(&controller);
    host.action("refresh", json!({}), &h).unwrap();
    controller.action("refresh", json!({}), &c).unwrap();
    assert_eq!(host.view()["signed"], false);
    assert_eq!(host.view()["deviceRegistered"], true);
    assert_eq!(host.view()["pairingReady"], true);
    assert!(root.join("account-identity.json").is_file());
    host.action("access", json!({"value":true}), &h).unwrap();
    let first = host.view()["code"].clone();
    assert_eq!(first.as_str().unwrap().len(), 6);
    host.action("code", json!({}), &h).unwrap();
    assert_ne!(first, host.view()["code"]);
    controller.action("connect", json!({"target":host.device,"password":host.view()["code"],"mode":"temporary"}), &c).unwrap();
    host.presence(&h).unwrap(); controller.renew(&c).unwrap();
    assert_eq!(controller.view()["connectionPhase"], "authorized");
    assert!(controller.remote.as_ref().unwrap().current());
    assert_eq!(applied.lock().unwrap().certificates.len(), 1);
    controller.action("disconnect", json!({}), &c).unwrap(); host.presence(&h).unwrap();
    assert!(applied.lock().unwrap().certificates.is_empty());
    host.action("password", json!({"password":"ordinary-device-code"}), &h).unwrap();
    host.action("access", json!({"value":false}), &h).unwrap();
    let host_id = host.device.clone();
    let mut reopened = actor(&pipe, Some(Box::new(FixtureHost { identity, applied })),
        Some(IdentityStore::new(root.clone(), "normal-device-service".into())));
    let h = cancel(&reopened);
    reopened.action("refresh", json!({}), &h).unwrap();
    assert_eq!(reopened.device, host_id);
    assert_eq!(reopened.view()["permanent"], true);
    assert_eq!(reopened.view()["signed"], false);
    reopened.action("access", json!({"value":true}), &h).unwrap();
    controller.action("connect", json!({"target":host_id,"password":"ordinary-device-code","mode":"permanent"}), &c).unwrap();
    reopened.presence(&h).unwrap(); controller.renew(&c).unwrap();
    assert!(controller.remote.as_ref().unwrap().current());
    controller.disconnect(); reopened.action("access", json!({"value":false}), &h).unwrap();
    std::fs::remove_dir_all(root).unwrap();
}

#[test]
fn stopping_local_access_does_not_depend_on_directory_presence() {
    struct UnreachableDirectory;
    impl Provider for UnreachableDirectory {
        fn kind(&self) -> &str {
            "private"
        }
        fn request(
            &mut self,
            _route: &str,
            _data: &Value,
            _credential: &str,
            _session: &str,
            _cancel: &AtomicBool,
        ) -> ProviderResult<Value> {
            Err(ProviderError::local("设备服务暂时不可达"))
        }
    }

    let pipe = Arc::new(Mutex::new(Pipe::new()));
    let applied = Arc::new(Mutex::new(Applied::default()));
    let mut host = actor(&pipe, Some(Box::new(FixtureHost {
        identity: fixture_identity(), applied: applied.clone(),
    })), None);
    let operation = cancel(&host);
    host.action("refresh", json!({}), &operation).unwrap();
    host.action("access", json!({"value": true}), &operation).unwrap();
    assert_eq!(host.view()["access"], true);
    assert_eq!(host.view()["code"].as_str().unwrap().len(), 6);

    host.provider = Box::new(UnreachableDirectory);
    let stopped = host.action("access", json!({"value": false}), &operation);
    assert_eq!(applied.lock().unwrap().stops, 1, "the owned host must stop locally");
    stopped.unwrap();
    assert_eq!(host.view()["access"], false);
    assert_eq!(host.view()["code"], "");
    assert_eq!(host.view()["fresh"], false);
}

#[test]
fn account_identity_persists_only_after_login_and_preserves_manual_pairing() {
    use std::os::unix::fs::PermissionsExt;
    let pipe = Arc::new(Mutex::new(Pipe::new()));
    let root = std::env::temp_dir().join(format!("account-store-{}", std::process::id()));
    std::fs::create_dir(&root).unwrap();
    std::fs::set_permissions(&root, std::fs::Permissions::from_mode(0o700)).unwrap();
    let manual = b"synthetic untouched manual pairing sentinel\n";
    std::fs::write(root.join("devices.json"), manual).unwrap();
    let mut a = actor(
        &pipe,
        None,
        Some(IdentityStore::new(
            root.clone(),
            "synthetic-provider".into(),
        )),
    );
    sign(&mut a, &pipe, "synthetic-owner");
    let id = a.device.clone();
    let stored: Value =
        serde_json::from_slice(&std::fs::read(root.join("account-identity.json")).unwrap())
            .unwrap();
    assert_eq!(stored["id"], id);
    assert_eq!(stored.as_object().unwrap().len(), 4);
    assert!(stored.get("session").is_none());
    assert!(stored.get("password").is_none());
    assert!(stored.get("key").is_none());
    assert_eq!(
        std::fs::metadata(root.join("account-identity.json"))
            .unwrap()
            .permissions()
            .mode()
            & 0o777,
        0o600
    );
    let c = cancel(&a);
    a.action("logout", json!({}), &c).unwrap();
    assert_eq!(a.view()["signed"], false);
    let mut b = actor(
        &pipe,
        None,
        Some(IdentityStore::new(
            root.clone(),
            "synthetic-provider".into(),
        )),
    );
    let c = cancel(&b);
    b.initialize(&c).unwrap();
    assert_eq!(b.device, id);
    assert_eq!(b.view()["signed"], false);
    assert_eq!(std::fs::read(root.join("devices.json")).unwrap(), manual);
    // A second native owner cannot replace an identity changed on disk.
    std::fs::write(root.join("account-identity.json"), b"{}").unwrap();
    assert!(b
        .store
        .as_mut()
        .unwrap()
        .commit(&id, &b.credential)
        .is_err());
    std::fs::remove_dir_all(root).unwrap();
}
#[test]
fn account_boundary_real_directory_codes_revocation_acknowledgement_and_no_manual_writes() {
    let pipe = Arc::new(Mutex::new(Pipe::new()));
    let applied = Arc::new(Mutex::new(Applied::default()));
    let mut host = actor(
        &pipe,
        Some(Box::new(FixtureHost {
            identity: fixture_identity(),
            applied: applied.clone(),
        })),
        None,
    );
    let mut controller = actor(&pipe, None, None);
    let mut guest = actor(&pipe, None, None);
    sign(&mut host, &pipe, "synthetic-owner");
    sign(&mut controller, &pipe, "synthetic-owner");
    sign(&mut guest, &pipe, "synthetic-guest");
    let hc = cancel(&host);
    let cc = cancel(&controller);
    let gc = cancel(&guest);
    host.action("access", json!({"value":true}), &hc).unwrap();
    controller.presence(&cc).unwrap();
    guest.presence(&gc).unwrap();
    assert!(controller.view()["devices"]
        .as_array()
        .unwrap()
        .iter()
        .any(|d| d["id"] == host.device));
    assert!(!guest.view()["devices"]
        .as_array()
        .unwrap()
        .iter()
        .any(|d| d["id"] == host.device));
    assert_eq!(
        guest
            .action("connect", json!({"target":host.device}), &gc)
            .unwrap_err()
            .status,
        403
    );
    controller
        .action("connect", json!({"target":host.device}), &cc)
        .unwrap();
    assert!(controller.remote.is_none());
    assert!(controller.shared.connection.lock().unwrap().is_none());
    host.presence(&hc).unwrap();
    controller.renew(&cc).unwrap();
    assert!(controller.remote.as_ref().unwrap().current());
    assert_eq!(applied.lock().unwrap().certificates.len(), 1);
    controller.disconnect();
    host.presence(&hc).unwrap();
    assert!(applied.lock().unwrap().certificates.is_empty());
    host.action("code", json!({}), &hc).unwrap();
    let code = host.view()["code"].clone();
    guest
        .action(
            "connect",
            json!({"target":host.device,"password":code}),
            &gc,
        )
        .unwrap();
    host.presence(&hc).unwrap();
    guest.renew(&gc).unwrap();
    assert_eq!(host.view()["code"], "");
    guest.disconnect();
    assert_eq!(
        guest
            .action(
                "connect",
                json!({"target":host.device,"password":code}),
                &gc
            )
            .unwrap_err()
            .status,
        403
    );
    host.action(
        "password",
        json!({"password":"synthetic-permanent-code"}),
        &hc,
    )
    .unwrap();
    assert_eq!(host.view()["permanent"], true);
    guest
        .action(
            "connect",
            json!({"target":host.device,"password":"synthetic-permanent-code"}),
            &gc,
        )
        .unwrap();
    host.presence(&hc).unwrap();
    guest.renew(&gc).unwrap();
    let first = guest.remote.as_ref().unwrap().clone();
    guest.disconnect();
    assert!(!first.current());
    guest
        .action(
            "connect",
            json!({"target":host.device,"password":"synthetic-permanent-code"}),
            &gc,
        )
        .unwrap();
    host.presence(&hc).unwrap();
    guest.renew(&gc).unwrap();
    host.action("password", json!({"password":""}), &hc)
        .unwrap();
    assert_eq!(host.view()["permanent"], false);
    assert!(applied.lock().unwrap().certificates.is_empty());
    let e = guest.renew(&gc).unwrap_err();
    assert_eq!(e.status, 403);
    guest.failed(e, &gc);
    assert!(guest.remote.is_none());
    // A host that rejects installation must never cause provider grant readiness.
    host.action("code", json!({}), &hc).unwrap();
    guest
        .action(
            "connect",
            json!({"target":host.device,"password":host.view()["code"]}),
            &gc,
        )
        .unwrap();
    applied.lock().unwrap().fail = true;
    assert!(host.presence(&hc).is_err());
    guest.renew(&gc).unwrap();
    assert!(guest.remote.is_none());
    applied.lock().unwrap().fail = false;
    guest.disconnect();
    host.local_logout();
    controller.local_logout();
    guest.local_logout();
}
#[test]
fn account_login_cancellation_expiry_and_pending_preserve_only_device_registration() {
    let pipe = Arc::new(Mutex::new(Pipe::new()));
    let path = std::env::temp_dir().join(format!("account-cancel-{}", std::process::id()));
    assert!(!path.exists());
    let mut a = actor(
        &pipe,
        None,
        Some(IdentityStore::new(
            path.clone(),
            "synthetic-provider".into(),
        )),
    );
    let c = cancel(&a);
    a.initialize(&c).unwrap();
    let registered = std::fs::read(path.join("account-identity.json")).unwrap();
    a.action("login", json!({}), &c).unwrap();
    a.login_poll(&c).unwrap();
    assert_eq!(std::fs::read(path.join("account-identity.json")).unwrap(), registered);
    let poll = a.login.clone();
    a.action("cancelLogin", json!({}), &c).unwrap();
    assert_eq!(std::fs::read(path.join("account-identity.json")).unwrap(), registered);
    assert_eq!(
        a.call("login/poll", json!({"poll":poll}), &c)
            .unwrap_err()
            .status,
        410
    );
    a.action("login", json!({}), &c).unwrap();
    pipe.lock()
        .unwrap()
        .call("fixture/advance", &json!({"milliseconds":180001}), "", "")
        .unwrap();
    assert_eq!(a.login_poll(&c).unwrap_err().status, 410);
    assert_eq!(std::fs::read(path.join("account-identity.json")).unwrap(), registered);
    // A provider-confirmed but locally cancelled poll cannot commit identity.
    a.action("login", json!({}), &c).unwrap();
    pipe.lock()
        .unwrap()
        .call(
            "fixture/confirm",
            &json!({"subject":"synthetic-owner"}),
            &a.credential,
            "",
        )
        .unwrap();
    c.store(true, Ordering::Release);
    assert!(a.login_poll(&c).is_err());
    assert_eq!(std::fs::read(path.join("account-identity.json")).unwrap(), registered);
    let fresh = Arc::new(AtomicBool::new(false));
    *a.shared.cancel.lock().unwrap() = fresh;
    a.cancel_login();
    std::fs::remove_dir_all(path).unwrap();
}
#[test]
fn account_workbench_rejects_replay_unknown_fields_and_renderer_authority() {
    let root = std::env::temp_dir().join(format!("account-boundary-{}", std::process::id()));
    let mut wb = crate::Workbench::new(root.clone(), false, false);
    let first = wb
        .dispatch("main", &json!({"id":1,"action":"ready"}))
        .unwrap();
    let channel = first["channel"].clone();
    assert_eq!(first["state"]["capabilities"]["account"], true);
    assert_eq!(first["state"]["account"]["signed"], false);
    let frame = json!({"id":2,"channel":channel,"action":"account.login","origin":"https://attacker.invalid"});
    assert_eq!(wb.dispatch("main", &frame).unwrap()["ok"], false);
    assert!(wb.dispatch("main", &frame).is_err());
    assert!(wb
        .dispatch(
            "other",
            &json!({"id":3,"channel":channel,"action":"account.login"})
        )
        .is_err());
    assert_eq!(wb.dispatch("main",&json!({"id":3,"channel":channel,"action":"account.password","password":"synthetic-secret"})).unwrap()["ok"],false);
    assert!(!root.exists());
}
#[test]
fn account_actor_late_login_response_is_cancelled_before_write() {
    use std::sync::Condvar;
    struct Delayed {
        entered: Arc<(Mutex<bool>, Condvar)>,
        release: Arc<(Mutex<bool>, Condvar)>,
        polling: bool,
    }
    impl Provider for Delayed {
        fn kind(&self) -> &str {
            "private"
        }
        fn request(
            &mut self,
            route: &str,
            _: &Value,
            _: &str,
            _: &str,
            _: &AtomicBool,
        ) -> ProviderResult<Value> {
            match route {
                "capabilities" => {
                    Ok(json!({"protocol":"farloom-account-v1","loginProvider":"private"}))
                }
                "register" => Ok(json!({"id":"123456789","credential":"d".repeat(43)})),
                "presence" => Ok(json!({"devices":[],"grants":[],"permanent":false})),
                "login" => Ok(json!({"poll":"p".repeat(43)})),
                "login/poll" => {
                    self.polling = true;
                    *self.entered.0.lock().unwrap() = true;
                    self.entered.1.notify_one();
                    let mut go = self.release.0.lock().unwrap();
                    while !*go {
                        go = self.release.1.wait(go).unwrap();
                    }
                    Ok(json!({"session":"s".repeat(43)}))
                }
                "logout" | "login/cancel" => Ok(json!({})),
                _ => Err(error("unexpected fixture route")),
            }
        }
    }
    let entered = Arc::new((Mutex::new(false), Condvar::new()));
    let release = Arc::new((Mutex::new(false), Condvar::new()));
    let root = std::env::temp_dir().join(format!("account-late-{}", std::process::id()));
    let mut a = Account::configured(
        Box::new(Delayed {
            entered: entered.clone(),
            release: release.clone(),
            polling: false,
        }),
        None,
        Some(IdentityStore::new(
            root.clone(),
            "synthetic-provider".into(),
        )),
    );
    let until = Instant::now() + Duration::from_secs(5);
    while a.snapshot()["working"] == true {
        assert!(Instant::now() < until);
        thread::sleep(Duration::from_millis(10));
    }
    assert_eq!(a.snapshot()["servicePhase"], "ready");
    let registered = std::fs::read(root.join("account-identity.json")).unwrap();
    a.dispatch("account.login", &json!({})).unwrap();
    let guard = entered.0.lock().unwrap();
    let (guard, timeout) = entered
        .1
        .wait_timeout_while(guard, Duration::from_secs(5), |v| !*v)
        .unwrap();
    assert!(!timeout.timed_out());
    drop(guard);
    a.dispatch("account.cancelLogin", &json!({})).unwrap();
    *release.0.lock().unwrap() = true;
    release.1.notify_one();
    let until = Instant::now() + Duration::from_secs(5);
    while a.snapshot()["working"] == true {
        assert!(Instant::now() < until);
        thread::sleep(Duration::from_millis(10));
    }
    assert_eq!(a.snapshot()["signed"], false);
    assert_eq!(std::fs::read(root.join("account-identity.json")).unwrap(), registered);
    a.shutdown().unwrap();
    std::fs::remove_dir_all(root).unwrap();
}
