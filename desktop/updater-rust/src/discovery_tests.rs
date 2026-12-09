use super::*;
use std::{collections::HashMap, io::{Read, Write}, net::{TcpListener, TcpStream}};

fn installed_development() -> Config {
    Config { version: "0.1.0-4~dev413".into(), channel: "development".into() }
}

#[test]
#[ignore = "explicit normal live GitHub discovery; no install or package download"]
fn normal_api_discovery_uses_real_signed_manifests() {
    let cancel = AtomicBool::new(false);
    let mut retry = None;
    let mut statuses = Vec::new();
    let release = discover_with(&installed_development(), &cancel, &mut retry, |url, limit, cancel| {
        let result = network::bytes(url, limit, cancel)?;
        statuses.push((url.to_owned(), result.0));
        Ok(result)
    }).unwrap().unwrap();
    assert_eq!(statuses[0].1, 200, "This run must observe the normal API path");
    assert!(!statuses.iter().any(|(u, _)| u.ends_with(".atom")));
    assert!(retry.is_none());
    assert!(manifest::newer(&release.version, "0.1.0-4~dev413").unwrap());
    assert!(release.url.ends_with(&manifest::package_asset(&release.version)));
    println!("Normal API: version={}, signed package SHA={}, requests={:?}", release.version, release.sha256, statuses);
}

#[test]
#[ignore = "explicit HTTP429 fixture with live public Atom and original signed manifests; no install"]
fn restricted_response_falls_back_and_recheck_skips_api() {
    // The restriction is a real local HTTP response, not a claim about the
    // owner's remote response headers. Only this test's transport maps the API
    // call to it; production keeps its original HTTPS source/CA restrictions.
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = listener.local_addr().unwrap();
    let server = thread::spawn(move || {
        let (mut stream, _) = listener.accept().unwrap();
        stream.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
        let mut request = [0; 4096];
        assert!(stream.read(&mut request).unwrap() > 0);
        stream.write_all(b"HTTP/1.1 429 Too Many Requests\r\nRetry-After: 300\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").unwrap();
    });
    let cancel = AtomicBool::new(false);
    let mut retry = None;
    let mut api_calls = 0;
    let mut recorded: HashMap<String, (u16, Vec<u8>)> = HashMap::new();
    let mut fetch = |url: &str, limit: u64, cancel: &AtomicBool| -> Result<(u16, Vec<u8>)> {
        if url.starts_with("https://api.github.com/") {
            api_calls += 1;
            assert_eq!(api_calls, 1, "No repeated restricted API request");
            let mut stream = TcpStream::connect(addr).unwrap();
            stream.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
            stream.write_all(b"GET /releases HTTP/1.1\r\nHost: fixture.local\r\nConnection: close\r\n\r\n").unwrap();
            let mut response = String::new();
            stream.read_to_string(&mut response).unwrap();
            let code = response.lines().next().unwrap().split_whitespace().nth(1).unwrap().parse::<u16>().unwrap();
            assert_eq!(code, 429);
            return Ok((code, Vec::new()));
        }
        if let Some(response) = recorded.get(url) {
            return Ok(response.clone());
        }
        let response = network::bytes(url, limit, cancel)?;
        recorded.insert(url.to_owned(), response.clone());
        Ok(response)
    };
    let first = discover_with(&installed_development(), &cancel, &mut retry, &mut fetch).unwrap().unwrap();
    let second = discover_with(&installed_development(), &cancel, &mut retry, &mut fetch).unwrap().unwrap();
    server.join().unwrap();
    assert_eq!(api_calls, 1);
    assert_eq!(first.version, second.version);
    assert_eq!(first.sha256, second.sha256);
    assert!(retry.is_some());
    assert!(recorded.contains_key(&format!("https://github.com/{REPOSITORY}/releases.atom")));
    println!("HTTP429 fixture -> real Atom -> original signature: version={}, SHA={}, API calls={}, downloaded metadata={}", first.version, first.sha256, api_calls, recorded.len());
}

#[test]
fn cancel_before_or_after_api_response_stops_fallback() {
    let cancel = AtomicBool::new(true);
    let mut retry = None;
    let result = discover_with(&installed_development(), &cancel, &mut retry, |_, _, _| panic!("No fetch after cancellation"));
    assert!(result.err().unwrap().contains("取消"));
    cancel.store(false, Ordering::Release);
    let mut calls = 0;
    let result = discover_with(&installed_development(), &cancel, &mut retry, |_, _, cancelled| {
        calls += 1;
        cancelled.store(true, Ordering::Release);
        Ok((429, Vec::new()))
    });
    assert!(result.err().unwrap().contains("取消"));
    assert_eq!(calls, 1);
    assert!(retry.is_none());
}
