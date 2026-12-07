//! Narrow files-only loopback fixture: real pinned mTLS + actual Sunshine protocol.
use crate::{crypto::{Certificate, Identity, Key, Ptr}, files::Credentials, wire::Endpoint, Controller, RequestIdentity};
use farloom_files::{fixture::NativeFixture, Binding, Channel, Conflict, Error, Files, Operation, Selection, SelectionKind};
use serde_json::{json, Value};
use std::{net::{IpAddr, Ipv4Addr, TcpListener}, os::fd::AsRawFd, sync::{atomic::{AtomicBool, AtomicUsize, Ordering}, Arc, Mutex}, time::{Duration, Instant}};
#[link(name = "ssl")] extern "C" {
    fn TLS_server_method() -> Ptr; fn SSL_CTX_new(method: Ptr) -> Ptr; fn SSL_CTX_free(ctx: Ptr);
    fn SSL_CTX_use_certificate(ctx: Ptr, certificate: Ptr) -> i32; fn SSL_CTX_use_PrivateKey(ctx: Ptr, key: Ptr) -> i32;
    fn SSL_CTX_get_cert_store(ctx: Ptr) -> Ptr; fn SSL_CTX_set_verify(ctx: Ptr, mode: i32, callback: Option<unsafe extern "C" fn(i32, Ptr) -> i32>);
    fn SSL_new(ctx: Ptr) -> Ptr; fn SSL_free(ssl: Ptr); fn SSL_set_fd(ssl: Ptr, fd: i32) -> i32;
    fn SSL_accept(ssl: Ptr) -> i32; fn SSL_get1_peer_certificate(ssl: Ptr) -> Ptr;
    fn SSL_read(ssl: Ptr, out: Ptr, len: i32) -> i32; fn SSL_write(ssl: Ptr, input: *const libc::c_void, len: i32) -> i32;
}
#[link(name = "crypto")] extern "C" { fn X509_STORE_add_cert(store: Ptr, certificate: Ptr) -> i32; }
const GENERATION: &str = "1234567890abcdef1234567890abcdef";
struct Wire { inner: crate::FileChannel, binding: Binding }
impl Wire { fn new(inner: crate::FileChannel) -> Self { let request = inner.request(); Self { binding: Binding { request_id:request.request_id.clone(), generation:request.generation, consent_generation:request.consent_generation,host_uuid:inner.host_uuid().into() }, inner } } }
impl Channel for Wire {
    fn binding(&self) -> &Binding { &self.binding }
    fn active(&self) -> bool { self.inner.active() }
    fn post(&mut self, body: &Value, cancelled: &AtomicBool, timeout: Duration) -> farloom_files::Result<Value> { self.inner.post_files(body,cancelled,timeout).map_err(|_| if !self.inner.active() { Error::stale() } else { Error::transport() }) }
    fn with_authority(&self, run: &mut dyn FnMut() -> farloom_files::Result<()>) -> farloom_files::Result<()> { self.inner.with_authority(&mut || run().map_err(|e| e.to_string())).map_err(|_| Error::stale()) }
}
fn wait(files: &Files) -> Value {
    let deadline = Instant::now() + Duration::from_secs(10);
    loop { let state = files.snapshot(); if state["busy"] == false { return state; } assert!(Instant::now() < deadline, "files TLS deadline"); std::thread::sleep(Duration::from_millis(2)); }
}
#[test]
fn files_real_mtls_upload_download_wrong_pin_and_cancelled_channel() {
    let root = std::env::temp_dir().join(format!("farloom-file-mtls-{}",std::process::id())); std::fs::create_dir(&root).unwrap();
    std::fs::create_dir(root.join("remote")).unwrap(); std::fs::create_dir(root.join("local")).unwrap();
    let content = (0..90_000).map(|i| (i%251) as u8).collect::<Vec<_>>(); std::fs::write(root.join("data"), &content).unwrap();
    let server = Identity::generate().unwrap(); let client = Identity::generate().unwrap();
    let server_pin = server.certificate.clone(); let client_pem = client.certificate.clone(); let wrong_pin = client.certificate.clone();
    let native = Arc::new(Mutex::new(NativeFixture::new().unwrap()));
    let receive = native.lock().unwrap().call("unused", GENERATION, &json!({"op":"grant","direction":"receive","path":root.join("remote")}), true).unwrap()["grant"].as_str().unwrap().to_string();
    let send = native.lock().unwrap().call("unused", GENERATION, &json!({"op":"grant","direction":"send","path":root.join("data")}), true).unwrap()["grant"].as_str().unwrap().to_string();
    let listener = TcpListener::bind((Ipv4Addr::LOCALHOST,0)).unwrap(); let port = listener.local_addr().unwrap().port(); listener.set_nonblocking(true).unwrap();
    let done = Arc::new(AtomicBool::new(false)); let received = Arc::new(AtomicUsize::new(0));
    let done_server = done.clone(); let count = received.clone(); let native_server = native.clone();
    let server_worker = std::thread::spawn(move || {
        let cert = Certificate::parse(&server.certificate).unwrap(); let key = Key::parse(&server.key.0).unwrap(); let client = Certificate::parse(&client_pem).unwrap();
        unsafe {
            let ctx = SSL_CTX_new(TLS_server_method()); assert!(!ctx.is_null());
            assert_eq!(SSL_CTX_use_certificate(ctx,cert.0),1); assert_eq!(SSL_CTX_use_PrivateKey(ctx,key.0),1);
            assert_eq!(X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx),client.0),1); SSL_CTX_set_verify(ctx,3,None);
            while !done_server.load(Ordering::Acquire) {
                let (socket,_) = match listener.accept() { Ok(s)=>s, Err(e) if e.kind()==std::io::ErrorKind::WouldBlock=>{std::thread::sleep(Duration::from_millis(2));continue;}, Err(e)=>panic!("{e}") };
                socket.set_read_timeout(Some(Duration::from_secs(2))).unwrap(); socket.set_write_timeout(Some(Duration::from_secs(2))).unwrap();
                let ssl = SSL_new(ctx); assert_eq!(SSL_set_fd(ssl,socket.as_raw_fd()),1);
                if SSL_accept(ssl)==1 {
                    let peer = Certificate(SSL_get1_peer_certificate(ssl)); assert_eq!(peer.der().unwrap(),client.der().unwrap());
                    let mut bytes=Vec::new(); let mut body=None;
                    loop {
                        if let Some(split)=bytes.windows(4).position(|s|s==b"\r\n\r\n") {
                            let header=std::str::from_utf8(&bytes[..split]).unwrap(); assert!(header.starts_with("POST /farloom/files/v1 HTTP/1.1\r\n"));
                            let length:usize=header.split("\r\n").find_map(|s|s.strip_prefix("Content-Length: ")).unwrap().parse().unwrap(); assert!(length<=1024*1024);
                            if bytes.len()==split+4+length { body=Some(serde_json::from_slice::<Value>(&bytes[split+4..]).unwrap());break; }
                        }
                        let mut chunk=[0;4096];let n=SSL_read(ssl,chunk.as_mut_ptr().cast(),chunk.len() as i32); if n<=0 {break;} bytes.extend_from_slice(&chunk[..n as usize]); assert!(bytes.len()<=1024*1024+16384);
                    }
                    if let Some(body)=body {
                        count.fetch_add(1,Ordering::AcqRel);
                        let reply=match native_server.lock().unwrap().call(std::str::from_utf8(&client_pem).unwrap(),GENERATION,&body,false) { Ok(v)=>v,Err(e)=>json!({"ok":false,"error":e.code}) }.to_string();
                        let response=format!("HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}",reply.len(),reply);
                        let mut offset=0; while offset<response.len(){ let n=SSL_write(ssl,response.as_bytes()[offset..].as_ptr().cast(),(response.len()-offset) as i32);assert!(n>0);offset+=n as usize; }
                    }
                }
                SSL_free(ssl);
            }
            SSL_CTX_free(ctx);
        }
    });
    let request=RequestIdentity{request_id:"files-mtls".into(),generation:11,consent_generation:5};
    let controller=Controller::new(root.join("config")).unwrap();
    assert!(controller.file_channel(&request).is_err()); // inspect/unstarted state is not authority.
    {
        let mut state=controller.shared.state.lock().unwrap(); state.request=Some(request.clone()); state.phase="launch_ready"; state.cancelled=Some(Arc::new(AtomicBool::new(false)));
        state.files=Some(Arc::new(Credentials{identity:client,endpoint:Endpoint{ip:IpAddr::V4(Ipv4Addr::LOCALHOST),http:47989,https:port,selected:"fixture".into()},pin:server_pin,host_uuid:"files-host".into()}));
    }
    let wire=Wire::new(controller.file_channel(&request).unwrap()); let mut files=Files::new().unwrap(); files.bind(wire.binding.clone()).unwrap();
    files.submit(Box::new(wire),Operation::Refresh).unwrap();assert_eq!(wait(&files)["phase"],"ready");
    for (path,kind,grant) in [(root.join("data"),SelectionKind::File,receive),(root.join("local"),SelectionKind::Destination,send)] {
        files.submit(Box::new(Wire::new(controller.file_channel(&request).unwrap())), Operation::Transfer{selection:Selection::from_native_picker(path,kind).unwrap(),generation:GENERATION.into(),grant,conflict:Conflict::Rename}).unwrap();
        let state=wait(&files); assert_eq!(state["phase"],"complete","{state}");
    }
    assert_eq!(std::fs::read(root.join("remote/data")).unwrap(),content);assert_eq!(std::fs::read(root.join("local/data")).unwrap(),content);
    files.shutdown(Duration::from_secs(2)).unwrap();
    let before=received.load(Ordering::Acquire);
    {
        let mut state=controller.shared.state.lock().unwrap(); let mut credentials=Arc::try_unwrap(state.files.take().unwrap()).ok().expect("completed file job releases credentials"); credentials.pin=wrong_pin;state.files=Some(Arc::new(credentials));
    }
    let mut wrong=controller.file_channel(&request).unwrap();assert!(wrong.post_files(&json!({"op":"capabilities"}),&AtomicBool::new(false),Duration::from_secs(2)).is_err());assert_eq!(received.load(Ordering::Acquire),before);
    controller.cancel();assert!(!wrong.active());assert!(controller.file_channel(&request).is_err());assert!(wrong.post_files(&json!({"op":"capabilities"}),&AtomicBool::new(false),Duration::from_secs(2)).is_err());
    done.store(true,Ordering::Release);server_worker.join().unwrap();drop(controller);std::fs::remove_dir_all(root).unwrap();
}
