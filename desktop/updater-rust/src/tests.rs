use super::*;
use std::{
    fs,
    os::unix::fs::{symlink, PermissionsExt},
    process::Command,
    sync::atomic::AtomicU64,
};
struct Fixture(PathBuf);
impl Fixture {
    fn new() -> Self {
        static NEXT: AtomicU64 = AtomicU64::new(0);
        let p = std::env::temp_dir().join(format!(
            "farloom-update-test-{}-{}",
            std::process::id(),
            NEXT.fetch_add(1, Ordering::Relaxed)
        ));
        fs::create_dir(&p).unwrap();
        fs::set_permissions(&p, fs::Permissions::from_mode(0o700)).unwrap();
        Self(p)
    }
    fn key(&self) -> Vec<u8> {
        assert!(Command::new("/usr/bin/openssl")
            .args(["genpkey", "-algorithm", "ED25519", "-out"])
            .arg(self.0.join("test-key.pem"))
            .output()
            .unwrap()
            .status
            .success());
        let output = Command::new("/usr/bin/openssl")
            .args(["pkey", "-in"])
            .arg(self.0.join("test-key.pem"))
            .args(["-pubout"])
            .output()
            .unwrap();
        assert!(output.status.success());
        output.stdout
    }
    fn sign(&self, bytes: &[u8]) -> Vec<u8> {
        fs::write(self.0.join("manifest"), bytes).unwrap();
        assert!(Command::new("/usr/bin/openssl")
            .args(["pkeyutl", "-sign", "-rawin", "-inkey"])
            .arg(self.0.join("test-key.pem"))
            .arg("-in")
            .arg(self.0.join("manifest"))
            .arg("-out")
            .arg(self.0.join("signature"))
            .output()
            .unwrap()
            .status
            .success());
        fs::read(self.0.join("signature")).unwrap()
    }
}
impl Drop for Fixture {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}
fn config() -> Config {
    Config {
        version: "0.1.0-4~dev411".into(),
        channel: "development".into(),
    }
}
fn record() -> Value {
    json!({"schema":1,"package":"farloom","version":"0.1.0-4~dev412","architecture":"amd64","channel":"development","url":manifest::asset_url("desktop-dev412","farloom_0.1.0-4.dev412_amd64.deb"),"bytes":5,"sha256":"2cf24dba5fb0a30e26e83b2ac5b9e29e1b161e5c1fa7425e73043362938b9824","notes":"真实测试说明"})
}
#[test]
fn signature_and_release_identity_are_verified_before_accepting_assets() {
    assert_eq!(manifest::package_asset("0.1.0-4~dev412"),"farloom_0.1.0-4.dev412_amd64.deb");
    let f = Fixture::new();
    let public = f.key();
    let bytes = serde_json::to_vec(&record()).unwrap();
    let signature = f.sign(&bytes);
    assert_eq!(
        manifest::parse_with_key(
            bytes.clone(),
            signature.clone(),
            &config(),
            "desktop-dev412",
            &public
        )
        .unwrap()
        .version,
        "0.1.0-4~dev412"
    );
    let mut modified = bytes.clone();
    modified.push(b' ');
    assert!(manifest::parse_with_key(
        modified,
        signature.clone(),
        &config(),
        "desktop-dev412",
        &public
    )
    .is_err());
    assert!(manifest::parse_with_key(
        bytes.clone(),
        signature[..63].to_vec(),
        &config(),
        "desktop-dev412",
        &public
    )
    .is_err());
    assert!(
        manifest::parse_with_key(bytes, signature, &config(), "desktop-dev413", &public).is_err()
    );
    for (field, value) in [
        ("package", json!("other")),
        ("architecture", json!("arm64")),
        ("channel", json!("stable")),
        ("url", json!("https://example.org/unsigned.deb")),
    ] {
        let mut bad = record();
        bad[field] = value;
        let bytes = serde_json::to_vec(&bad).unwrap();
        let signature = f.sign(&bytes);
        assert!(
            manifest::parse_with_key(bytes, signature, &config(), "desktop-dev412", &public)
                .is_err()
        );
    }
}
#[test]
fn debian_versions_use_dpkg_and_prevent_lexical_order_or_downgrade() {
    assert!(manifest::newer("0.1.0-4~dev412", "0.1.0-4~dev99").unwrap());
    assert!(!manifest::newer("1.0~rc1", "1.0").unwrap());
    assert!(manifest::newer("1:1.0", "9.0").unwrap());
    assert!(!manifest::newer("0.1.0-4~dev412", "0.1.0-4~dev412").unwrap());
    assert!(manifest::newer("--bad", "1.0").is_err());
}
#[test]
fn changed_payload_and_wrong_package_metadata_never_become_installable() {
    let f = Fixture::new();
    let public = f.key();
    let bytes = serde_json::to_vec(&record()).unwrap();
    let signature = f.sign(&bytes);
    let release =
        manifest::parse_with_key(bytes, signature, &config(), "desktop-dev412", &public).unwrap();
    fs::write(f.0.join("update.deb"), b"hello").unwrap();
    let mut file = fs::File::open(f.0.join("update.deb")).unwrap();
    assert!(storage::verify_package(&mut file, &release).is_ok());
    fs::write(f.0.join("update.deb"), b"hell!").unwrap();
    assert!(storage::verify_package(&mut file, &release).is_err());
    let stage = f.0.join("pkg/DEBIAN");
    fs::create_dir_all(&stage).unwrap();
    fs::write(stage.join("control"),"Package: farloom\nVersion: 0.1.0-4~dev412\nArchitecture: amd64\nMaintainer: Test <test@example.invalid>\nDescription: temporary metadata fixture\n").unwrap();
    assert!(Command::new("/usr/bin/dpkg-deb")
        .arg("--build")
        .arg(f.0.join("pkg"))
        .arg(f.0.join("fixture.deb"))
        .output()
        .unwrap()
        .status
        .success());
    assert!(system::package_fields(&f.0.join("fixture.deb"), "0.1.0-4~dev412").is_ok());
    assert!(system::package_fields(&f.0.join("fixture.deb"), "0.1.0-4~dev413").is_err());
}
#[test]
fn private_bundle_rejects_redirected_files_and_does_not_touch_other_config() {
    let f = Fixture::new();
    let uid = unsafe { libc::getuid() };
    let dir = storage::directory(&f.0, uid, false).unwrap();
    let identity = f.0.join("untouched-identity");
    fs::write(&identity, b"preserve unknown identity bytes").unwrap();
    fs::set_permissions(&identity, fs::Permissions::from_mode(0o600)).unwrap();
    symlink("untouched-identity", f.0.join("update.deb")).unwrap();
    assert!(storage::open(&dir, "update.deb", uid).is_err());
    {
        let bundle = storage::Bundle::create(&f.0.join("cache")).unwrap();
        bundle.write("update.part", b"cancelled transfer").unwrap();
    }
    assert_eq!(
        fs::read(identity).unwrap(),
        b"preserve unknown identity bytes"
    );
    if uid != 0 {
        assert!(install::install(&f.0, uid).is_err());
    }
}
#[test]
fn missing_installed_source_fails_without_network_or_install_and_shutdown_joins() {
    let f = Fixture::new();
    let mut updater =
        Updater::new(f.0.join("not-an-installed-runtime"), f.0.join("cache")).unwrap();
    assert_eq!(updater.snapshot()["phase"], "unconfigured");
    assert!(updater.dispatch("update.install").is_err());
    updater.dispatch("update.check").unwrap();
    let until = Instant::now() + Duration::from_secs(2);
    while updater.busy() {
        assert!(Instant::now() < until);
        thread::sleep(Duration::from_millis(5));
    }
    assert_eq!(updater.snapshot()["phase"], "error");
    assert!(!f.0.join("cache").exists());
    updater.shutdown(Duration::from_secs(1)).unwrap();
}
#[test]
fn redirects_are_https_github_assets_only() {
    assert!(!manifest::tag_valid("recovery-dev342", "development"));
    assert!(manifest::tag_valid("desktop-dev412", "development"));
    for address in [
        "https://github.com/LHX1220328779/FarLoom/releases/download/desktop-dev412/a.deb",
        "https://release-assets.githubusercontent.com/assets/a?sig=abc",
    ] {
        assert!(network::allowed(address));
    }
    for address in [
        "http://github.com/a",
        "https://github.com.evil.invalid/a",
        "https://github.com@evil.invalid/a",
        "file:///etc/passwd",
        "https://127.0.0.1/a",
        "https://github.com/a#fragment",
    ] {
        assert!(!network::allowed(address));
    }
}

#[test]
#[ignore = "requires the publisher's real signed asset directory; run explicitly, never install"]
fn publisher_signature_and_exact_deb_interoperate() {
    let directory=PathBuf::from(std::env::var_os("FARLOOM_SIGNED_RELEASE_FIXTURE").expect("explicit signed release fixture directory"));
    let bytes=fs::read(directory.join("desktop-update.json")).unwrap();
    let signature=fs::read(directory.join("desktop-update.json.sig")).unwrap();
    let cfg=config();
    let tag=manifest::tag_from_manifest(&bytes,&cfg).unwrap();
    let release=manifest::parse(bytes,signature,&cfg,&tag).unwrap();
    let filename=manifest::package_asset(&release.version);
    let path=directory.join(filename);
    let mut file=fs::File::open(&path).unwrap();
    storage::verify_package(&mut file,&release).unwrap();
    system::package_fields(&path,&release.version).unwrap();
    println!("Verified the real publisher signature and exact Debian package; installation was not invoked");
}
