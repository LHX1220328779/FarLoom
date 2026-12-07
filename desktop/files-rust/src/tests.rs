use super::*;
use fixture::NativeFixture;
use std::fs;

const GENERATION: &str = "1234567890abcdef1234567890abcdef";
fn binding() -> Binding { Binding { request_id: "file-test".into(), generation: 7, consent_generation: 3, host_uuid: "fixture-host".into() } }
struct Directory(PathBuf);
impl Directory {
    fn new() -> Self {
        static SEQUENCE: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);
        let path = std::env::temp_dir().join(format!("farloom-files-test-{}-{}", std::process::id(), SEQUENCE.fetch_add(1, Ordering::Relaxed)));
        fs::create_dir(&path).unwrap(); Self(path)
    }
    fn path(&self, name: &str) -> PathBuf { self.0.join(name) }
}
impl Drop for Directory { fn drop(&mut self) { fs::remove_dir_all(&self.0).unwrap(); } }
struct Fixture {
    native: Mutex<NativeFixture>, live: AtomicBool, fence: Mutex<()>,
    fail_write: AtomicBool, corrupt_read: AtomicBool, cancel_after_write: AtomicBool, lost_commit: AtomicBool,
    token: Mutex<Option<Arc<Token>>>, delay: AtomicBool,
}
impl Fixture {
    fn new() -> Arc<Self> { Arc::new(Self { native: Mutex::new(NativeFixture::new().unwrap()), live: AtomicBool::new(true), fence: Mutex::new(()),
        fail_write: AtomicBool::new(false), corrupt_read: AtomicBool::new(false), cancel_after_write: AtomicBool::new(false), lost_commit: AtomicBool::new(false), token: Mutex::new(None), delay: AtomicBool::new(false) }) }
    fn grant(&self, path: &PathBuf, direction: &str) -> String { self.native.lock().unwrap().call("fixture-certificate", GENERATION, &json!({"op":"grant","direction":direction,"path":path}), true).unwrap()["grant"].as_str().unwrap().into() }
    fn channel(self: &Arc<Self>) -> Box<dyn Channel> { Box::new(TestChannel { fixture: self.clone(), binding: binding() }) }
}
struct TestChannel { fixture: Arc<Fixture>, binding: Binding }
impl Channel for TestChannel {
    fn binding(&self) -> &Binding { &self.binding }
    fn active(&self) -> bool { self.fixture.live.load(Ordering::Acquire) }
    fn post(&mut self, body: &Value, cancelled: &AtomicBool, _: Duration) -> Result<Value> {
        if !self.active() { return Err(Error::stale()); }
        if cancelled.load(Ordering::Acquire) { return Err(Error::cancelled()); }
        if body["op"] == "write" && self.fixture.fail_write.swap(false, Ordering::AcqRel) { return Err(Error::transport()); }
        let result = self.fixture.native.lock().unwrap().call("fixture-certificate", GENERATION, body, false);
        let mut result = match result { Ok(value) => value, Err(error) => return Ok(json!({"ok":false,"error":error.code})) };
        if body["op"] == "read" && self.fixture.corrupt_read.swap(false, Ordering::AcqRel) { result["sha256"] = json!("0".repeat(64)); }
        if body["op"] == "write" && self.fixture.cancel_after_write.swap(false, Ordering::AcqRel) {
            if let Some(token) = self.fixture.token.lock().unwrap().as_ref() { token.cancel(); }
        }
        if body["op"] == "commit" && self.fixture.lost_commit.swap(false, Ordering::AcqRel) { return Err(Error::transport()); }
        if self.fixture.delay.load(Ordering::Acquire) { thread::sleep(Duration::from_millis(20)); }
        Ok(result)
    }
    fn with_authority(&self, run: &mut dyn FnMut() -> Result<()>) -> Result<()> {
        let _fence = self.fixture.fence.lock().unwrap(); if !self.active() { return Err(Error::stale()); } run()
    }
}
fn wait(files: &Files) -> Value {
    let until = Instant::now() + Duration::from_secs(5);
    loop { let state = files.snapshot(); if state["busy"] == false { return state; } assert!(Instant::now() < until, "transfer timeout"); thread::sleep(Duration::from_millis(2)); }
}
fn setup(fixture: &Arc<Fixture>) -> Files {
    let files = Files::new().unwrap(); files.bind(binding()).unwrap(); files.submit(fixture.channel(), Operation::Refresh).unwrap();
    assert_eq!(wait(&files)["phase"], "ready"); files
}
fn transfer(files: &Files, fixture: &Arc<Fixture>, path: PathBuf, kind: SelectionKind, grant: &str, conflict: Conflict) -> Value {
    files.submit(fixture.channel(), Operation::Transfer { selection: Selection::from_native_picker(path, kind).unwrap(), generation: GENERATION.into(), grant: grant.into(), conflict }).unwrap();
    *fixture.token.lock().unwrap() = files.shared.state.lock().unwrap().token.clone(); wait(files)
}
fn no_staging(path: &PathBuf) { assert!(!fs::read_dir(path).unwrap().any(|e| e.unwrap().file_name().to_string_lossy().starts_with(".farloom-transfer-"))); }

#[test]
fn files_bidirectional_directory_empty_content_and_conflicts() {
    let dir = Directory::new(); fs::create_dir_all(dir.path("source/folder/empty-dir")).unwrap();
    let content = (0..150_000).map(|i| (i % 251) as u8).collect::<Vec<_>>();
    fs::write(dir.path("source/folder/data.bin"), &content).unwrap(); fs::write(dir.path("source/folder/empty"), []).unwrap();
    fs::create_dir(dir.path("remote")).unwrap(); fs::create_dir(dir.path("local")).unwrap();
    let fixture = Fixture::new(); let receive = fixture.grant(&dir.path("remote"), "receive"); let send = fixture.grant(&dir.path("source/folder"), "send"); let files = setup(&fixture);
    assert_eq!(transfer(&files, &fixture, dir.path("source/folder"), SelectionKind::Folder, &receive, Conflict::Rename)["phase"], "complete");
    assert_eq!(fs::read(dir.path("remote/folder/data.bin")).unwrap(), content); assert!(dir.path("remote/folder/empty-dir").is_dir());
    assert_eq!(transfer(&files, &fixture, dir.path("local"), SelectionKind::Destination, &send, Conflict::Rename)["phase"], "complete");
    assert_eq!(fs::read(dir.path("local/folder/data.bin")).unwrap(), content); assert_eq!(fs::metadata(dir.path("local/folder/empty")).unwrap().len(), 0);
    fs::write(dir.path("remote/folder/data.bin"), "keep user content").unwrap();
    assert_eq!(transfer(&files, &fixture, dir.path("source/folder"), SelectionKind::Folder, &receive, Conflict::Rename)["phase"], "complete");
    assert_eq!(fs::read(dir.path("remote/folder (1)/data.bin")).unwrap(), content); assert_eq!(fs::read(dir.path("remote/folder/data.bin")).unwrap(), b"keep user content");
    assert_eq!(transfer(&files, &fixture, dir.path("source/folder"), SelectionKind::Folder, &receive, Conflict::Skip)["phase"], "skipped");
    assert!(!dir.path("remote/folder (2)").exists()); no_staging(&dir.path("remote")); no_staging(&dir.path("local"));
}
#[test]
fn files_failure_cancel_retry_integrity_and_expired_authorization() {
    let dir = Directory::new(); fs::create_dir(dir.path("remote")).unwrap(); fs::create_dir(dir.path("local")).unwrap(); fs::write(dir.path("data"), vec![9u8; 200_000]).unwrap();
    let fixture = Fixture::new(); let receive = fixture.grant(&dir.path("remote"), "receive"); let send = fixture.grant(&dir.path("data"), "send"); let files = setup(&fixture);
    fixture.fail_write.store(true, Ordering::Release);
    assert_eq!(transfer(&files, &fixture, dir.path("data"), SelectionKind::File, &receive, Conflict::Rename)["phase"], "failed");
    assert!(!dir.path("remote/data").exists()); no_staging(&dir.path("remote"));
    fixture.cancel_after_write.store(true, Ordering::Release); fixture.delay.store(true, Ordering::Release);
    assert_eq!(transfer(&files, &fixture, dir.path("data"), SelectionKind::File, &receive, Conflict::Rename)["phase"], "cancelled");
    assert!(!dir.path("remote/data").exists()); no_staging(&dir.path("remote")); fixture.delay.store(false, Ordering::Release);
    assert_eq!(transfer(&files, &fixture, dir.path("data"), SelectionKind::File, &receive, Conflict::Rename)["phase"], "complete");
    assert_eq!(fs::read(dir.path("remote/data")).unwrap(), fs::read(dir.path("data")).unwrap());
    // Corrupt final digest on download is rejected; retry must start with a new transfer.
    fixture.corrupt_read.store(true, Ordering::Release);
    // Use an empty file so its only/final read carries the digest.
    fs::write(dir.path("empty"), []).unwrap(); let empty = fixture.grant(&dir.path("empty"), "send"); files.submit(fixture.channel(), Operation::Refresh).unwrap(); wait(&files);
    assert_eq!(transfer(&files, &fixture, dir.path("local"), SelectionKind::Destination, &empty, Conflict::Rename)["error"], "digest_mismatch");
    no_staging(&dir.path("local")); assert!(!dir.path("local/empty").exists());
    assert_eq!(transfer(&files, &fixture, dir.path("local"), SelectionKind::Destination, &send, Conflict::Rename)["phase"], "complete");
    fixture.native.lock().unwrap().invalidate(GENERATION);
    assert_eq!(transfer(&files, &fixture, dir.path("data"), SelectionKind::File, &receive, Conflict::Rename)["error"], "grant_expired");
    files.unbind(); assert!(files.submit(fixture.channel(), Operation::Refresh).is_err());
    let mut next = binding(); next.generation += 1; files.bind(next).unwrap(); assert!(files.submit(fixture.channel(), Operation::Refresh).is_err());
}
#[test]
fn files_lost_commit_is_uncertain_and_leaves_completed_item() {
    let dir = Directory::new(); fs::create_dir(dir.path("remote")).unwrap(); fs::write(dir.path("data"), b"commit point").unwrap();
    let fixture = Fixture::new(); let grant = fixture.grant(&dir.path("remote"), "receive"); let files = setup(&fixture);
    fixture.lost_commit.store(true, Ordering::Release);
    assert_eq!(transfer(&files, &fixture, dir.path("data"), SelectionKind::File, &grant, Conflict::Rename)["phase"], "uncertain");
    assert_eq!(fs::read(dir.path("remote/data")).unwrap(), b"commit point"); no_staging(&dir.path("remote"));
}
#[test]
fn files_disconnect_during_transfer_cleans_and_hides_late_progress() {
    let dir = Directory::new(); fs::create_dir(dir.path("local")).unwrap(); fs::write(dir.path("data"), vec![3u8; 400_000]).unwrap();
    let fixture = Fixture::new(); let grant = fixture.grant(&dir.path("data"), "send"); let mut files = setup(&fixture); fixture.delay.store(true, Ordering::Release);
    files.submit(fixture.channel(), Operation::Transfer { selection: Selection::from_native_picker(dir.path("local"), SelectionKind::Destination).unwrap(), generation: GENERATION.into(), grant, conflict: Conflict::Rename }).unwrap();
    let until = Instant::now() + Duration::from_secs(2);
    while files.snapshot()["phase"] != "running" { assert!(Instant::now() < until); thread::sleep(Duration::from_millis(2)); }
    files.unbind(); fixture.live.store(false, Ordering::Release); fixture.native.lock().unwrap().invalidate(GENERATION);
    files.shutdown(Duration::from_secs(2)).unwrap(); assert!(!dir.path("local/data").exists()); no_staging(&dir.path("local")); assert_eq!(files.snapshot()["phase"], "idle");
}
