use farloom_core::Workbench;
use serde_json::{json, Value};
use std::{
    fs::{self, OpenOptions},
    os::{
        fd::AsRawFd,
        unix::fs::{symlink, OpenOptionsExt, PermissionsExt},
    },
    path::PathBuf,
    sync::atomic::{AtomicU64, Ordering},
};

struct Fixture {
    path: PathBuf,
    core: Workbench,
    id: u64,
    channel: u64,
}
impl Fixture {
    fn new() -> Self {
        static SERIAL: AtomicU64 = AtomicU64::new(0);
        let path = std::env::temp_dir().join(format!(
            "farloom-core-test-{}-{}",
            std::process::id(),
            SERIAL.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir(&path).unwrap();
        fs::set_permissions(&path, fs::Permissions::from_mode(0o700)).unwrap();
        let root = json!({"version":1,"extension":{"keep":[1,"future"]},"devices":[
            {"name":"书房电脑","address":"DESK.local.","native_host_uuid":"paired-identity-01","profile":"balanced","extra":{"keep":true}},
            {"name":"办公电脑","address":"192.168.2.94","profile":"uhd"}
        ]});
        fs::write(
            path.join("devices.json"),
            serde_json::to_vec_pretty(&root).unwrap(),
        )
        .unwrap();
        fs::set_permissions(path.join("devices.json"), fs::Permissions::from_mode(0o600)).unwrap();
        let core = Workbench::new(path.clone(), false, false);
        Self {
            path,
            core,
            id: 0,
            channel: 0,
        }
    }
    fn send(&mut self, mut frame: Value) -> Value {
        self.id += 1;
        frame["id"] = self.id.into();
        if frame["action"] != "ready" {
            frame["channel"] = self.channel.into();
        }
        let reply = self.core.dispatch("main", &frame).unwrap();
        self.channel = reply["channel"].as_u64().unwrap();
        reply
    }
    fn stored(&self) -> Value {
        serde_json::from_slice(&fs::read(self.path.join("devices.json")).unwrap()).unwrap()
    }
    fn bytes(&self) -> Vec<u8> {
        fs::read(self.path.join("devices.json")).unwrap()
    }
}
impl Drop for Fixture {
    fn drop(&mut self) {
        fs::remove_dir_all(&self.path).unwrap();
    }
}

#[test]
fn shared_writable_legacy_root_and_appearance_report_exact_recovery_without_changes() {
    let mut f = Fixture::new();
    let appearance = f.path.join("workbench-appearance.ini");
    let bytes = b"[General]\ntheme=dark\nfuture_glass=preserve\n";
    fs::write(&appearance, bytes).unwrap();
    fs::set_permissions(&f.path, fs::Permissions::from_mode(0o775)).unwrap();
    fs::set_permissions(&appearance, fs::Permissions::from_mode(0o664)).unwrap();
    let library = f.bytes();
    let denied = f.send(json!({"action":"ready"}));
    assert_eq!(denied["ok"], false);
    let detail = denied["state"]["error"].as_str().unwrap();
    assert!(detail.contains("0775") && detail.contains(&format!("chmod 700 -- '{}'", f.path.display())), "{detail}");
    assert!(!detail.contains("-R") && !detail.contains("chown"));
    assert_eq!(fs::metadata(&f.path).unwrap().permissions().mode() & 0o777, 0o775);
    assert_eq!(fs::read(&appearance).unwrap(), bytes);
    // A deliberate single-object user repair, followed by the real ready path.
    fs::set_permissions(&f.path, fs::Permissions::from_mode(0o700)).unwrap();
    let denied = f.send(json!({"action":"ready"}));
    assert_eq!(denied["ok"], false);
    let detail = denied["state"]["error"].as_str().unwrap();
    assert!(detail.contains("0664") && detail.contains(&format!("chmod 600 -- '{}'", appearance.display())), "{detail}");
    assert_eq!(fs::metadata(&appearance).unwrap().permissions().mode() & 0o777, 0o664);
    assert_eq!(fs::read(&appearance).unwrap(), bytes);
    fs::set_permissions(&appearance, fs::Permissions::from_mode(0o600)).unwrap();
    let ready = f.send(json!({"action":"devices.refresh"}));
    assert_eq!(ready["ok"], true);
    assert_eq!(ready["state"]["appearance"]["theme"], "dark");
    assert_eq!(fs::read(&appearance).unwrap(), bytes);
    assert_eq!(f.bytes(), library);
}

#[test]
fn appearance_migration_saves_reopens_preserves_unknown_and_refuses_stale_write() {
    let mut f = Fixture::new();
    let path = f.path.join("workbench-appearance.ini");
    fs::write(&path, b"; old style\n[General]\ntheme=dark\nfuture_glass=keep\n[other]\ntheme=original\n").unwrap();
    fs::set_permissions(&path, fs::Permissions::from_mode(0o644)).unwrap();
    f.send(json!({"action":"ready"}));
    let prefs = json!({"theme":"light","solid":true,"reduceMotion":true,"contrast":false});
    assert_eq!(f.send(json!({"action":"appearance.set","prefs":prefs}))["ok"], true);
    let bytes = fs::read_to_string(&path).unwrap();
    assert!(bytes.contains("future_glass=keep") && bytes.contains("[other]\ntheme=original"));
    for _ in 0..3 {
        assert_eq!(f.send(json!({"action":"appearance.set","prefs":prefs}))["ok"], true);
        assert_eq!(fs::read_to_string(&path).unwrap(), bytes);
    }
    assert_eq!(bytes.matches("[General]").count(), 1);
    assert_eq!(fs::metadata(&path).unwrap().permissions().mode() & 0o777, 0o600);
    let mut reopened = Workbench::new(f.path.clone(),false,false);
    let state = reopened.dispatch("main", &json!({"id":1,"action":"ready"})).unwrap();
    assert_eq!(state["state"]["appearance"],prefs);
    fs::write(&path, bytes.replace("theme=light", "theme=dark")).unwrap();
    assert_eq!(f.send(json!({"action":"appearance.set","prefs":prefs}))["ok"], false);
    assert!(fs::read_to_string(path).unwrap().contains("theme=dark"));
}

#[test]
fn existing_state_is_loaded_without_writes_or_invented_connection_state() {
    let mut f = Fixture::new();
    let before = f.bytes();
    fs::write(
        f.path.join("workbench-appearance.ini"),
        "[General]\ntheme=dark\nsolid=true\nfuture=keep\n[other]\ntheme=light\n",
    )
    .unwrap();
    fs::set_permissions(
        f.path.join("workbench-appearance.ini"),
        fs::Permissions::from_mode(0o644),
    )
    .unwrap();
    let reply = f.send(json!({"action":"ready"}));
    assert_eq!(reply["ok"], true);
    assert_eq!(reply["state"]["devices"][0]["address"], "desk.local");
    assert_eq!(reply["state"]["appearance"]["theme"], "dark");
    assert_eq!(reply["state"]["appearance"]["solid"], true);
    assert!(reply["state"].get("session").is_none());
    assert_eq!(reply["state"]["capabilities"]["connect"], false);
    assert_eq!(f.bytes(), before);
    assert!(!f.path.join("devices.json.lock").exists());
}

#[test]
fn rename_and_remove_preserve_identity_unknown_fields_and_private_mode() {
    let mut f = Fixture::new();
    let original = f.stored();
    let ready = f.send(json!({"action":"ready"}));
    let old_id = ready["state"]["selected"].clone();
    let renamed = f.send(json!({"action":"device.rename","device":old_id,"name":"新名称"}));
    assert_eq!(renamed["ok"], true);
    assert_eq!(
        f.stored()["devices"][0]["native_host_uuid"],
        original["devices"][0]["native_host_uuid"]
    );
    assert_eq!(
        f.stored()["devices"][0]["extra"],
        original["devices"][0]["extra"]
    );
    assert_eq!(f.stored()["extension"], original["extension"]);
    assert_eq!(f.stored()["version"], 2);
    assert_eq!(
        fs::metadata(f.path.join("devices.json"))
            .unwrap()
            .permissions()
            .mode()
            & 0o777,
        0o600
    );
    let bytes = f.bytes();
    assert_eq!(
        f.send(json!({"action":"device.remove","device":old_id}))["ok"],
        false
    );
    assert_eq!(f.bytes(), bytes);
    let removed = f.send(json!({"action":"device.remove","device":renamed["state"]["selected"]}));
    assert_eq!(removed["ok"], true);
    assert_eq!(f.stored()["devices"].as_array().unwrap().len(), 1);
    assert_eq!(f.stored()["devices"][0], original["devices"][1]);
}

#[test]
fn quality_apply_commits_real_bytes_and_cancel_never_writes() {
    let mut f = Fixture::new();
    f.send(json!({"action":"ready"}));
    let before = f.bytes();
    let begin = f.send(json!({"action":"quality.begin"}));
    assert_eq!(begin["ok"], true);
    assert_eq!(f.send(json!({"action":"devices.refresh"}))["ok"], false);
    let mut quality = begin["state"]["quality"].clone();
    quality["width"] = 3840.into();
    quality["height"] = 2160.into();
    quality["fps"] = 120.into();
    quality["bitrateKbps"] = 80000.into();
    quality["autoBitrate"] = true.into();
    quality["autoBitrateFloorKbps"] = 1000.into();
    let applied = f.send(json!({"action":"quality.apply","draft":quality}));
    assert_eq!(applied["ok"], true);
    assert_ne!(f.bytes(), before);
    assert_eq!(f.stored()["devices"][0]["settings"]["bitrate_kbps"], 80000);
    assert_eq!(
        f.stored()["devices"][0]["native_host_uuid"],
        "paired-identity-01"
    );
    let saved = f.bytes();
    f.send(json!({"action":"quality.begin"}));
    assert_eq!(f.send(json!({"action":"quality.cancel"}))["ok"], true);
    assert_eq!(f.bytes(), saved);
    let refreshed = f.send(json!({"action":"devices.refresh"}));
    assert_eq!(refreshed["state"]["quality"]["fps"], 120);
}

#[test]
fn minimum_resolution_legacy_reject_correct_apply_and_reopen_preserve_preferences() {
    let mut f = Fixture::new();
    let mut root=f.stored();
    root["devices"][0]["profile"]="relay".into();
    fs::write(f.path.join("devices.json"),serde_json::to_vec(&root).unwrap()).unwrap();
    let before=f.bytes();
    let ready=f.send(json!({"action":"ready"}));
    assert_eq!(ready["state"]["quality"]["width"],1280); // read-only migration input
    assert_eq!(f.bytes(),before);
    let begin=f.send(json!({"action":"quality.begin"}));
    let choices=begin["state"]["qualityChoices"]["resolution"].as_array().unwrap();
    assert_eq!(choices.iter().map(|c|c["value"].as_str().unwrap()).collect::<Vec<_>>(),vec!["1920x1080","2560x1440","3840x2160"]);
    let original=begin["state"]["quality"].clone();
    let denied=f.send(json!({"action":"quality.apply","draft":original}));
    assert_eq!(denied["ok"],false);
    assert!(denied["state"]["error"].as_str().unwrap().contains("1080P"));
    f.send(json!({"action":"quality.cancel"}));
    assert_eq!(f.bytes(),before);
    for (w,h) in [(1920,1080),(2560,1440),(3840,2160)] {
        f.send(json!({"action":"quality.begin"}));
        let mut draft=original.clone();draft["width"]=w.into();draft["height"]=h.into();
        assert_eq!(f.send(json!({"action":"quality.apply","draft":draft}))["ok"],true);
        let saved=f.stored();
        assert_eq!(saved["devices"][0]["settings"]["fps"],30);
        assert_eq!(saved["devices"][0]["settings"]["bitrate_kbps"],4000);
        assert_eq!(saved["devices"][0]["native_host_uuid"],root["devices"][0]["native_host_uuid"]);
        assert_eq!(saved["devices"][0]["extra"],root["devices"][0]["extra"]);
        assert_eq!(saved["extension"],root["extension"]);
        f.core=Workbench::new(f.path.clone(),false,false);
        let reopened=f.send(json!({"action":"ready"}));
        assert_eq!(reopened["state"]["quality"]["width"],w);
        assert_eq!(reopened["state"]["quality"]["height"],h);
        assert_eq!(reopened["state"]["quality"]["bitrateKbps"],4000);
    }
}

#[test]
fn minimum_resolution_connect_rejects_before_host_inspection_or_viewer_start() {
    let mut f=Fixture::new();
    let mut root=f.stored();root["devices"][0]["profile"]="relay".into();
    fs::write(f.path.join("devices.json"),serde_json::to_vec(&root).unwrap()).unwrap();
    let before=f.bytes();
    let runtime=f.path.join("runtime");
    fs::create_dir_all(runtime.join("bin")).unwrap();
    fs::write(runtime.join("manifest.json"),br#"{"runtime_kind":"farloom-noqt-v1"}"#).unwrap();
    // Deliberately unexecutable: rejecting a saved size must not need Viewer caps.
    fs::write(runtime.join("bin/farloom-noqt-viewer"),b"must never execute").unwrap();
    f.core=Workbench::with_host(f.path.clone(),runtime,false,false).unwrap();
    f.send(json!({"action":"ready"}));
    let reply=f.send(json!({"action":"session.connect"}));
    assert_eq!(reply["ok"],false);
    assert!(reply["state"]["session"]["detail"].as_str().unwrap().contains("1080P"));
    assert_eq!(reply["state"]["session"]["busy"],false);
    assert_eq!(f.bytes(),before);
}

#[test]
fn historical_values_and_unknown_settings_survive_a_new_resolution() {
    let mut f = Fixture::new();
    f.send(json!({"action":"ready"}));
    let begin = f.send(json!({"action":"quality.begin"}));
    f.send(json!({"action":"quality.apply","draft":begin["state"]["quality"]}));
    let mut root = f.stored();
    root["devices"][0]["settings"]["fps"] = 75.into();
    root["devices"][0]["settings"]["bitrate_kbps"] = 18500.into();
    root["devices"][0]["settings"]["future_codec_hint"] = json!({"keep":1});
    fs::write(
        f.path.join("devices.json"),
        serde_json::to_vec(&root).unwrap(),
    )
    .unwrap();
    f.send(json!({"action":"devices.refresh"}));
    let begin = f.send(json!({"action":"quality.begin"}));
    assert!(begin["state"]["qualityChoices"]["fps"]
        .as_array()
        .unwrap()
        .iter()
        .any(|r| r["value"] == "75"));
    let mut draft = begin["state"]["quality"].clone();
    draft["width"] = 2560.into();
    draft["height"] = 1440.into();
    assert_eq!(
        f.send(json!({"action":"quality.apply","draft":draft}))["ok"],
        true
    );
    let settings = &f.stored()["devices"][0]["settings"];
    assert_eq!(settings["fps"], 75);
    assert_eq!(settings["bitrate_kbps"], 18500);
    assert_eq!(settings["future_codec_hint"], json!({"keep":1}));
}

#[test]
fn concurrent_change_and_lock_contention_never_overwrite() {
    let mut f = Fixture::new();
    let ready = f.send(json!({"action":"ready"}));
    let mut root = f.stored();
    root["devices"][0]["native_host_uuid"] = "other-identity".into();
    fs::write(
        f.path.join("devices.json"),
        serde_json::to_vec(&root).unwrap(),
    )
    .unwrap();
    let changed = f.bytes();
    assert_eq!(
        f.send(
            json!({"action":"device.rename","device":ready["state"]["selected"],"name":"不应保存"})
        )["ok"],
        false
    );
    assert_eq!(f.bytes(), changed);
    let fresh = f.send(json!({"action":"devices.refresh"}));
    let lock = OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(false)
        .mode(0o600)
        .open(f.path.join("devices.json.lock"))
        .unwrap();
    assert_eq!(
        unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) },
        0
    );
    assert_eq!(
        f.send(json!({"action":"device.remove","device":fresh["state"]["selected"]}))["ok"],
        false
    );
    assert_eq!(f.bytes(), changed);
    drop(lock);
    assert_eq!(
        f.send(
            json!({"action":"device.rename","device":fresh["state"]["selected"],"name":"新名称"})
        )["ok"],
        true
    );
}

#[test]
fn invalid_quality_and_raw_identity_injection_are_rejected() {
    let mut f = Fixture::new();
    let ready = f.send(json!({"action":"ready"}));
    let before = f.bytes();
    assert_eq!(f.send(json!({"action":"device.rename","device":ready["state"]["selected"],"name":"name","native_host_uuid":"injected"}))["ok"],false);
    let begin = f.send(json!({"action":"quality.begin"}));
    let quality = begin["state"]["quality"].clone();
    for (key, value) in [
        ("fps", json!(61)),
        ("fps", json!(60.5)),
        ("hostAudio", json!(1)),
        ("autoBitrateFloorKbps", json!(0)),
        ("autoBitrateFloorKbps", json!(90000)),
    ] {
        let mut bad = quality.clone();
        bad[key] = value;
        assert_eq!(
            f.send(json!({"action":"quality.apply","draft":bad}))["ok"],
            false
        );
        assert_eq!(f.bytes(), before);
    }
    assert_eq!(
        f.send(json!({"action":"quality.apply","draft":quality}))["ok"],
        true
    );
}

#[test]
fn every_unmigrated_core_action_fails_without_writes_or_fake_success() {
    let mut f = Fixture::new();
    f.send(json!({"action":"ready"}));
    let before = f.bytes();
    for action in [
        "host.start",
        "host.stop",
        "host.approve",
        "host.revoke",
        "session.connect",
        "session.resume",
        "session.exit",
        "files.native",
        "account.connect",
        "update.install",
        "appearance.set",
        "device.add",
    ] {
        let reply = f.send(json!({"action":action}));
        assert_eq!(reply["ok"], false, "{action}");
        assert!(!reply["state"]["error"].as_str().unwrap().is_empty());
        assert!(reply["state"].get("session").is_none());
        assert_eq!(f.bytes(), before);
    }
}

#[test]
fn window_replay_reload_and_close_boundaries_are_enforced() {
    let mut f = Fixture::new();
    assert!(f
        .core
        .dispatch("remote", &json!({"id":1,"action":"ready"}))
        .is_err());
    assert!(f
        .core
        .dispatch(
            "main",
            &json!({"id":1,"channel":0,"action":"devices.refresh"})
        )
        .is_err());
    let ready = f.send(json!({"action":"ready"}));
    let old_channel = f.channel;
    let frame = json!({"id":2,"channel":old_channel,"action":"device.select","device":ready["state"]["selected"]});
    assert_eq!(f.core.dispatch("main", &frame).unwrap()["ok"], true);
    assert!(f.core.dispatch("main", &frame).is_err());
    assert!(f
        .core
        .dispatch(
            "main",
            &json!({"id":1,"action":"ready","path":"/tmp/injected"})
        )
        .is_err());
    assert!(f.core.dispatch("main", &frame).is_err());
    f.id = 0;
    let reloaded = f.send(json!({"action":"ready"}));
    assert_ne!(reloaded["channel"], old_channel);
    assert!(f.core.dispatch("main",&json!({"id":99,"channel":old_channel,"action":"device.remove","device":ready["state"]["selected"]})).is_err());
    f.core.close().unwrap();
    f.core.close().unwrap();
    assert!(f
        .core
        .dispatch(
            "main",
            &json!({"id":3,"channel":f.channel,"action":"devices.refresh"})
        )
        .is_err());
}

#[test]
fn invalid_and_redirected_stores_fail_without_replacement() {
    let mut f = Fixture::new();
    let original = f.bytes();
    fs::write(
        f.path.join("devices.json"),
        br#"{"version":1,"devices":[],"devi\u0063es":[]}"#,
    )
    .unwrap();
    assert_eq!(f.send(json!({"action":"ready"}))["ok"], false);
    fs::write(f.path.join("elsewhere.json"), &original).unwrap();
    fs::remove_file(f.path.join("devices.json")).unwrap();
    symlink("elsewhere.json", f.path.join("devices.json")).unwrap();
    assert_eq!(f.send(json!({"action":"devices.refresh"}))["ok"], false);
    assert_eq!(fs::read(f.path.join("elsewhere.json")).unwrap(), original);
    fs::remove_file(f.path.join("devices.json")).unwrap();
    fs::hard_link(f.path.join("elsewhere.json"), f.path.join("devices.json")).unwrap();
    assert_eq!(f.send(json!({"action":"devices.refresh"}))["ok"], false);
    fs::remove_file(f.path.join("devices.json")).unwrap();
    let missing = f.send(json!({"action":"devices.refresh"}));
    assert_eq!(missing["ok"], true);
    assert!(missing["state"]["devices"].as_array().unwrap().is_empty());
    assert!(!f.path.join("devices.json").exists());
}

#[test]
fn configuration_files_outside_device_library_are_never_changed() {
    let mut f = Fixture::new();
    let files = [
        "local-identity.json",
        "sunshine_state.json",
        "pairing-certificate.pem",
        "workbench-appearance.ini",
    ];
    for name in files {
        fs::write(
            f.path.join(name),
            b"fixture private data kept byte-for-byte\n",
        )
        .unwrap();
    }
    let ready = f.send(json!({"action":"ready"}));
    assert_eq!(
        f.send(json!({"action":"device.remove","device":ready["state"]["selected"]}))["ok"],
        true
    );
    f.core.close().unwrap();
    for name in files {
        assert_eq!(
            fs::read(f.path.join(name)).unwrap(),
            b"fixture private data kept byte-for-byte\n"
        );
    }
    assert!(!fs::read_dir(&f.path).unwrap().any(|p| p
        .unwrap()
        .file_name()
        .to_string_lossy()
        .ends_with(".tmp")));
}

#[test]
fn host_actions_reach_the_real_module_and_reject_old_runtime_before_start() {
    let mut f = Fixture::new();
    let runtime = f.path.join("runtime");
    fs::create_dir(&runtime).unwrap();
    fs::write(
        runtime.join("manifest.json"),
        br#"{"format":1,"architecture":"amd64","desktop_runtime":"Tauri 2 + React"}"#,
    )
    .unwrap();
    f.core = Workbench::with_host(f.path.clone(), runtime.clone(), false, false).unwrap();
    let ready = f.send(json!({"action":"ready"}));
    assert_eq!(ready["state"]["capabilities"]["host"], true);
    assert_eq!(ready["state"]["localHost"]["phase"], "stopped");
    assert_eq!(
        f.send(json!({"action":"host.start","network":"lan"}))["ok"],
        false
    );
    assert!(!f.path.join("host").exists());
    // Even a native candidate marker cannot manufacture a ready host. With no
    // executable the real owner reports failure and does not initialize a profile.
    fs::write(
        runtime.join("manifest.json"),
        br#"{"format":1,"architecture":"amd64","runtime_kind":"farloom-noqt-v1"}"#,
    )
    .unwrap();
    let accepted = f.send(json!({"action":"host.start","network":"lan"}));
    assert_eq!(accepted["ok"], true);
    assert_ne!(accepted["state"]["localHost"]["ready"], true);
    let deadline = std::time::Instant::now() + std::time::Duration::from_secs(3);
    loop {
        if let Some(update) = f.core.poll() {
            if update["state"]["localHost"]["phase"] == "failed" {
                assert_eq!(update["state"]["localHost"]["ready"], false);
                assert_eq!(update["state"]["localHost"]["active"], false);
                break;
            }
        }
        assert!(std::time::Instant::now() < deadline);
        std::thread::sleep(std::time::Duration::from_millis(5));
    }
    assert!(!f.path.join("host").exists());
    f.core.request_close();
    assert!(f.core.exit_ready());
    f.core.close().unwrap();
    assert!(!f.core.needs_monitor());
}

#[test]
fn controller_failure_reaches_frontend_without_starting_a_viewer_or_creating_identity() {
    let mut f = Fixture::new();
    let config = f.path.join("farloom");
    fs::create_dir(&config).unwrap();
    fs::set_permissions(&config, fs::Permissions::from_mode(0o700)).unwrap();
    fs::copy(f.path.join("devices.json"), config.join("devices.json")).unwrap();
    let runtime = f.path.join("runtime");
    fs::create_dir(&runtime).unwrap();
    fs::create_dir(runtime.join("bin")).unwrap();
    fs::write(
        runtime.join("manifest.json"),
        br#"{"format":1,"architecture":"amd64","runtime_kind":"farloom-noqt-v1"}"#,
    )
    .unwrap();
    fs::copy("/usr/bin/true", runtime.join("bin/farloom-noqt-viewer")).unwrap();
    f.core = Workbench::with_host(config.clone(), runtime, false, false).unwrap();
    let ready = f.send(json!({"action":"ready"}));
    assert_eq!(ready["state"]["capabilities"]["connect"], true);
    let selected = ready["state"]["devices"][1]["id"].clone();
    assert_eq!(
        f.send(json!({"action":"device.select","device":selected}))["ok"],
        true
    );
    let accepted = f.send(json!({"action":"session.connect"}));
    assert_eq!(accepted["ok"], true);
    f.core.enable_updates(f.path.join("update-cache")).unwrap();
    let blocked = f.send(json!({"action":"update.install"}));
    assert_eq!(blocked["ok"], false);
    assert!(blocked["state"]["error"]
        .as_str()
        .unwrap()
        .contains("断开远控"));
    assert_eq!(
        f.send(json!({"action":"update.check","url":"https://example.invalid/arbitrary.deb"}))
            ["ok"],
        false
    );
    assert!(!f.path.join("update-cache").exists());
    // A renderer reload while the native request is active must not attach its
    // status to the next row when the saved list was changed externally.
    fs::remove_file(config.join("devices.json")).unwrap();
    let reload = f.send(json!({"action":"ready"}));
    assert_eq!(reload["ok"], true);
    assert_eq!(reload["state"]["selected"], selected);
    assert_eq!(reload["state"]["devices"].as_array().unwrap().len(), 2);
    let deadline = std::time::Instant::now() + std::time::Duration::from_secs(3);
    loop {
        if let Some(update) = f.core.poll() {
            assert_eq!(update["state"]["session"]["rendered"], false);
            if update["state"]["session"]["failed"] == true {
                assert_eq!(update["state"]["session"]["busy"], false);
                break;
            }
        }
        assert!(std::time::Instant::now() < deadline);
        std::thread::sleep(std::time::Duration::from_millis(5));
    }
    // Missing client credentials are a local failure before network I/O. The
    // shell cannot invent paired/tls flags or start the executable to bypass it.
    assert!(f.core.dispatch("main",&json!({"action":"session.connect","id":999,"channel":f.channel,"paired":true,"tls_pin_verified":true})).unwrap()["ok"]==false);
    assert!(!f.path.join("Moonlight Game Streaming Project").exists());
    f.core.request_close();
    assert!(f.core.exit_ready());
    f.core.close().unwrap();
}
